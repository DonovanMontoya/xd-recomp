// Dolphin OS replacement: low-memory globals, arena, time, reports,
// interrupts, cooperative OS threads on fibers, alarms and GSthread fibers.
#include "host.hpp"

#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

using namespace xdh;

namespace {

constexpr size_t kHostStack = 4u << 20;

u32 g_arena_lo = 0, g_arena_hi = 0;
bool g_interrupts = true;
u64 g_time_base = 0;  // OS ticks at boot since 2000-01-01
u32 g_progressive = 0, g_sound_mode = 1;

// ---- OS threads ----------------------------------------------------------------

struct OsThread {
    u32 guest = 0;  // OSThread address
    Fiber* fiber = nullptr;
    u32 entry = 0, param = 0, stack_top = 0;
    s32 suspend = 0;
    bool done = false;
    u32 sleep_queue = 0;  // OSThreadQueue the thread sleeps on

    bool runnable() const { return !done && suspend <= 0 && !sleep_queue; }
};

std::vector<OsThread*> g_threads;  // [0] is the main thread
OsThread* g_current_thread = nullptr;

OsThread* find_thread(u32 guest)
{
    for (OsThread* t : g_threads)
        if (t->guest == guest) return t;
    return nullptr;
}

void thread_main(void* arg)
{
    OsThread* t = static_cast<OsThread*>(arg);
    xd_guest_thread_stack(t->stack_top);
    call<u32>(t->entry, t->param);
    t->done = true;
    log("OS thread 0x%08x exited", t->guest);
    for (;;) {
        os_yield();  // done threads are never resumed once another thread runs
        vi_idle_wait();
    }
}

// ---- alarms ----------------------------------------------------------------

struct Alarm {
    u32 guest;
    u64 fire;
    u32 handler;
};
std::vector<Alarm> g_alarms;

void alarms_pump()
{
    if (g_alarms.empty()) return;
    u64 now = g_time_base + os_ticks();
    for (size_t i = 0; i < g_alarms.size();) {
        if (g_alarms[i].fire <= now) {
            Alarm a = g_alarms[i];
            g_alarms.erase(g_alarms.begin() + i);
            call<void>(a.handler, a.guest, u32(0));
        } else
            i++;
    }
}

// ---- GSthread fibers -----------------------------------------------------------

struct GsThread {
    u32 thread = 0, reg_state = 0, stack_adjust = 0, exit_func = 0;
    Fiber* fiber = nullptr;
    Fiber* caller = nullptr;
    bool done = false;
};
std::map<u32, GsThread*> g_gs;
GsThread* g_gs_current = nullptr;

void gs_main(void* arg)
{
    GsThread* g = static_cast<GsThread*>(arg);
    u32 rs = g->reg_state;
    xd_guest_thread_stack(g->stack_adjust + rd32(rs + 4));
    u32 entry = rd32(rs + 0x80);
    u32 a[8];
    for (int i = 0; i < 8; i++) a[i] = rd32(rs + 0xc + 4 * i);
    // Most thread entries return void, so their "result" would be whatever the
    // host left in the return register: the low half of a host pointer, which
    // threadExitFunc then stores in guest memory (thread->result). On hardware
    // it is equally indeterminate r3, and GSthreadClose, its only reader, has
    // no caller that uses it, so pass 0 to keep runs deterministic.
    call<void>(entry, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
    call<void>(g->exit_func, u32(0));
    g->done = true;
    for (;;) fiber_switch(g->caller);
}

} // namespace

namespace xdh {

u32 os_main_thread() { return g_threads.empty() ? 0 : g_threads[0]->guest; }

void os_init()
{
    fibers_init();
    // OSGetTime counts from 2000-01-01 like the GameCube RTC.
    // Deterministic runs start at one local time, 2005-12-31 19:00, in every time zone.
    std::time_t now = 1136055600;
    if (!settings().deterministic) {
        now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
        now = _mkgmtime(&local);  // local time as if it were UTC, daylight saving included
#else
        localtime_r(&now, &local);
        now += local.tm_gmtoff;
#endif
    }
    g_time_base = u64(now - 946684800) * kTimerClock;

    // Low memory (OS globals), as the IPL and OSInit leave them.
    wr32(0x80000020, 0x0D15EA5E);
    wr32(0x80000024, 1);
    wr32(0x80000028, XD_MEM1_SIZE);
    wr32(0x8000002C, 0x00000003);
    wr32(0x800000CC, 0);            // NTSC
    wr32(0x800000D0, 0x01000000);   // ARAM size
    wr32(0x800000EC, 0x81800000);
    wr32(0x800000F0, XD_MEM1_SIZE); // simulated memory size
    wr32(0x800000F8, kBusClock);
    wr32(0x800000FC, kCoreClock);

    OsThread* main = new OsThread;
    main->guest = guest_alloc(0x318, 8);
    main->fiber = fiber_current();
    g_threads.push_back(main);
    g_current_thread = main;
    wr32(0x800000E4, main->guest);
}

// Switches to the next runnable OS thread; false when there is none.
static bool run_other_thread()
{
    if (g_threads.empty()) return false;
    size_t n = g_threads.size(), at = 0;
    for (size_t i = 0; i < n; i++)
        if (g_threads[i] == g_current_thread) at = i;
    for (size_t step = 1; step < n; step++) {
        OsThread* t = g_threads[(at + step) % n];
        if (!t->runnable()) continue;
        if (!t->fiber) t->fiber = fiber_create(thread_main, t, kHostStack);
        OsThread* self = g_current_thread;
        g_current_thread = t;
        wr32(0x800000E4, t->guest);
        fiber_switch(t->fiber);
        g_current_thread = self;
        wr32(0x800000E4, self->guest);
        return true;
    }
    return false;
}

void os_yield()
{
    pump();
    run_other_thread();
}

// ---- external interrupts ---------------------------------------------------------------

static u32 g_irq_handler[32] = {};
static u32 g_irq_context = 0;

void os_raise_interrupt(int irq)
{
    defer([irq] {
        u32 handler = g_irq_handler[irq];
        if (!handler) return;
        if (!g_irq_context) g_irq_context = guest_alloc(0x2C8, 8);
        bool saved = g_interrupts;
        g_interrupts = false;  // handlers run with external interrupts off
        call<void>(handler, s16(irq), g_irq_context);
        g_interrupts = saved;
    });
}

bool interrupts_enabled() { return g_interrupts; }

} // namespace xdh

namespace xdh {
void os_pump_alarms() { alarms_pump(); }
}

// ---- arena -------------------------------------------------------------------

XDG u32 xdg_OSGetArenaLo() { return g_arena_lo; }
XDG u32 xdg_OSGetArenaHi() { return g_arena_hi; }
XDG void xdg_OSSetArenaLo(u32 a)
{
    g_arena_lo = a;
    wr32(0x80000030, a);
}
XDG void xdg_OSSetArenaHi(u32 a)
{
    g_arena_hi = a;
    wr32(0x80000034, a);
}
XDG u32 xdg_OSGetConsoleSimulatedMemSize() { return XD_MEM1_SIZE; }
XDG u32 xdg_OSGetPhysicalMemSize() { return XD_MEM1_SIZE; }
XDG u32 xdg_OSGetConsoleType() { return 0x00000003; }

// ---- time --------------------------------------------------------------------

XDG s64 xdg_OSGetTime() { return s64(g_time_base + os_ticks()); }
XDG u32 xdg_OSGetTick() { return u32(g_time_base + os_ticks()); }

XDG void xdg_OSTicksToCalendarTime(s64 ticks, u32 td)
{
    static const int kDays[2][12] = {{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31},
                                     {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}};
    s64 per_sec = kTimerClock;
    s64 secs = ticks / per_sec, rem = ticks % per_sec;
    if (rem < 0) {
        rem += per_sec;
        secs--;
    }
    s64 usec_total = rem * 1000000 / per_sec;
    s64 days = secs / 86400, sod = secs % 86400;
    if (sod < 0) {
        sod += 86400;
        days--;
    }
    int wday = int((days + 6) % 7);  // 2000-01-01 was a Saturday
    if (wday < 0) wday += 7;
    int year = 2000;
    for (;;) {
        bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
        int len = leap ? 366 : 365;
        if (days < len) break;
        days -= len;
        year++;
    }
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    int yday = int(days), mon = 0;
    while (days >= kDays[leap][mon]) days -= kDays[leap][mon++];
    s32 fields[10] = {s32(sod % 60), s32(sod / 60 % 60), s32(sod / 3600), s32(days + 1), mon, year, wday, yday,
                      s32(usec_total / 1000), s32(usec_total % 1000)};
    for (int i = 0; i < 10; i++) wr32(td + 4 * i, u32(fields[i]));
}

// ---- reports and errors ------------------------------------------------------------

XDG void xdg_OSReport(u32 format, u32 area)
{
    std::string text = guest_format(format, area);
    std::fputs(text.c_str(), stdout);
    std::fflush(stdout);
}

XDG void xdg_OSSetErrorHandler(u32, u32) {}
XDG void xdg_OSSetIdleFunction(u32, u32, u32, u32) {}
XDG u32 xdg_OSGetResetCode() { return 0; }
XDG u32 xdg_OSGetResetButtonState() { return 0; }
XDG void xdg_OSResetSystem(u32 reset, u32 code, u32 force)
{
    // Holding B, X and START resets the game to its title, as on the console.
    const bool restart = !settings().deterministic;
    log("OSResetSystem(%u, 0x%x, %u): %s", reset, code, force, restart ? "restarting" : "exiting");
    render_shutdown();
    if (restart) restart_process();
    std::exit(0);
}
XDG u32 xdg_OSGetProgressiveMode() { return g_progressive; }
XDG void xdg_OSSetProgressiveMode(u32 mode) { g_progressive = mode; }
XDG u32 xdg_OSGetSoundMode() { return g_sound_mode; }
XDG void xdg_OSSetSoundMode(u32 mode) { g_sound_mode = mode; }

// OSLinkFixed and OSUnlink: rel.cpp.

// ---- interrupts ------------------------------------------------------------------

XDG u32 xdg_OSDisableInterrupts()
{
    u32 old = g_interrupts;
    g_interrupts = false;
    return old;
}
XDG u32 xdg_OSEnableInterrupts()
{
    u32 old = g_interrupts;
    g_interrupts = true;
    if (!old) pump();
    return old;
}
XDG u32 xdg_OSRestoreInterrupts(u32 level)
{
    u32 old = g_interrupts;
    g_interrupts = level != 0;
    if (!old && g_interrupts) pump();
    return old;
}

// ---- threads -------------------------------------------------------------------------

XDG void xdg_OSCreateThread(u32 thread, u32 func, u32 param, u32 stack, u32 stack_size, u32 prio, u16 attr)
{
    OsThread* t = find_thread(thread);
    if (!t) {
        t = new OsThread;
        g_threads.push_back(t);
    } else if (t->fiber && t->fiber != fiber_current()) {
        fiber_destroy(t->fiber);
    }
    t->guest = thread;
    t->fiber = nullptr;
    t->entry = func;
    t->param = param;
    t->stack_top = stack;
    t->suspend = 1;
    t->done = false;
    log("OSCreateThread 0x%08x entry 0x%08x stack 0x%08x/%u prio %u attr %u", thread, func, stack, stack_size, prio,
        attr);
}

XDG s32 xdg_OSResumeThread(u32 thread)
{
    OsThread* t = find_thread(thread);
    if (!t) fatal("OSResumeThread on unknown thread 0x%08x", thread);
    s32 old = t->suspend;
    if (t->suspend > 0) t->suspend--;
    return old;
}

XDG s32 xdg_OSSuspendThread(u32 thread)
{
    OsThread* t = find_thread(thread);
    if (!t) fatal("OSSuspendThread on unknown thread 0x%08x", thread);
    s32 old = t->suspend++;
    while (t == g_current_thread && t->suspend > 0) {
        vi_note_wait();
        pump();
        if (t->suspend <= 0) break;
        if (!run_other_thread()) vi_idle_wait();
    }
    return old;
}

// XD's render waits (GSgfxRenderWaitForDrawComplete, full layer FIFOs) spin on
// OSYieldThread until a retrace callback changes their state. When no other
// thread is ready and nothing was delivered, wait for the VI clock instead of
// spinning, so the host thread idles (and --unthrottled advances the clock).
XDG void xdg_OSYieldThread()
{
    const u64 events = pump_events();
    vi_note_wait();
    pump();
    if (run_other_thread()) return;
    if (!pumping() && pump_events() == events) vi_idle_wait();
}

XDG void xdg_OSInitThreadQueue(u32 queue)
{
    wr32(queue, 0);
    wr32(queue + 4, 0);
}

// Sleeps until OSWakeupThread(queue). Interrupts are delivered meanwhile,
// as they are while the real OS runs another thread or idles.
XDG void xdg_OSSleepThread(u32 queue)
{
    OsThread* self = g_current_thread;
    if (!self) fatal("OSSleepThread before os_init");
    self->sleep_queue = queue;
    bool saved = g_interrupts;
    g_interrupts = true;
    while (self->sleep_queue) {
        vi_note_wait();
        pump();
        if (!self->sleep_queue) break;
        if (!run_other_thread()) vi_idle_wait();
    }
    g_interrupts = saved;
}

XDG void xdg_OSWakeupThread(u32 queue)
{
    for (OsThread* t : g_threads)
        if (t->sleep_queue == queue) t->sleep_queue = 0;
}

XDG void xdg_OSClearContext(u32) {}
XDG void xdg_OSSetCurrentContext(u32) {}
XDG void xdg_OSRegisterResetFunction(u32) {}
XDG void xdg_OSRegisterVersion(u32 version) { log("%s", guest_string(version).c_str()); }

XDG u32 xdg___OSSetInterruptHandler(s16 irq, u32 handler)
{
    if (irq < 0 || irq >= 32) fatal("__OSSetInterruptHandler(%d)", irq);
    u32 old = g_irq_handler[irq];
    g_irq_handler[irq] = handler;
    return old;
}
XDG u32 xdg___OSGetInterruptHandler(s16 irq) { return irq >= 0 && irq < 32 ? g_irq_handler[irq] : 0; }

static u32 g_irq_mask = 0xFFFFFFFFu;
XDG u32 xdg___OSUnmaskInterrupts(u32 mask)
{
    u32 old = g_irq_mask;
    g_irq_mask &= ~mask;
    return old;
}
XDG u32 xdg___OSMaskInterrupts(u32 mask)
{
    u32 old = g_irq_mask;
    g_irq_mask |= mask;
    return old;
}
XDG u32 xdg_OSGetCurrentThread() { return g_current_thread ? g_current_thread->guest : 0; }

// ---- alarms ---------------------------------------------------------------------------

XDG void xdg_OSCreateAlarm(u32 alarm)
{
    std::memset(host(alarm), 0, 0x28);
}

XDG void xdg_OSSetAlarm(u32 alarm, s64 ticks, u32 handler)
{
    for (size_t i = 0; i < g_alarms.size(); i++)
        if (g_alarms[i].guest == alarm) g_alarms.erase(g_alarms.begin() + i--);
    g_alarms.push_back({alarm, g_time_base + os_ticks() + u64(ticks), handler});
}

// ---- GSthread (see the decomp's GSthread contract in docs/native-port.md) ---------------

XDG void xdg___xd_gsthread_run(u32 thread, u32 reg_state, u32 stack_adjust, u32 exit_func)
{
    GsThread*& g = g_gs[thread];
    if (!g) {
        g = new GsThread;
        g->thread = thread;
        g->reg_state = reg_state;
        g->stack_adjust = stack_adjust;
        g->exit_func = exit_func;
        g->fiber = fiber_create(gs_main, g, kHostStack);
    }
    if (g->done) return;
    GsThread* outer = g_gs_current;
    g->caller = fiber_current();
    g_gs_current = g;
    fiber_switch(g->fiber);
    g_gs_current = outer;
}

namespace xdh {
void debug_backtrace(const char* what);
}

XDG void xdg___xd_gsthread_yield()
{
    // XD_GS_BT=N[:SKIP][@RETRACE] prints N yield backtraces after skipping SKIP
    // yields, counting only from retrace RETRACE on.
    static int traced = 0, skipped = 0;
    static const char* const gs_bt = std::getenv("XD_GS_BT");
    if (const char* bt = gs_bt) {
        const char* colon = std::strchr(bt, ':');
        const char* at = std::strchr(bt, '@');
        if (at && vi_retrace_count() < u32(std::atoi(at + 1))) {
        } else if (colon && skipped < std::atoi(colon + 1)) {
            skipped++;
        } else if (traced < std::atoi(bt)) {
            traced++;
            debug_backtrace("GSthread yield");
        }
    }
    GsThread* g = g_gs_current;
    if (!g) fatal("GSthread yield outside a GSthread");
    fiber_switch(g->caller);
}

XDG void xdg___xd_gsthread_release(u32 thread)
{
    auto it = g_gs.find(thread);
    if (it == g_gs.end()) return;
    GsThread* g = it->second;
    if (g == g_gs_current) fatal("GSthread 0x%08x released while running", thread);
    fiber_destroy(g->fiber);
    delete g;
    g_gs.erase(it);
}

// ---- cache, locked cache and PPC ----------------------------------------------------------

XDG void xdg_DCFlushRange(u32, u32) {}
XDG void xdg_DCFlushRangeNoSync(u32, u32) {}
XDG void xdg_DCInvalidateRange(u32, u32) {}
XDG void xdg_DCStoreRange(u32, u32) {}
XDG void xdg_DCStoreRangeNoSync(u32, u32) {}
XDG void xdg_PPCSync() {}
XDG void xdg_LCEnable() {}
XDG u32 xdg_LCQueueLength() { return 0; }
XDG void xdg_LCQueueWait(u32) {}
XDG u32 xdg_LCStoreData(u32 dest, u32 src, u32 n)
{
    std::memmove(host(dest), host(src), n);
    return (n + 4095) / 4096;
}
XDG u32 xdg_DBIsDebuggerPresent() { return 0; }
