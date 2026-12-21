// Host runtime for lowered guest code. See port/include/port/guest_runtime.h.
#include "port/guest_runtime.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#if defined(__GLIBC__)
#include <execinfo.h>
#endif
#if defined(__linux__)
#include <dlfcn.h>
#include <ucontext.h>
#endif
#endif

extern "C" {
unsigned char* xd_port_arena_base = nullptr;
uint32_t xd_port_arena_size = 0;
__thread uint32_t xd_guest_sp = 0;
}

namespace {

constexpr uint64_t kWindow = 1ull << 32;
// Function tokens are below the arena so they never alias guest data.
constexpr uint32_t kTokenBase = 0x7f000000u;

struct Module {
    void (*phase1)(void);
    void (*phase2)(void);
};

struct Ctor {
    uint32_t priority;
    size_t order;
    void (XD_GUEST_ABI *function)(void);  // a lowered guest function
};

struct State {
    std::mutex lock;
    std::vector<void*> functions;
    std::unordered_map<void*, uint32_t> tokens;
    std::vector<Module> modules;
    std::vector<Ctor> ctors;
    uint32_t static_next = 0, static_end = 0;
    std::vector<std::pair<uint32_t, uint32_t>> guards;  // XD_STATIC_GUARD: (object, size)
    xd_mmio_read_fn mmio_read = nullptr;
    xd_mmio_write_fn mmio_write = nullptr;
};

State& state()
{
    static State s;
    return s;
}

// MEM1 appears twice in the guest address space, cached at 0x80000000 and
// uncached at 0xC0000000, and the game uses both (hardware buffers are often
// written through the uncached mirror). One shared memory object backs both
// views, so they alias exactly as on the hardware.
constexpr uint32_t kUncachedMem1 = 0xC0000000u;

#ifdef _WIN32
#pragma comment(lib, "onecore.lib")
// The 4 GiB window is a placeholder reservation; regions are carved out of it.
bool carve(unsigned char* host, size_t size)
{
    return VirtualFree(host, size, MEM_RELEASE | MEM_PRESERVE_PLACEHOLDER) != 0;
}

bool map_memory(uint32_t mem1_size)
{
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, mem1_size, nullptr);
    if (!section) return false;
    for (uint32_t view : {XD_MEM1_BASE, kUncachedMem1}) {
        unsigned char* host = xd_guest_host(view);
        if (!carve(host, mem1_size) ||
            !MapViewOfFile3(section, GetCurrentProcess(), host, 0, mem1_size, MEM_REPLACE_PLACEHOLDER, PAGE_READWRITE,
                            nullptr, 0))
            return false;
    }
    CloseHandle(section);  // the views keep the section alive
    constexpr size_t kGranule = 0x10000;  // placeholders split on allocation granularity
    unsigned char* scratch = xd_guest_host(XD_SCRATCH_BASE);
    return carve(scratch, kGranule) &&
           VirtualAlloc2(GetCurrentProcess(), scratch, kGranule, MEM_RESERVE | MEM_COMMIT | MEM_REPLACE_PLACEHOLDER,
                         PAGE_READWRITE, nullptr, 0) != nullptr;
}
#else
bool map_memory(uint32_t mem1_size)
{
#ifdef __APPLE__
    char name[64];
    std::snprintf(name, sizeof name, "/xd-mem1-%d", int(getpid()));
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) shm_unlink(name);
#else
    int fd = memfd_create("xd-mem1", 0);
#endif
    if (fd < 0 || ftruncate(fd, mem1_size) != 0) return false;
    bool ok = true;
    for (uint32_t view : {XD_MEM1_BASE, kUncachedMem1})
        ok = ok && mmap(xd_guest_host(view), mem1_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) !=
                       MAP_FAILED;
    close(fd);
    return ok && mprotect(xd_guest_host(XD_SCRATCH_BASE), XD_SCRATCH_SIZE, PROT_READ | PROT_WRITE) == 0;
}
#endif

#ifndef _WIN32
void on_fault(int sig, siginfo_t* info, void* context)
{
    char text[160];
    uintptr_t host = reinterpret_cast<uintptr_t>(info->si_addr);
    uintptr_t base = reinterpret_cast<uintptr_t>(xd_port_arena_base);
    if (sig == SIGABRT)
        std::snprintf(text, sizeof text, "xd-guest: abort (guest sp 0x%08x)\n", xd_guest_sp);
    else if (base && host >= base && host < base + kWindow)
        std::snprintf(text, sizeof text, "xd-guest: signal %d at guest address 0x%08x (guest sp 0x%08x)\n", sig,
                      uint32_t(host - base + 0x80000000u), xd_guest_sp);
    else
        std::snprintf(text, sizeof text, "xd-guest: signal %d at host address %p (guest sp 0x%08x)\n", sig,
                      info->si_addr, xd_guest_sp);
    ssize_t ignored = write(2, text, std::strlen(text));
    (void)ignored;
#if defined(__linux__) && defined(__x86_64__)
    {
        const uintptr_t pc = uintptr_t(static_cast<ucontext_t*>(context)->uc_mcontext.gregs[REG_RIP]);
        Dl_info module{};
        if (dladdr(reinterpret_cast<void*>(pc), &module) && module.dli_fname) {
            std::snprintf(text, sizeof text, "xd-guest: pc %s+0x%zx\n", module.dli_fname,
                          size_t(pc - uintptr_t(module.dli_fbase)));
            ignored = write(2, text, std::strlen(text));
        }
    }
#else
    (void)context;
#endif
    // XD_FAULT_DUMP=PATH: MEM1 at the fault, for offline inspection.
    if (const char* dump = getenv("XD_FAULT_DUMP"); dump && xd_port_arena_size) {
        int fd = open(dump, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            ignored = write(fd, xd_port_arena_base, xd_port_arena_size);
            close(fd);
        }
    }
#if defined(__GLIBC__)
    // Host return addresses (guest frames included): resolve with llvm-symbolizer.
    void* frames[48];
    int count = backtrace(frames, 48);
    backtrace_symbols_fd(frames, count, 2);
#endif
    signal(sig, SIG_DFL);
    raise(sig);
}
#endif

#ifdef _WIN32
void fault_print(const char* text) { std::fputs(text, stderr); }

// Prints the fault, the guest address it touched, and the unwound host stack as
// module+offset pairs (resolve with llvm-symbolizer against the PDB).
LONG WINAPI on_fault(EXCEPTION_POINTERS* info)
{
    static volatile LONG entered = 0;
    if (InterlockedExchange(&entered, 1)) return EXCEPTION_CONTINUE_SEARCH;
    const EXCEPTION_RECORD* record = info->ExceptionRecord;
    char text[256];
    uintptr_t address = record->NumberParameters >= 2 ? uintptr_t(record->ExceptionInformation[1]) : 0;
    uintptr_t base = reinterpret_cast<uintptr_t>(xd_port_arena_base);
    if (base && address >= base && address < base + kWindow)
        std::snprintf(text, sizeof text, "xd-guest: exception 0x%08lx at guest address 0x%08x (guest sp 0x%08x)\n",
                      record->ExceptionCode, uint32_t(address - base + 0x80000000u), xd_guest_sp);
    else
        std::snprintf(text, sizeof text, "xd-guest: exception 0x%08lx, address %p (guest sp 0x%08x)\n",
                      record->ExceptionCode, reinterpret_cast<void*>(address), xd_guest_sp);
    fault_print(text);
    CONTEXT context = *info->ContextRecord;
    for (int i = 0; i < 40 && context.Rip; i++) {
        HMODULE module = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(context.Rip), &module))
            GetModuleFileNameA(module, name, sizeof name);
        const char* file = std::strrchr(name, '\\');
        std::snprintf(text, sizeof text, "xd-guest:   %s+0x%llx\n", file ? file + 1 : name,
                      (unsigned long long)(context.Rip - reinterpret_cast<uintptr_t>(module)));
        fault_print(text);
        DWORD64 image = 0;
        PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image, nullptr);
        if (!function) {  // leaf function: the return address is on top of the stack
            context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
            context.Rsp += 8;
            continue;
        }
        void* handler_data = nullptr;
        DWORD64 frame = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, context.Rip, function, &context, &handler_data, &frame, nullptr);
    }
    if (const char* dump = getenv("XD_FAULT_DUMP"); dump && xd_port_arena_size) {
        if (FILE* f = std::fopen(dump, "wb")) {
            std::fwrite(xd_port_arena_base, 1, xd_port_arena_size, f);
            std::fclose(f);
        }
    }
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

bool reserve(uint32_t arena_size)
{
#ifdef _WIN32
    // Room to report a stack overflow from the faulting fiber's own stack.
    ULONG guarantee = 64 * 1024;
    SetThreadStackGuarantee(&guarantee);
    SetUnhandledExceptionFilter(on_fault);
    void* window = VirtualAlloc2(GetCurrentProcess(), nullptr, kWindow, MEM_RESERVE | MEM_RESERVE_PLACEHOLDER,
                                 PAGE_NOACCESS, nullptr, 0);
    if (!window) return false;
#else
    void* window = mmap(nullptr, kWindow, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (window == MAP_FAILED) return false;
    struct sigaction action = {};
    action.sa_sigaction = on_fault;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);
    // Aborts and traps (unreachable code, failed checks) also print the host backtrace.
    sigaction(SIGABRT, &action, nullptr);
    sigaction(SIGILL, &action, nullptr);
    sigaction(SIGTRAP, &action, nullptr);
    sigaction(SIGFPE, &action, nullptr);
#endif
    xd_port_arena_base = static_cast<unsigned char*>(window);
    xd_port_arena_size = arena_size;
    return map_memory(arena_size);
}

uint64_t memory_load(uint32_t address, int bytes)
{
    const unsigned char* p = xd_guest_host(address);
    uint64_t v = 0;
    for (int i = 0; i < bytes; i++) v = (v << 8) | p[i];
    return v;
}

void memory_store(uint32_t address, uint64_t value, int bytes)
{
    unsigned char* p = xd_guest_host(address);
    for (int i = bytes - 1; i >= 0; i--, value >>= 8) p[i] = (unsigned char)value;
}

bool is_mmio(uint32_t address)
{
    return (address >> 24) == 0xCC;
}

uint32_t mmio_read(uint32_t address, int bytes)
{
    State& s = state();
    if (!s.mmio_read) xd_guest_fatal("hardware register read without a handler", address);
    return s.mmio_read(address, bytes);
}

void mmio_write(uint32_t address, uint32_t value, int bytes)
{
    State& s = state();
    if (!s.mmio_write) xd_guest_fatal("hardware register write without a handler", address);
    s.mmio_write(address, value, bytes);
}

} // namespace

extern "C" {

void xd_guest_fatal(const char* what, uint64_t value)
{
    std::fprintf(stderr, "xd-guest: %s: 0x%llx (guest sp 0x%08x)\n", what, (unsigned long long)value, xd_guest_sp);
    std::fflush(stderr);
    std::abort();
}

void xd_guest_div64_check(int64_t a, int64_t b, int32_t is_signed)
{
    if (b == 0) xd_guest_fatal("64-bit integer division by zero (MWCC __div2i/__div2u result not modelled)", uint64_t(a));
    if (is_signed && a == INT64_MIN && b == -1) xd_guest_fatal("64-bit signed division overflow (not modelled)", uint64_t(a));
}

uint32_t xd_fn_token(void* host_function)
{
    if (!host_function) return 0;
    State& s = state();
    std::lock_guard<std::mutex> guard(s.lock);
    auto it = s.tokens.find(host_function);
    if (it != s.tokens.end()) return it->second;
    uint32_t token = kTokenBase + uint32_t(s.functions.size()) * 4;
    s.functions.push_back(host_function);
    s.tokens.emplace(host_function, token);
    return token;
}

void* xd_fn_host(uint32_t token)
{
    State& s = state();
    uint32_t index = (token - kTokenBase) / 4;
    if (token < kTokenBase || (token & 3) || index >= s.functions.size())
        xd_guest_fatal("call through a non-function guest value", token);
    return s.functions[index];
}

// XD_STATIC_GUARD=1 (debugging): a red zone after every static object, checked
// by xd_guest_check_guards, catches writes past the end of guest objects.
constexpr uint32_t kGuardBytes = 64;
constexpr unsigned char kGuardFill = 0xA5;

bool guards_enabled()
{
    static const bool on = std::getenv("XD_STATIC_GUARD") != nullptr;
    return on;
}

uint32_t xd_guest_static_alloc(uint32_t size, uint32_t align)
{
    State& s = state();
    if (align < 4) align = 4;
    uint32_t address = (s.static_next + align - 1) & ~(align - 1);
    uint32_t pad = guards_enabled() ? kGuardBytes : 0;
    if (!s.static_next || address + uint64_t(size) + pad > s.static_end)
        xd_guest_fatal("guest static data does not fit", size);
    s.static_next = address + size + pad;
    if (pad) {
        std::memset(xd_guest_host(address + size), kGuardFill, pad);
        s.guards.emplace_back(address, size);
    }
    return address;
}

int xd_guest_check_guards(uint32_t* object, uint32_t* size, uint32_t* offset)
{
    State& s = state();
    for (auto it = s.guards.begin(); it != s.guards.end(); ++it) {
        const unsigned char* pad = xd_guest_host(it->first + it->second);
        for (uint32_t i = 0; i < kGuardBytes; i++)
            if (pad[i] != kGuardFill) {
                *object = it->first;
                *size = it->second;
                *offset = it->second + i;
                std::memset(xd_guest_host(it->first + it->second), kGuardFill, kGuardBytes);  // report once
                return 1;
            }
    }
    return 0;
}

void xd_guest_register_module(void (*phase1)(void), void (*phase2)(void))
{
    state().modules.push_back({phase1, phase2});
}

void xd_guest_register_ctor(uint32_t priority, void (XD_GUEST_ABI *ctor)(void))
{
    State& s = state();
    s.ctors.push_back({priority, s.ctors.size(), ctor});
}

void xd_guest_thread_stack(uint32_t stack_top)
{
    xd_guest_sp = stack_top & ~15u;
}

void xd_mmio_set_handlers(xd_mmio_read_fn read, xd_mmio_write_fn write)
{
    state().mmio_read = read;
    state().mmio_write = write;
}

uint8_t xd_volatile_load8(uint32_t a) { return is_mmio(a) ? uint8_t(mmio_read(a, 1)) : uint8_t(memory_load(a, 1)); }
uint16_t xd_volatile_load16(uint32_t a) { return is_mmio(a) ? uint16_t(mmio_read(a, 2)) : uint16_t(memory_load(a, 2)); }
uint32_t xd_volatile_load32(uint32_t a) { return is_mmio(a) ? mmio_read(a, 4) : uint32_t(memory_load(a, 4)); }
uint64_t xd_volatile_load64(uint32_t a)
{
    if (is_mmio(a)) return (uint64_t(mmio_read(a, 4)) << 32) | mmio_read(a + 4, 4);
    return memory_load(a, 8);
}
void xd_volatile_store8(uint32_t a, uint8_t v) { is_mmio(a) ? mmio_write(a, v, 1) : memory_store(a, v, 1); }
void xd_volatile_store16(uint32_t a, uint16_t v) { is_mmio(a) ? mmio_write(a, v, 2) : memory_store(a, v, 2); }
void xd_volatile_store32(uint32_t a, uint32_t v) { is_mmio(a) ? mmio_write(a, v, 4) : memory_store(a, v, 4); }
void xd_volatile_store64(uint32_t a, uint64_t v)
{
    if (is_mmio(a)) {
        mmio_write(a, uint32_t(v >> 32), 4);
        mmio_write(a, uint32_t(v), 4);
        return;
    }
    memory_store(a, v, 8);
}

int xd_guest_start(uint32_t arena_size, uint32_t static_base, uint32_t static_size, uint32_t stack_top)
{
    State& s = state();
    if (arena_size == 0 || arena_size > 0x20000000u) return 1;  // the uncached view ends below scratch
    if (!xd_port_arena_base && !reserve(arena_size)) return 1;
    uint64_t mem1_end = uint64_t(XD_MEM1_BASE) + xd_port_arena_size;
    if (static_base < XD_MEM1_BASE || static_base + uint64_t(static_size) > mem1_end) return 2;
    if (stack_top < XD_MEM1_BASE || stack_top > mem1_end) return 3;
    s.static_next = static_base;
    s.static_end = static_base + static_size;
    xd_guest_thread_stack(stack_top);
    for (Module& m : s.modules) m.phase1();
    xd_link_fixups();
    for (Module& m : s.modules) m.phase2();
    return 0;
}

uint32_t xd_guest_static_end(void)
{
    return state().static_next;
}

#ifdef _MSC_VER
void xd_link_fixups_default(void) {}
#pragma comment(linker, "/alternatename:xd_link_fixups=xd_link_fixups_default")
#else
__attribute__((weak)) void xd_link_fixups(void) {}
#endif

void xd_guest_run_ctors(void)
{
    State& s = state();
    std::stable_sort(s.ctors.begin(), s.ctors.end(),
                     [](const Ctor& a, const Ctor& b) { return a.priority < b.priority; });
    for (Ctor& c : s.ctors) c.function();
}

} // extern "C"
