// VI (video interface) timing, PAD and SI replacements.
#include "host.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#if defined(__linux__)
#include <dlfcn.h>
#endif
#include <thread>

using namespace xdh;

namespace xdh {
void debug_backtrace(const char* what);
void check_static_guards();
s32 fps60_lock_rate();  // hooks.cpp
void fps60_set_lock(s32 rate);
}

XDG u8 xdg_GSgfxVideoGetVsyncRate();
XDG u8 xdg_GSgfxVideoGetLockFrameActive();
XDG s32 xdg_GSgfxVideoGetLockFrameRate();

namespace {

constexpr u64 kRetraceNs = 1000000000ull * 1001 / 60000;  // NTSC 59.94 Hz

u32 g_pre_cb = 0, g_post_cb = 0, g_pad_cb = 0;
u32 g_retraces = 0;
u64 g_next_retrace = 0;
u64 g_retrace_host = 0;      // host_nanos() at the last retrace
u64 g_virtual_base = 0;      // host_nanos() at the first retrace
// Retraces delivered while the guest ran without waiting for one. A game frame
// on hardware lasts only as long as its guest work, but here a slow host
// stretch would hand that frame wall-clock retraces and make it long. XD steps
// movement and collision by the measured frame length, and with 5+ vsync frames
// its own wall test can tunnel the player out of the map (lab elevator door).
// So while busy, one retrace is delivered and further ones are held until the
// guest waits; a guest that spins without waiting still gets one every
// kBusyForceNs. Slow hosts then slow the game down, as an emulator would.
u32 g_busy_retraces = 0;
u64 g_busy_last = 0;
u32 g_busy_held = 0;  // pumps that held a due retrace, per report window
u32 g_busy_max = 0;   // most retraces one busy stretch received, per report window
const bool g_busy_hold = getenv("XD_NO_BUSY_HOLD") == nullptr;  // A/B switch for measurements
constexpr u64 kBusyForceNs = 4 * (1000000000ull * 1001 / 60000);
u32 g_fps60_resets = 0;
u32 g_report_frame_buffers = 0;
u64 g_idle_ns = 0, g_report_host = 0;  // host time spent sleeping for the VI clock

void idle_sleep(u64 ns)
{
    const u64 start = host_nanos();
    std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
    g_idle_ns += host_nanos() - start;
}
u32 g_field = 0;
u32 g_flushes = 0, g_frame_buffer = 0, g_frame_buffers_set = 0;
bool g_black = true;
u64 g_report_at = 0;

void debug_backtrace_at(u32 retrace)
{
    // XD_BT_AT=N[,M...]: print the host stack (guest frames included) at those retraces.
    static const char* at = std::getenv("XD_BT_AT");
    if (!at) return;
    for (const char* p = at; *p;) {
        char* end;
        unsigned long n = std::strtoul(p, &end, 10);
        if (end == p) break;
        if (n == retrace) debug_backtrace("retrace");
        p = *end ? end + 1 : end;
    }
}

// XD_HEAP_CHECK=ADDR:N walks XD's GSmem heaps (N 48-byte descriptors at ADDR,
// the game's HeapArray; 0x80507da0:4 in retail) every retrace and reports the
// first broken free or allocated list.
void check_heaps()
{
    static u32 table = 0, count = 0;
    static bool parsed = false, reported = false;
    if (!parsed) {
        parsed = true;
        if (const char* v = std::getenv("XD_HEAP_CHECK")) {
            char* end;
            table = u32(std::strtoul(v, &end, 0));
            count = *end == ':' ? u32(std::strtoul(end + 1, nullptr, 0)) : 4;
        }
    }
    if (!table || reported) return;
    auto valid = [](u32 p) { return p >= 0x80000000u && p < 0x81800000u && (p & 3) == 0; };
    for (u32 h = 0; h < count; h++) {
        const u32 desc = table + 48 * h;
        if (s32(rd32(desc)) <= 0) continue;
        const bool external = rd32(desc + 0x14) != 0;  // areas are ARAM offsets
        const char* names[2] = {"free", "allocated"};
        for (int list = 0; list < 2; list++) {
            u32 prev = 0, cell = rd32(desc + 4 + 4 * list);
            for (u32 n = 0; cell; n++) {
                const char* why = nullptr;
                if (!valid(cell)) why = "cell pointer";
                else if (rd32(cell) != prev) why = "prev link";
                else if (!external && !valid(rd32(cell + 12))) why = "area";
                else if (s32(rd32(cell + 8)) <= 0) why = "size";
                else if (n > 200000) why = "cycle";
                if (why) {
                    reported = true;
                    log("heap check (retrace %u): heap %u %s list broken at entry %u (%s): cell 0x%08x after 0x%08x",
                        g_retraces, h, names[list], n, why, cell, prev);
                    if (valid(cell))
                        log("  cell: prev 0x%08x next 0x%08x size 0x%x area 0x%08x", rd32(cell), rd32(cell + 4),
                            rd32(cell + 8), rd32(cell + 12));
                    if (valid(prev))
                        log("  previous: prev 0x%08x next 0x%08x size 0x%x area 0x%08x", rd32(prev), rd32(prev + 4),
                            rd32(prev + 8), rd32(prev + 12));
                    debug_backtrace("heap check");
                    return;
                }
                prev = cell;
                cell = rd32(cell + 4);
            }
        }
    }
}

#if defined(__linux__)
extern "C" char __data_start[], _end[];
#endif

// XD_DUMP_AT=RETRACE:PATH writes MEM1 to PATH and, on Linux, the executable's
// data and bss (guest global holders) to PATH.host, logging the link address of
// its first byte, so holder values can be read offline by their nm addresses.
void dump_at(u32 retrace)
{
    static const char* v = std::getenv("XD_DUMP_AT");
    if (!v || u32(std::strtoul(v, nullptr, 10)) != retrace) return;
    const char* colon = std::strchr(v, ':');
    if (!colon) return;
    std::string path = colon + 1;
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(xd_port_arena_base, 1, XD_MEM1_SIZE, f);
        std::fclose(f);
    }
#if defined(__linux__)
    Dl_info info{};
    dladdr(reinterpret_cast<void*>(&dump_at), &info);
    if (FILE* f = std::fopen((path + ".host").c_str(), "wb")) {
        std::fwrite(__data_start, 1, size_t(_end - __data_start), f);
        std::fclose(f);
    }
    log("dumped MEM1 at retrace %u to %s (host data at link address 0x%zx)", retrace, path.c_str(),
        size_t(uintptr_t(__data_start) - uintptr_t(info.dli_fbase)));
#else
    log("dumped MEM1 at retrace %u to %s", retrace, path.c_str());
#endif
}

// 60 FPS (preview, --fps60): XD presents every second retrace while its frame
// lock is active with rate 1. Clearing the lock rate before the game's own
// pre-retrace callback lets it present on every retrace; the game's later
// GSgfxVideoSetLockFrameRate(1) calls are undone at the next retrace. Battle-start
// effects and moving lifts count frames, so the game's own rate returns while one runs. Game
// timing follows the measured frame time (GSgfxVideoGetLastRenderTime returns
// it while the lock is active), and the VI clock, OSGetTime and audio rate are
// unchanged. This mirrors the recomp's XD_60FPS hook.
void fps60_retrace()
{
    if (xdg_GSgfxVideoGetVsyncRate() != 60 || xdg_GSgfxVideoGetLockFrameActive() != 1) return;
    const s32 rate = fps60_lock_rate();
    if (xdg_GSgfxVideoGetLockFrameRate() != rate) {
        fps60_set_lock(rate);
        if (g_fps60_resets++ == 0) log("fps60: frame lock cleared at retrace %u", g_retraces);
    }
}

void retrace()
{
    g_retrace_host = host_nanos();
    if (!g_virtual_base) g_virtual_base = g_retrace_host;
    debug_backtrace_at(g_retraces);
    dump_at(g_retraces);
    check_static_guards();
    check_heaps();
    if (settings().fps60) fps60_retrace();
    if (g_pre_cb) call<void>(g_pre_cb, g_retraces);
    g_retraces++;
    g_field ^= 1;
    watchdog_progress();
    if (g_post_cb) call<void>(g_post_cb, g_retraces);
    if (g_pad_cb) call<void>(g_pad_cb);
    ai_retrace();
    render_retrace(g_retraces);
    u64 max = settings().max_frames;
    if (g_retraces >= g_report_at) {
        const GpStats& gp = gp_stats();
        log("retrace %u: %u VIFlush, %u frame buffers set, black=%d, %.1fs; GP %llu cmds %llu draws %llu DLs "
            "%llu EFB copies (%llu to XFB)",
            g_retraces, g_flushes, g_frame_buffers_set, int(g_black), double(host_nanos()) / 1e9,
            (unsigned long long)gp.commands, (unsigned long long)gp.draws, (unsigned long long)gp.display_lists,
            (unsigned long long)gp.efb_copies, (unsigned long long)gp.xfb_copies);
        if (g_report_at) {
            const u32 interval = g_retraces - (g_report_at - 300);
            const u64 wall = g_retrace_host - g_report_host;
            log("  presented %u frames in the last %u retraces (%.1f per 59.94)%s; idle %.0f%% of %.2fs",
                g_frame_buffers_set - g_report_frame_buffers, interval,
                interval ? 59.94 * (g_frame_buffers_set - g_report_frame_buffers) / interval : 0.0,
                settings().fps60 ? "; fps60 on" : "", wall ? 100.0 * double(g_idle_ns) / double(wall) : 0.0,
                double(wall) / 1e9);
            if (g_busy_held || g_busy_max > 1)
                log("  busy: up to %u retraces in one stretch without a guest wait; %u pumps held a due retrace",
                    g_busy_max, g_busy_held);
            if (g_profile && wall) {
                const auto pct = [&](int s) { return 100.0 * double(g_profile_ns[s]) / double(wall); };
                log("  profile: GP %.0f%% (bridge %.0f%%), retrace/poll %.0f%%, AI callback %.0f%% (DSP %.0f%%, audio out %.0f%%), "
                    "guest+other %.0f%%",
                    pct(kProfGp), pct(kProfRender), pct(kProfPoll), pct(kProfAi), pct(kProfDsp), pct(kProfAudio),
                    100.0 - pct(kProfGp) - pct(kProfPoll) - pct(kProfAi) -
                        100.0 * double(g_idle_ns) / double(wall));
            }
        }
        for (u64& ns : g_profile_ns) ns = 0;
        g_idle_ns = 0;
        g_busy_held = 0;
        g_busy_max = 0;
        g_report_host = g_retrace_host;
        g_report_frame_buffers = g_frame_buffers_set;
        render_report();
        g_report_at = g_retraces + 300;
    }
    if (max && g_retraces >= max) {
        log("stopping after %u retraces (%u VIFlush, %u frame buffers set)", g_retraces, g_flushes,
            g_frame_buffers_set);
        render_report();
        render_shutdown();
        std::fflush(stdout);
        std::exit(0);
    }
}

} // namespace

namespace xdh {

u32 vi_retrace_count() { return g_retraces; }

// Deterministic mode: each read of the clock advances it by a fixed step within
// the current retrace, so OS time depends only on how the guest ran.
u64 g_det_reads = 0;
constexpr u64 kDetStepNs = 2000;
// Without a wait, a retrace is forced after this many pumps (guest busy loops).
constexpr u64 kDetForcePumps = 4000000;
u64 g_det_pumps = 0;
bool g_det_due = false;

u64 vi_virtual_nanos()
{
    if (settings().deterministic) {
        u64 within = ++g_det_reads * kDetStepNs;
        if (within >= kRetraceNs) within = kRetraceNs - 1;
        return u64(g_retraces) * kRetraceNs + within;
    }
    // Boot before the first retrace runs on host time.
    if (!g_virtual_base) return host_nanos();
    u64 within = host_nanos() - g_retrace_host;
    if (within >= kRetraceNs) within = kRetraceNs - 1;
    return g_virtual_base + u64(g_retraces) * kRetraceNs + within;
}

void vi_init_host() { g_next_retrace = host_nanos() + kRetraceNs; }

void vi_note_wait() { g_busy_retraces = 0; }

void vi_idle_wait()
{
    g_busy_retraces = 0;
    if (settings().deterministic) {
        g_det_due = true;
        return;
    }
    if (settings().unthrottled) {
        g_next_retrace = host_nanos();
        return;
    }
    u64 now = host_nanos();
    if (now < g_next_retrace) {
        u64 wait = g_next_retrace - now;
        if (wait > 1000000) wait = 1000000;
        idle_sleep(wait);
    }
}

// Delivers retraces that are due by the host clock.
void vi_pump()
{
    os_pump_alarms();
    if (!interrupts_enabled()) return;
    if (settings().deterministic) {
        if (g_det_due || ++g_det_pumps >= kDetForcePumps) {
            g_det_due = false;
            g_det_pumps = 0;
            g_det_reads = 0;
            retrace();
        }
        return;
    }
    u64 now = host_nanos();
    if (now < g_next_retrace) return;
    if (g_busy_hold && g_busy_retraces && now - g_busy_last < kBusyForceNs) {
        g_busy_held++;
        return;
    }
    g_next_retrace += kRetraceNs;
    if (now >= g_next_retrace) g_next_retrace = now + kRetraceNs;  // fell behind: drop
    g_busy_retraces++;
    if (g_busy_retraces > g_busy_max) g_busy_max = g_busy_retraces;
    g_busy_last = now;
    retrace();
}

} // namespace xdh

XDG void xdg_VIInit() {}
XDG void xdg_VIConfigure(u32 mode) { log("VIConfigure: tv mode %u, fb %ux%u", rd32(mode), rd16(mode + 4), rd16(mode + 8)); }
XDG void xdg_VIFlush() { g_flushes++; }
XDG void xdg_VISetBlack(u32 black) { g_black = black != 0; }
XDG void xdg_VISetNextFrameBuffer(u32 fb)
{
    g_frame_buffer = fb;
    g_frame_buffers_set++;
}
XDG u32 xdg_VIGetNextField() { return g_field; }
XDG u32 xdg_VIGetTvFormat() { return 0; }
XDG u32 xdg_VIGetDTVStatus() { return 0; }
XDG u32 xdg_VISetPreRetraceCallback(u32 cb)
{
    u32 old = g_pre_cb;
    g_pre_cb = cb;
    return old;
}
XDG u32 xdg_VISetPostRetraceCallback(u32 cb)
{
    u32 old = g_post_cb;
    g_post_cb = cb;
    return old;
}

XDG void xdg_VIWaitForRetrace()
{
    u32 target = g_retraces + 1;
    g_busy_retraces = 0;
    while (g_retraces < target) {
        os_yield();
        if (g_retraces >= target) break;
        if (settings().deterministic) {
            g_det_due = true;
        } else if (settings().unthrottled) {
            g_next_retrace = host_nanos();
        } else {
            u64 now = host_nanos();
            if (now + 200000 < g_next_retrace)
                idle_sleep(g_next_retrace - now - 200000);
        }
        pump();
    }
}

// ---- PAD / SI ----------------------------------------------------------------------

XDG u32 xdg_PADInit() { return 1; }
XDG u32 xdg_PADReset(u32) { return 1; }
XDG void xdg_PADRecalibrate(u32) {}
XDG void xdg_PADSetAnalogMode(u32) {}
XDG void xdg_PADControlAllMotors(u32 commands)
{
    u32 c[4];
    for (u32 i = 0; i < 4; i++) c[i] = rd32(commands + 4 * i);
    // PAD_MOTOR_RUMBLE is 1: log the first start, so runs show whether the game rumbles.
    static bool logged = false;
    if (!logged && c[0] == 1) {
        logged = true;
        log("rumble: first start on port 1 at retrace %u", g_retraces);
    }
    render_rumble(c);
}
XDG u32 xdg_PADSetSamplingCallback(u32 cb)
{
    u32 old = g_pad_cb;
    g_pad_cb = cb;
    return old;
}
XDG u32 xdg_PADRead(u32 status)
{
    XdrPad pads[4];
    render_pad(pads);
    for (u32 i = 0; i < 4; i++) {
        const u32 s = status + i * 12;  // retail PADStatus, big-endian
        const XdrPad& p = pads[i];
        std::memset(host(s), 0, 12);
        wr16(s + 0, p.button);
        wr8(s + 2, u8(p.stick_x));
        wr8(s + 3, u8(p.stick_y));
        wr8(s + 4, u8(p.substick_x));
        wr8(s + 5, u8(p.substick_y));
        wr8(s + 6, p.trigger_left);
        wr8(s + 7, p.trigger_right);
        wr8(s + 8, p.analog_a);
        wr8(s + 9, p.analog_b);
        wr8(s + 10, u8(p.err));
    }
    return 0;
}
XDG u32 xdg_SIProbe(u32 chan) { return chan == 0 ? 0x09000000u : 0x00000008u; }
XDG void xdg_SISetSamplingRate(u32) {}
