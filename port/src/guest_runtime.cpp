// Host runtime for lowered guest code. See port/include/port/guest_runtime.h.
#include "port/guest_runtime.h"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/mman.h>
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
    void (*function)(void);
};

struct State {
    std::mutex lock;
    std::vector<void*> functions;
    std::unordered_map<void*, uint32_t> tokens;
    std::vector<Module> modules;
    std::vector<Ctor> ctors;
    uint32_t static_next = 0, static_end = 0;
};

State& state()
{
    static State s;
    return s;
}

[[noreturn]] void fatal(const char* what, uint64_t value)
{
    std::fprintf(stderr, "xd-guest: %s: 0x%llx\n", what, (unsigned long long)value);
    std::fflush(stderr);
    std::abort();
}

bool reserve(uint32_t arena_size)
{
#ifdef _WIN32
    void* window = VirtualAlloc(nullptr, kWindow, MEM_RESERVE, PAGE_NOACCESS);
    if (!window) return false;
    if (!VirtualAlloc(window, arena_size, MEM_COMMIT, PAGE_READWRITE)) return false;
#else
    void* window = mmap(nullptr, kWindow, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (window == MAP_FAILED) return false;
    if (mprotect(window, arena_size, PROT_READ | PROT_WRITE) != 0) return false;
#endif
    xd_port_arena_base = static_cast<unsigned char*>(window);
    xd_port_arena_size = arena_size;
    return true;
}

} // namespace

extern "C" {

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
    if (token < kTokenBase || (token & 3) || index >= s.functions.size()) fatal("call through a non-function guest value", token);
    return s.functions[index];
}

uint32_t xd_guest_static_alloc(uint32_t size, uint32_t align)
{
    State& s = state();
    if (align < 4) align = 4;
    uint32_t address = (s.static_next + align - 1) & ~(align - 1);
    if (!s.static_next || address + uint64_t(size) > s.static_end) fatal("guest static data does not fit", size);
    s.static_next = address + size;
    return address;
}

void xd_guest_register_module(void (*phase1)(void), void (*phase2)(void))
{
    state().modules.push_back({phase1, phase2});
}

void xd_guest_register_ctor(uint32_t priority, void (*ctor)(void))
{
    State& s = state();
    s.ctors.push_back({priority, s.ctors.size(), ctor});
}

void xd_guest_thread_stack(uint32_t stack_top)
{
    xd_guest_sp = stack_top & ~15u;
}

int xd_guest_start(uint32_t arena_size, uint32_t static_base, uint32_t static_size, uint32_t stack_top)
{
    State& s = state();
    if (!xd_port_arena_base && !reserve(arena_size)) return 1;
    uint64_t arena_end = 0x80000000ull + arena_size;
    if (static_base < 0x80000000u || static_base + uint64_t(static_size) > arena_end) return 2;
    if (stack_top < 0x80000000u || stack_top > arena_end) return 3;
    s.static_next = static_base;
    s.static_end = static_base + static_size;
    xd_guest_thread_stack(stack_top);
    for (Module& m : s.modules) m.phase1();
    for (Module& m : s.modules) m.phase2();
    std::stable_sort(s.ctors.begin(), s.ctors.end(),
                     [](const Ctor& a, const Ctor& b) { return a.priority < b.priority; });
    for (Ctor& c : s.ctors) c.function();
    return 0;
}

} // extern "C"
