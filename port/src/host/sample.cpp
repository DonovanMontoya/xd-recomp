// XD_SAMPLE=PATH (Windows): statistical CPU profile of the game thread.
//
// A sampler thread suspends the game thread about once per millisecond, unwinds
// its stack and records the raw return addresses into a preallocated buffer (no
// allocation or loader calls while the game thread is suspended). At exit the
// samples are written with the module list, for scripts/port_profile.py to
// resolve with llvm-symbolizer against the PDBs. XD_SAMPLE_FROM=N starts at
// retrace N. Linux uses perf instead.
#include "host.hpp"

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace xdh {
namespace {

constexpr size_t kCapacity = 16u << 20;  // addresses (128 MiB)
constexpr int kDepth = 48;

std::vector<u64> g_buffer;
std::atomic<size_t> g_used{0};
std::atomic<bool> g_stop{false};
u64 g_samples = 0;
std::string g_path;
u32 g_from = 0;
HANDLE g_target = nullptr;

void sampler()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    while (!g_stop.load(std::memory_order_relaxed)) {
        LARGE_INTEGER due;
        due.QuadPart = -10000;  // 1 ms
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, INFINITE);
        else
            Sleep(1);
        if (vi_retrace_count() < g_from) continue;
        size_t used = g_used.load(std::memory_order_relaxed);
        if (used + kDepth + 1 > kCapacity) break;
        if (SuspendThread(g_target) == DWORD(-1)) break;
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(g_target, &context)) {
            u64* out = g_buffer.data() + used;
            size_t n = 0;
            for (int i = 0; i < kDepth && context.Rip; i++) {
                out[1 + n++] = context.Rip;
                DWORD64 image = 0;
                PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image, nullptr);
                if (!function) {
                    if (i) break;  // only the top frame may be a leaf without unwind data
                    context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
                    context.Rsp += 8;
                    continue;
                }
                void* handler_data = nullptr;
                DWORD64 frame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, context.Rip, function, &context, &handler_data, &frame,
                                 nullptr);
            }
            out[0] = n;
            g_used.store(used + 1 + n, std::memory_order_relaxed);
            g_samples++;
        }
        ResumeThread(g_target);
    }
    if (timer) CloseHandle(timer);
}

std::thread g_thread;

void write_samples()
{
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    FILE* f = std::fopen(g_path.c_str(), "w");
    if (!f) return;
    HMODULE modules[1024];
    DWORD needed = 0;
    if (EnumProcessModules(GetCurrentProcess(), modules, sizeof modules, &needed)) {
        for (DWORD i = 0; i < needed / sizeof(HMODULE); i++) {
            MODULEINFO info{};
            char name[MAX_PATH];
            if (!GetModuleInformation(GetCurrentProcess(), modules[i], &info, sizeof info)) continue;
            if (!GetModuleFileNameA(modules[i], name, sizeof name)) continue;
            std::fprintf(f, "module %llx %lx %s\n", (unsigned long long)uintptr_t(info.lpBaseOfDll),
                         (unsigned long)info.SizeOfImage, name);
        }
    }
    const size_t used = g_used.load();
    for (size_t i = 0; i < used;) {
        const size_t n = size_t(g_buffer[i++]);
        std::fputs("sample", f);
        for (size_t k = 0; k < n; k++) std::fprintf(f, " %llx", (unsigned long long)g_buffer[i + k]);
        std::fputc('\n', f);
        i += n;
    }
    std::fclose(f);
    log("sampler: wrote %llu samples to %s", (unsigned long long)g_samples, g_path.c_str());
}

} // namespace

void sampler_start()
{
    const char* path = std::getenv("XD_SAMPLE");
    if (!path || !*path) return;
    g_path = path;
    if (const char* from = std::getenv("XD_SAMPLE_FROM")) g_from = u32(std::strtoul(from, nullptr, 10));
    g_buffer.resize(kCapacity);
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_target,
                    THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
    g_thread = std::thread(sampler);
    std::atexit(write_samples);
    log("sampler: sampling the game thread from retrace %u into %s", g_from, path);
}

} // namespace xdh
#else
namespace xdh {
void sampler_start() {}
} // namespace xdh
#endif
