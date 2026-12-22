// Host platform layer shared declarations. Host replacements for guest
// functions are `extern "C" xdg_<symbol>` with guest addresses as uint32_t
// (see port/include/port/guest_runtime.h).
#pragma once

#include "port/guest_runtime.h"
#include "port/render.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

// Host definitions and declarations of guest functions (guest calling convention).
#define XDG extern "C" XD_GUEST_ABI

namespace xdh {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s8 = int8_t;
using s16 = int16_t;
using s32 = int32_t;
using s64 = int64_t;

inline u32 rd32(u32 a) { return xd_guest_read32(a); }
inline u16 rd16(u32 a) { return xd_guest_read16(a); }
inline u8 rd8(u32 a) { return xd_guest_read8(a); }
inline void wr32(u32 a, u32 v) { xd_guest_write32(a, v); }
inline void wr16(u32 a, u16 v) { xd_guest_write16(a, v); }
inline void wr8(u32 a, u8 v) { xd_guest_write8(a, v); }
inline u8* host(u32 a) { return xd_guest_host(a); }
inline float rdf32(u32 a)
{
    u32 v = rd32(a);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
inline void wrf32(u32 a, float f)
{
    u32 v;
    std::memcpy(&v, &f, 4);
    wr32(a, v);
}
inline u64 rd64(u32 a) { return (u64(rd32(a)) << 32) | rd32(a + 4); }
inline double rdf64(u32 a)
{
    u64 v = rd64(a);
    double d;
    std::memcpy(&d, &v, 8);
    return d;
}

std::string guest_string(u32 address, size_t limit = 4096);

// Calls a guest function value (a token from xd_fn_token).
template <class R = void, class... A>
R call(u32 token, A... args)
{
    return reinterpret_cast<R (XD_GUEST_ABI *)(A...)>(xd_fn_host(token))(args...);
}

// Logging: XD_LOG=quiet hides informational lines.
void log(const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
[[noreturn]] void fatal(const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// printf over a guest format string and an xdlower variadic overflow area.
std::string guest_format(u32 format, u32 area);

// Guest static allocation for host-owned guest objects (render modes, etc.).
// Before guest_pool_init it takes static space; afterwards a fixed pool.
u32 guest_alloc(u32 size, u32 align = 32);
void guest_pool_init(u32 base, u32 size);

// ---- time ------------------------------------------------------------------
constexpr u32 kBusClock = 162000000u;
constexpr u32 kCoreClock = 486000000u;
constexpr u32 kTimerClock = kBusClock / 4;  // OS ticks per second
u64 os_ticks();                              // since boot
u64 host_nanos();

// ---- cooperative scheduling ---------------------------------------------------
struct Fiber;
Fiber* fiber_current();
Fiber* fiber_create(void (*entry)(void*), void* arg, size_t host_stack);
void fiber_switch(Fiber* to);
void fiber_destroy(Fiber* fiber);
void fibers_init();

// Deferred "interrupts": run at safe points (waits, interrupt re-enable).
void defer(std::function<void()> work);
void pump();
// Count of retraces and deferred interrupts delivered so far, and whether a
// pump is running (interrupt context).
u64 pump_events();
bool pumping();
bool interrupts_enabled();

// The OS thread scheduler: runs other ready OS threads (cooperative).
void os_yield();
void os_init();
u32 os_main_thread();

void os_pump_alarms();

// Raises an OS (external) interrupt: the guest handler runs at the next safe point.
void os_raise_interrupt(int irq);

// Graphics hardware (gp.cpp).
struct GpStats {
    u64 bursts = 0, commands = 0, draws = 0, vertices = 0, display_lists = 0;
    u64 bp_writes = 0, xf_loads = 0, efb_copies = 0, xfb_copies = 0, unknown_opcodes = 0;
};
const GpStats& gp_stats();
void gx_init_host();

// Video timing.
void vi_pump();
void ai_retrace();
// The MusyX DSP (audio.cpp) reads samples from the host ARAM.
void dsp_set_aram(const std::vector<u8>* aram);
void vi_init_host();
void vi_idle_wait();  // waits a little for the next retrace (idle threads)
void vi_note_wait();  // a guest thread blocked: retraces due now are not frame work (vi.cpp)
u32 vi_retrace_count();
// With --virtual-clock: VI retraces x 1/59.94 s, plus host time within the
// current retrace capped below one retrace, so it stays monotonic.
u64 vi_virtual_nanos();

// Development stall watchdog (XD_WATCHDOG=<seconds>).
void watchdog_start();
void watchdog_progress();

// Boot settings.
struct Settings {
    std::string disc_root;  // directory containing files/ and sys/
    bool unthrottled = false;
    u64 max_frames = 0;     // 0: run forever
    // OSGetTime follows the VI retrace count, as a console's time follows its own
    // progress: a host stall then slows the game instead of making one long game
    // frame (XD steps movement and wall collision by frame length; 5+ vsync frames
    // can tunnel the player through the lab elevator door). --host-clock opts out.
    bool virtual_clock = true;
    bool deterministic = false;  // repeatable test runs: no host time reaches the guest

    // Play options (options.cpp): native.ini, then command-line flags.
    bool fps60 = false;          // XD's own 60 Hz presentation; VI and audio clocks unchanged
    bool widescreen = false;     // preview
    bool async_shaders = false;  // draw before pipelines compile (pop-in) instead of waiting
    bool fullscreen = false;
    u32 msaa = 1;                // 1, 2, 4 or 8
    u32 anisotropy = 16;         // 1-16
    u32 window_width = 0, window_height = 0;  // 0: renderer default; also the headless surface
    float internal_scale = 0;    // 0: window resolution; N: N x 640x480
    u32 volume = 100;            // speaker output, percent
    bool vsync = false;          // wait for the display when presenting; the VI clock paces frames either way
    int text_speed = 0;          // 0 normal, 1 fast (hooks.cpp)
    float battle_speed = 1;      // battle-flow waits divided by this (hooks.cpp)
    std::string user_dir;        // renderer configuration (controller profiles)
};
void options_parse(int argc, char** argv, std::string& card_a);
void options_log();
Settings& settings();

// Renderer bridge (render.cpp): forwards GP commands to port/render when loaded.
void render_init();
bool render_active();
void render_command(const u8* bytes, u32 size);
void render_retrace(u64 retrace);
void render_pad(XdrPad out[4]);
s32 render_thp_decode(u32 frame, u32 y, u32 u, u32 v);
void render_audio(const s16* lr, u32 frames);
void render_rumble(const u32 commands[4]);
float render_wide_scale();  // 1 unless widescreen widens the world projection
void render_report();

// XD_PROFILE=1: host time per subsystem, reported and reset every report window.
enum ProfileSlot { kProfGp, kProfRender, kProfPoll, kProfAudio, kProfDsp, kProfAi, kProfSlots };
extern bool g_profile;
void sampler_start();  // XD_SAMPLE=PATH (Windows), see sample.cpp
extern u64 g_profile_ns[kProfSlots];
struct ProfileScope {
    ProfileSlot slot;
    u64 start;
    explicit ProfileScope(ProfileSlot s) : slot(s), start(g_profile ? host_nanos() : 0) {}
    ~ProfileScope() { if (g_profile) g_profile_ns[slot] += host_nanos() - start; }
};
void render_shutdown();
void dvd_init_host();

// Memory card slot A (card.cpp): a raw card image; empty for no card.
void card_set_path(const std::string& path);
void card_unlock();  // lets another process use the card (before a restart)

// Starts the game again as a new process with the same arguments (boot.cpp).
[[noreturn]] void restart_process();

} // namespace xdh
