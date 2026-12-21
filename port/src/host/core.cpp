// Host platform core: logging, guest strings/printf, time, fibers and the
// deferred-interrupt queue.
#include "host.hpp"
#include "fiber_switch.hpp"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <set>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
#if !XD_CTX_SWITCH
#include <ucontext.h>
#endif
#endif

namespace xdh {

static bool quiet()
{
    static int q = [] {
        const char* v = std::getenv("XD_LOG");
        return v && std::strcmp(v, "quiet") == 0 ? 1 : 0;
    }();
    return q != 0;
}

void log(const char* fmt, ...)
{
    if (quiet()) return;
    va_list ap;
    va_start(ap, fmt);
    std::fputs("[xd] ", stderr);
    std::vfprintf(stderr, fmt, ap);
    std::fputc('\n', stderr);
    va_end(ap);
}

void fatal(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    std::fputs("[xd] fatal: ", stderr);
    std::vfprintf(stderr, fmt, ap);
    std::fprintf(stderr, " (guest sp 0x%08x)\n", xd_guest_sp);
    va_end(ap);
    std::fflush(stderr);
    std::abort();
}

std::string guest_string(u32 address, size_t limit)
{
    std::string out;
    if (!address) return "(null)";
    for (size_t i = 0; i < limit; i++) {
        char c = char(rd8(address + u32(i)));
        if (!c) break;
        out += c;
    }
    return out;
}

// printf over a guest format and an xdlower overflow area: ints take 4 bytes,
// long long and double take 8 aligned to 8, all big-endian.
std::string guest_format(u32 format, u32 area)
{
    std::string out;
    u32 cursor = 0;
    auto take32 = [&]() {
        u32 v = rd32(area + cursor);
        cursor += 4;
        return v;
    };
    auto take64 = [&]() {
        cursor = (cursor + 7) & ~7u;
        u64 v = rd64(area + cursor);
        cursor += 8;
        return v;
    };
    std::string f = guest_string(format, 1 << 16);
    for (size_t i = 0; i < f.size(); i++) {
        if (f[i] != '%') {
            out += f[i];
            continue;
        }
        size_t start = i++;
        std::string spec = "%";
        while (i < f.size() && std::strchr("-+ #0", f[i])) spec += f[i++];
        if (i < f.size() && f[i] == '*') {
            spec += std::to_string(s32(take32()));
            i++;
        } else
            while (i < f.size() && isdigit((unsigned char)f[i])) spec += f[i++];
        if (i < f.size() && f[i] == '.') {
            spec += f[i++];
            if (i < f.size() && f[i] == '*') {
                spec += std::to_string(s32(take32()));
                i++;
            } else
                while (i < f.size() && isdigit((unsigned char)f[i])) spec += f[i++];
        }
        int longs = 0;
        bool half = false;
        while (i < f.size() && std::strchr("hlLqjzt", f[i])) {
            if (f[i] == 'l' || f[i] == 'q' || f[i] == 'j') longs++;
            if (f[i] == 'L') longs = 2;
            if (f[i] == 'h') half = true;
            i++;
        }
        if (i >= f.size()) {
            out += f.substr(start);
            break;
        }
        char conv = f[i];
        char buf[512];
        switch (conv) {
        case '%':
            out += '%';
            continue;
        case 'd':
        case 'i': {
            long long v = longs >= 2 ? (long long)take64() : (long long)s32(take32());
            if (half) v = s16(v);
            std::snprintf(buf, sizeof buf, (spec + "lld").c_str(), v);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            unsigned long long v = longs >= 2 ? take64() : take32();
            if (half) v = u16(v);
            std::snprintf(buf, sizeof buf, (spec + "ll" + conv).c_str(), v);
            break;
        }
        case 'c':
            std::snprintf(buf, sizeof buf, (spec + "c").c_str(), int(take32() & 0xff));
            break;
        case 'p':
            std::snprintf(buf, sizeof buf, "0x%08x", take32());
            break;
        case 's': {
            std::string s = guest_string(take32());
            std::snprintf(buf, sizeof buf, (spec + "s").c_str(), s.c_str());
            break;
        }
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G':
        case 'a':
        case 'A': {
            u64 bits = take64();
            double d;
            std::memcpy(&d, &bits, 8);
            std::snprintf(buf, sizeof buf, (spec + conv).c_str(), d);
            break;
        }
        case 'n':
            take32();
            buf[0] = 0;
            break;
        default:
            std::snprintf(buf, sizeof buf, "%s", f.substr(start, i - start + 1).c_str());
            break;
        }
        out += buf;
    }
    return out;
}

static u32 g_pool_next = 0, g_pool_end = 0;

void guest_pool_init(u32 base, u32 size)
{
    g_pool_next = base;
    g_pool_end = base + size;
}

u32 guest_alloc(u32 size, u32 align)
{
    u32 a;
    if (g_pool_end) {
        a = (g_pool_next + align - 1) & ~(align - 1);
        if (u64(a) + size > g_pool_end) fatal("host guest pool exhausted (%u bytes)", size);
        g_pool_next = a + size;
    } else {
        a = xd_guest_static_alloc(size, align);
    }
    std::memset(host(a), 0, size);
    return a;
}

// ---- time ----------------------------------------------------------------------

u64 host_nanos()
{
    static const auto start = std::chrono::steady_clock::now();
    return u64(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
}

u64 os_ticks()
{
    u64 ns = settings().virtual_clock ? vi_virtual_nanos() : host_nanos();
    return (ns / 1000000000ull) * kTimerClock + (ns % 1000000000ull) * kTimerClock / 1000000000ull;
}

// ---- fibers --------------------------------------------------------------------

struct Fiber {
    u32 guest_sp = 0;
#ifdef _WIN32
    void* handle = nullptr;
#else
#if XD_CTX_SWITCH
    void* sp = nullptr;  // saved stack pointer while switched out (fiber_switch.cpp)
#else
    ucontext_t context{};
#endif
    void* stack = nullptr;
    size_t stack_size = 0;
#endif
    void (*entry)(void*) = nullptr;
    void* arg = nullptr;
};

static thread_local Fiber* g_current = nullptr;
static Fiber g_root;

void fibers_init()
{
    if (g_current) return;
#ifdef _WIN32
    g_root.handle = ConvertThreadToFiber(nullptr);
    if (!g_root.handle) fatal("ConvertThreadToFiber failed");
#endif
    g_current = &g_root;
}

Fiber* fiber_current() { return g_current; }

#ifdef _WIN32
static void WINAPI fiber_start(void* param)
{
    Fiber* f = static_cast<Fiber*>(param);
    f->entry(f->arg);
    fatal("fiber entry returned");
}
#elif XD_CTX_SWITCH
static void fiber_start(void* param)
{
    Fiber* f = static_cast<Fiber*>(param);
    f->entry(f->arg);
    fatal("fiber entry returned");
}
#else
static void fiber_start(unsigned hi, unsigned lo)
{
    Fiber* f = reinterpret_cast<Fiber*>((uintptr_t(hi) << 32) | uintptr_t(lo));
    f->entry(f->arg);
    fatal("fiber entry returned");
}
#endif

Fiber* fiber_create(void (*entry)(void*), void* arg, size_t host_stack)
{
    Fiber* f = new Fiber;
    f->entry = entry;
    f->arg = arg;
#ifdef _WIN32
    f->handle = CreateFiber(host_stack, fiber_start, f);
    if (!f->handle) fatal("CreateFiber failed");
#else
    f->stack_size = host_stack;
    f->stack = mmap(nullptr, host_stack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (f->stack == MAP_FAILED) fatal("fiber stack allocation failed");
#if XD_CTX_SWITCH
    f->sp = xd_ctx_init(static_cast<char*>(f->stack) + host_stack, fiber_start, f);
#else
    getcontext(&f->context);
    f->context.uc_stack.ss_sp = f->stack;
    f->context.uc_stack.ss_size = host_stack;
    f->context.uc_link = nullptr;
    uintptr_t p = reinterpret_cast<uintptr_t>(f);
    makecontext(&f->context, reinterpret_cast<void (*)()>(fiber_start), 2, unsigned(p >> 32), unsigned(p & 0xffffffffu));
#endif
#endif
    return f;
}

void fiber_switch(Fiber* to)
{
    Fiber* from = g_current;
    if (to == from) return;
    from->guest_sp = xd_guest_sp;
    g_current = to;
    xd_guest_sp = to->guest_sp;
#ifdef _WIN32
    SwitchToFiber(to->handle);
#elif XD_CTX_SWITCH
    xd_ctx_switch(&from->sp, to->sp);
#else
    swapcontext(&from->context, &to->context);
#endif
    // Resumed: restore our own guest stack pointer.
    xd_guest_sp = from->guest_sp;
}

void fiber_destroy(Fiber* f)
{
    if (!f || f == &g_root || f == g_current) return;
#ifdef _WIN32
    DeleteFiber(f->handle);
#else
    munmap(f->stack, f->stack_size);
#endif
    delete f;
}

// ---- deferred interrupts ---------------------------------------------------------

static std::deque<std::function<void()>> g_pending;
static int g_pumping = 0;
static u64 g_pumped = 0;  // deferred work items run

u64 pump_events() { return g_pumped + vi_retrace_count(); }
bool pumping() { return g_pumping != 0; }

void defer(std::function<void()> work) { g_pending.push_back(std::move(work)); }

void pump()
{
    if (g_pumping) return;
    g_pumping++;
    vi_pump();
    while (!g_pending.empty()) {
        auto work = std::move(g_pending.front());
        g_pending.pop_front();
        g_pumped++;
        work();
    }
    g_pumping--;
}

static Settings g_settings;
Settings& settings() { return g_settings; }

} // namespace xdh

using namespace xdh;

// Called by generated stubs for guest imports the host does not implement.
// XD_STRICT_STUBS=1 makes the first call fatal.
extern "C" void xd_host_stub(const char* name)
{
    static std::set<std::string> seen;
    static int strict = [] {
        const char* v = std::getenv("XD_STRICT_STUBS");
        return v && *v == '1';
    }();
    if (strict) fatal("unimplemented host function %s", name);
    if (seen.insert(name).second) std::fprintf(stderr, "[xd] stub: %s\n", name);
}

// ---- stall watchdog (development) --------------------------------------------------------
// XD_WATCHDOG=<seconds>: when no retrace is delivered for that long, print the
// host call stack (module-relative addresses for llvm-symbolizer) and exit.
#ifndef _WIN32
#include <atomic>
#include <csignal>
#include <dlfcn.h>
#if defined(__linux__)
#include <elf.h>
#endif
#include <execinfo.h>
#include <vector>
#include <pthread.h>
#include <thread>
#include <unistd.h>

namespace xdh {

static std::atomic<u64> g_progress{0};
static pthread_t g_main_thread;

void watchdog_progress() { g_progress.fetch_add(1, std::memory_order_relaxed); }

void gp_debug_dump();

static void watchdog_dump(int)
{
    gp_debug_dump();
    void* frames[64];
    int n = backtrace(frames, 64);
    Dl_info info{};
    dladdr(reinterpret_cast<void*>(&watchdog_dump), &info);
    char line[96];
    int len = std::snprintf(line, sizeof line, "[xd] watchdog: no retrace progress; stack (module offsets):\n");
    (void)!write(2, line, size_t(len));
    for (int i = 0; i < n; i++) {
        len = std::snprintf(line, sizeof line, "  0x%zx\n",
                            size_t(reinterpret_cast<char*>(frames[i]) - static_cast<char*>(info.dli_fbase)));
        (void)!write(2, line, size_t(len));
    }
    std::_Exit(3);
}

void debug_backtrace(const char* what);

// Names the guest static object at an address: the xdg_ holder symbol (from this
// executable's ELF symbol table) whose value is that address. Debugging only.
std::string guest_object_name(u32 address)
{
#if !defined(__linux__)
    (void)address;
    return "?";  // ELF symbol lookup only
#else
    std::FILE* f = std::fopen("/proc/self/exe", "rb");
    if (!f) return "?";
    std::vector<unsigned char> elf;
    std::fseek(f, 0, SEEK_END);
    elf.resize(size_t(std::ftell(f)));
    std::fseek(f, 0, SEEK_SET);
    size_t got = std::fread(elf.data(), 1, elf.size(), f);
    std::fclose(f);
    if (got != elf.size() || elf.size() < sizeof(Elf64_Ehdr)) return "?";
    auto* eh = reinterpret_cast<const Elf64_Ehdr*>(elf.data());
    auto* sh = reinterpret_cast<const Elf64_Shdr*>(elf.data() + eh->e_shoff);
    Dl_info info{};
    dladdr(reinterpret_cast<void*>(&guest_object_name), &info);
    for (int i = 0; i < eh->e_shnum; i++) {
        if (sh[i].sh_type != SHT_SYMTAB) continue;
        auto* syms = reinterpret_cast<const Elf64_Sym*>(elf.data() + sh[i].sh_offset);
        const char* names = reinterpret_cast<const char*>(elf.data() + sh[sh[i].sh_link].sh_offset);
        for (size_t k = 0; k < sh[i].sh_size / sizeof(Elf64_Sym); k++) {
            const Elf64_Sym& s = syms[k];
            if (ELF64_ST_TYPE(s.st_info) != STT_OBJECT || s.st_size != 4) continue;
            const char* name = names + s.st_name;
            if (std::strncmp(name, "xdg_", 4) != 0) continue;
            const u32* holder = reinterpret_cast<const u32*>(static_cast<char*>(info.dli_fbase) + s.st_value);
            if (*holder == address) return name + 4;
        }
    }
    return "?";
#endif
}

// XD_STATIC_GUARD=1: reports writes past the end of guest static objects.
void check_static_guards()
{
    static const bool on = std::getenv("XD_STATIC_GUARD") != nullptr;
    if (!on) return;
    u32 object, size, offset;
    while (xd_guest_check_guards(&object, &size, &offset)) {
        log("static guard: write at +0x%x past %s (0x%08x, %u bytes); value there 0x%08x", offset,
            guest_object_name(object).c_str(), object, size, rd32((object + offset) & ~3u));
        debug_backtrace("guard check");
    }
}

// Prints the host call stack as module offsets (symbolize with llvm-symbolizer).
void debug_backtrace(const char* what)
{
    void* frames[16];
    int n = backtrace(frames, 16);
    Dl_info info{};
    dladdr(reinterpret_cast<void*>(&debug_backtrace), &info);
    std::fprintf(stderr, "[xd] backtrace (%s):", what);
    for (int i = 1; i < n; i++)
        std::fprintf(stderr, " 0x%zx", size_t(reinterpret_cast<char*>(frames[i]) - static_cast<char*>(info.dli_fbase)));
    std::fputc('\n', stderr);
}

void watchdog_start()
{
    const char* v = std::getenv("XD_WATCHDOG");
    if (!v || !*v) return;
    int seconds = std::atoi(v);
    if (seconds <= 0) return;
    g_main_thread = pthread_self();
    std::signal(SIGUSR2, watchdog_dump);
    std::thread([seconds] {
        u64 last = g_progress.load();
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(seconds));
            u64 now = g_progress.load();
            if (now == last) {
                pthread_kill(g_main_thread, SIGUSR2);
                return;
            }
            last = now;
        }
    }).detach();
}

} // namespace xdh
#else
namespace xdh {
void check_static_guards() {}
void debug_backtrace(const char*) {}
void watchdog_progress() {}
void watchdog_start() {}
} // namespace xdh
#endif
