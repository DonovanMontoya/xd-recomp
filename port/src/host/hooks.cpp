// Host side of the guest hook manifest (port/hooks.txt). xd_hooks.h is generated
// from the manifest by scripts/port_guest.py; each XDH_<alias> names the host
// symbol a rule needs, and link() checks every definition here against the
// lowered guest signature. Options default off; an option that is off calls
// the original guest code with unchanged arguments and returns its result.
//
// Each hook counts its calls; the counts are logged per 300-retrace window in
// which a hook ran, and once at exit.
#include "host.hpp"
#include "hooks.hpp"
#include "xd_hooks.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

using namespace xdh;

// Each hook is defined when the manifest has its rule; link() fails by name for a
// rule whose hook the host does not define.
#if defined(XDH_battle_wait)
XDG void XDH_battle_wait_ORIG(u32 frames);
#endif
#if defined(XDH_battle_wait_message)
XDG void XDH_battle_wait_message_ORIG(u32 frames);
#endif
#if defined(XDH_battle_wait_effect)
XDG void XDH_battle_wait_effect_ORIG(u32 frames);
#endif
#if defined(XDH_text_frames)
XDG s32 xdg_timeGetLastFrameTime();
#endif

namespace {

int g_text_speed = 0;       // 0 normal, 1 fast
float g_battle_speed = 1;   // 1, 1.5 or 2

struct Counts {
    u64 text_calls = 0, text_scaled = 0;
    u64 wait_calls = 0, wait_frames_in = 0, wait_frames_out = 0;
    u64 message_waits = 0, effect_waits = 0;
    bool any() const { return text_calls || wait_calls || message_waits || effect_waits; }
};
Counts g_window, g_total;
u32 g_window_start = 0;  // first retrace of the current 300-retrace window

void report(const char* what, const Counts& c, u32 from, u32 to)
{
    log("hooks %s retraces %u-%u: text_frames %llu calls (%llu scaled x3), battle_wait %llu calls "
        "(%llu -> %llu frames), message waits %llu, effect waits %llu; text speed %d, battle speed %.1f",
        what, from, to, (unsigned long long)c.text_calls, (unsigned long long)c.text_scaled,
        (unsigned long long)c.wait_calls, (unsigned long long)c.wait_frames_in,
        (unsigned long long)c.wait_frames_out, (unsigned long long)c.message_waits,
        (unsigned long long)c.effect_waits, g_text_speed, double(g_battle_speed));
}

// Called on each hook entry: closes the window when a 300-retrace boundary passed.
Counts& counts()
{
    u32 now = vi_retrace_count();
    if (now / 300 != g_window_start / 300) {
        if (g_window.any()) report("in", g_window, g_window_start, (g_window_start / 300 + 1) * 300);
        g_window = Counts{};
        g_window_start = now / 300 * 300;
    }
    return g_window;
}

void add(u64 Counts::*field, u64 n = 1)
{
    counts().*field += n;
    g_total.*field += n;
}

void report_total()
{
    if (g_window.any()) report("in", g_window, g_window_start, vi_retrace_count());
    if (g_total.any()) report("total over", g_total, 0, vi_retrace_count());
}

// Startup settings from the environment, before options.cpp may set them.
struct FromEnvironment {
    FromEnvironment()
    {
        if (const char* v = std::getenv("XD_TEXT_SPEED")) {
            if (!std::strcmp(v, "fast") || !std::strcmp(v, "1")) g_text_speed = 1;
            else if (std::strcmp(v, "normal") && std::strcmp(v, "0"))
                std::fprintf(stderr, "[xd] XD_TEXT_SPEED=%s ignored (normal or fast)\n", v);
        }
        if (const char* v = std::getenv("XD_BATTLE_SPEED")) {
            float f = std::strtof(v, nullptr);
            if (f == 1.0f || f == 1.5f || f == 2.0f) g_battle_speed = f;
            else std::fprintf(stderr, "[xd] XD_BATTLE_SPEED=%s ignored (1, 1.5 or 2)\n", v);
        }
        std::atexit(report_total);
    }
} g_from_environment;

} // namespace

namespace xdh {

void hooks_set_text_speed(int speed) { g_text_speed = speed == 1 ? 1 : 0; }

void hooks_set_battle_speed(float factor)
{
    g_battle_speed = (factor == 1.5f || factor == 2.0f) ? factor : 1.0f;
}

} // namespace xdh

#if defined(XDH_text_frames)
// redirect _msgMainSub -> timeGetLastFrameTime: the frames of text to advance.
XDG s32 XDH_text_frames()
{
    s32 frames = xdg_timeGetLastFrameTime();
    add(&Counts::text_calls);
    if (g_text_speed == 1) {
        add(&Counts::text_scaled);
        frames *= 3;
    }
    return frames;
}
#endif

#if defined(XDH_battle_wait)
// wrap _fightMainWaitFrameSub__FUl: a battle-flow wait of `frames` render frames.
XDG void XDH_battle_wait(u32 frames)
{
    add(&Counts::wait_calls);
    add(&Counts::wait_frames_in, frames);
    if (g_battle_speed != 1.0f) frames = u32(std::ceil(float(frames) / g_battle_speed));
    add(&Counts::wait_frames_out, frames);
    XDH_battle_wait_ORIG(frames);
}
#endif

#if defined(XDH_battle_wait_message)
XDG void XDH_battle_wait_message(u32 frames)
{
    add(&Counts::message_waits);
    XDH_battle_wait_message_ORIG(frames);
}
#endif

#if defined(XDH_battle_wait_effect)
XDG void XDH_battle_wait_effect(u32 frames)
{
    add(&Counts::effect_waits);
    XDH_battle_wait_effect_ORIG(frames);
}
#endif
