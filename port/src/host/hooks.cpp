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
#if defined(XDH_view_corners)
XDG s32 xdg_GSgfxProjectFastList(u32 points, u32 screen, u32 count);
#endif
#if defined(XDH_panel_sprite) && defined(XDH_panel_projection)
XDG void XDH_panel_sprite_ORIG(u32 window, u32 sprite);
XDG void XDH_panel_projection_ORIG(s32 layer);
XDG u32 xdg_GSgfxLayerFindByID(s32 id);
XDG s32 xdg_winSpriteGetLayerID(u32 window, u32 sprite);
#endif
#if defined(XDH_fade_daemon) && defined(XDH_screen_projection)
XDG void XDH_fade_daemon_ORIG();
XDG void XDH_screen_projection_ORIG(u32 m, float t, float b, float l, float r, float n, float f);
#endif
#if defined(XDH_frame_lock) && defined(XDH_fade_work)
extern "C" u32 XDH_fade_work;
XDG u8 xdg_GSgfxVideoGetVsyncRate();
XDG void XDH_frame_lock_ORIG(s32 rate);
#endif
#if defined(XDH_script_move)
XDG s32 XDH_script_move_ORIG(s32 id, float x, float y, float z);
#endif
#if defined(XDH_script_place)
XDG void xdg_peopleSetPosXYZ(u32 group, u32 resource, float x, float y, float z);
#endif
#if defined(XDH_ledge_frames) && !defined(XDH_text_frames)
XDG s32 xdg_timeGetLastFrameTime();
#endif
#if defined(XDH_flare_projection) || defined(XDH_movie_projection)
XDG void xdg_GSmtx44Ortho(u32 m, float t, float b, float l, float r, float n, float f);
#endif
#if defined(XDH_distortion_projection) || defined(XDH_screen_texture_projection)
XDG void xdg_C_MTXLightPerspective(u32 m, float fov, float aspect, float scale_s, float scale_t, float trans_s,
                                   float trans_t);
#endif

namespace {

int g_text_speed = 0;       // 0 normal, 1 fast
float g_battle_speed = 1;   // 1, 1.5 or 2

struct Counts {
    u64 text_calls = 0, text_scaled = 0;
    u64 wait_calls = 0, wait_frames_in = 0, wait_frames_out = 0;
    u64 message_waits = 0, effect_waits = 0;
    u64 views = 0, views_widened = 0;  // widescreen view tests, and boxes only the wide view shows
    u64 distortions = 0, screen_textures = 0;
    u64 panels = 0;  // battle display sprites moved to the screen edge
    bool any() const { return text_calls || wait_calls || message_waits || effect_waits || views || distortions || screen_textures || panels; }
};
Counts g_window, g_total;
u32 g_window_start = 0;  // first retrace of the current 300-retrace window

void report(const char* what, const Counts& c, u32 from, u32 to)
{
    log("hooks %s retraces %u-%u: text_frames %llu calls (%llu scaled x3), battle_wait %llu calls "
        "(%llu -> %llu frames), message waits %llu, effect waits %llu, wide view tests %llu (%llu shown only in the wide view), distortions %llu, screen textures %llu, edge panels %llu; text speed %d, battle speed %.1f",
        what, from, to, (unsigned long long)c.text_calls, (unsigned long long)c.text_scaled,
        (unsigned long long)c.wait_calls, (unsigned long long)c.wait_frames_in,
        (unsigned long long)c.wait_frames_out, (unsigned long long)c.message_waits,
        (unsigned long long)c.effect_waits, (unsigned long long)c.views,
        (unsigned long long)c.views_widened, (unsigned long long)c.distortions,
        (unsigned long long)c.screen_textures, (unsigned long long)c.panels, g_text_speed, double(g_battle_speed));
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

#if defined(XDH_view_corners)
// redirect GSboundIsInViewFast -> GSgfxProjectFastList: the test compares the corners
// with the 640-wide 4:3 screen, so move them to where the widened projection draws them.
XDG s32 XDH_view_corners(u32 points, u32 screen, u32 count)
{
    s32 result = xdg_GSgfxProjectFastList(points, screen, count);
    const float scale = render_wide_scale();
    if (result != 2 || scale >= 1.0f) return result;
    // Outside the 4:3 screen on one side (GSbound.cpp's x test), before and after.
    const auto outside = [&] {
        bool left = true, right = true;
        for (u32 i = 0; i < count; i++) {
            const float x = rdf32(screen + i * 12);
            left = left && x < 0.0f;
            right = right && x > 640.0f;
        }
        return left || right;
    };
    const bool hidden = outside();
    for (u32 i = 0; i < count; i++) {
        const u32 corner = screen + i * 12;
        const float x = rdf32(corner);
        // Corners behind the camera are stored negated, with z = -1.
        const float centre = rdf32(corner + 8) == -1.0f ? -320.0f : 320.0f;
        wrf32(corner, centre + (x - centre) * scale);
    }
    add(&Counts::views);
    if (hidden && !outside()) add(&Counts::views_widened);
    return result;
}
#endif

#if defined(XDH_panel_sprite) && defined(XDH_panel_projection)
namespace {

int g_panel_side = 0;  // side of the battle window being drawn: -1 left, 1 right, 0 none

// Menu IDs from _menu_data. 0x69 and 0x6A are the health windows with the sides swapped.
int panel_side(s32 menu)
{
    switch (menu) {
    case 0x37: case 0x40: case 0x42: case 0x43: case 0x6A: return -1;
    case 0x38: case 0x41: case 0x44: case 0x45: case 0x69: return 1;
    default: return 0;
    }
}

} // namespace

// wrap winSpriteDraw: callbacks draw more sprites and text from inside the call, so the
// side stays set until the outermost call returns.
XDG void XDH_panel_sprite(u32 window, u32 sprite)
{
    const int side = g_panel_side || render_wide_scale() >= 1.0f ? 0 : panel_side(s32(rd32(window + 4)));
    if (!side) return XDH_panel_sprite_ORIG(window, sprite);
    add(&Counts::panels);
    g_panel_side = side;
    XDH_panel_sprite_ORIG(window, sprite);
    g_panel_side = 0;
    XDH_panel_projection_ORIG(xdg_winSpriteGetLayerID(window, sprite));  // the next window's sprites stay put
}

// wrap spriteSetEnv: the layer's projection[0][2] shifts everything drawn with it. The
// bridge recognizes the shifted sprite projection and scales it with the rest, which
// leaves a panel as far from the screen edge as it was from the 4:3 edge.
XDG void XDH_panel_projection(s32 id)
{
    XDH_panel_projection_ORIG(id);
    const float scale = render_wide_scale();
    if (!g_panel_side || scale >= 1.0f) return;
    if (const u32 layer = xdg_GSgfxLayerFindByID(id)) wrf32(layer + 0xD5C, float(-g_panel_side) * (1.0f / scale - 1.0f));
}
#endif

#if defined(XDH_flare_projection)
XDG void XDH_flare_projection(u32 m, float t, float b, float l, float r, float n, float f)
{
    xdg_GSmtx44Ortho(m, t, b, l, r, n, f);
    if (render_wide_scale() < 1.0f) wrf32(m + 0x28, XDR_FLARE_DEPTH_SCALE);  // [2][2]
}
#endif

#if defined(XDH_movie_projection)
XDG void XDH_movie_projection(u32 m, float t, float b, float l, float r, float n, float f)
{
    xdg_GSmtx44Ortho(m, t, b, l, r, n, f);
    if (render_wide_scale() < 1.0f) wrf32(m + 0x28, XDR_MOVIE_DEPTH_SCALE);  // [2][2]; the picture is at depth 0
}
#endif

#if defined(XDH_fade_daemon) && defined(XDH_screen_projection)
namespace {
bool g_in_fade = false;
}

// wrap fadeDaemon: draws the running fade or battle-start effect; it never switches threads.
XDG void XDH_fade_daemon()
{
    g_in_fade = true;
    XDH_fade_daemon_ORIG();
    g_in_fade = false;
}

// wrap GSmtx44Ortho: marks the effects' projection, so the bridge stretches them over the
// wide screen instead of keeping them in the 4:3 centre like menus.
XDG void XDH_screen_projection(u32 m, float t, float b, float l, float r, float n, float f)
{
    XDH_screen_projection_ORIG(m, t, b, l, r, n, f);
    if (g_in_fade && render_wide_scale() < 1.0f) wrf32(m + 0x28, XDR_EFFECT_DEPTH_SCALE);  // [2][2]
}
#endif

#if defined(XDH_frame_lock) && defined(XDH_fade_work)
namespace {
s32 g_game_lock = 0;  // the lock rate the game last asked for
u32 g_script_move = 0;       // the retrace in which a script last set a position
u32 g_script_moving = 0;     // until this retrace, scripts count as moving something

// A script that sets positions in one frame after another is moving something; a single
// call only places it.
void script_set_position()
{
    const u32 now = vi_retrace_count(), since = now - g_script_move;
    if (since >= 1 && since <= 4) g_script_moving = now + 6;
    g_script_move = now;
}
}

namespace xdh {

// Battle-start effects and the scripts of moving lifts advance one step per frame, so while
// one runs --fps60 keeps the game's own rate.
s32 fps60_lock_rate()
{
    return vi_retrace_count() < g_script_moving || rd32(XDH_fade_work + 0xC) ? g_game_lock : 0;
}

void fps60_set_lock(s32 rate) { XDH_frame_lock_ORIG(rate); }

} // namespace xdh

XDG void XDH_frame_lock(s32 rate)
{
    g_game_lock = rate;
    XDH_frame_lock_ORIG(rate);
}

#if defined(XDH_script_move)
// wrap scriptFloorCharSetPos: a script sets the position of a part of the room.
XDG s32 XDH_script_move(s32 id, float x, float y, float z)
{
    script_set_position();
    return XDH_script_move_ORIG(id, x, y, z);
}
#endif

#if defined(XDH_script_place)
// redirect AppScript::cmpPeople -> peopleSetPosXYZ: the same for a character or object.
XDG void XDH_script_place(u32 group, u32 resource, float x, float y, float z)
{
    script_set_position();
    xdg_peopleSetPosXYZ(group, resource, x, y, z);
}
#endif
#endif

#if defined(XDH_ledge_frames)
// redirect _gimmickBoxCanJump -> timeGetLastFrameTime: the look-ahead is a distance per
// frame. At one retrace per frame it ends short of the landing spot, and no ledge can be
// jumped.
XDG s32 XDH_ledge_frames()
{
    const s32 frames = xdg_timeGetLastFrameTime();
    return settings().fps60 && frames == 1 ? 2 : frames;
}
#endif

#if defined(XDH_distortion_projection)
// The copied frame spans the wide view, so eye space maps to it with the widened scale.
XDG void XDH_distortion_projection(u32 m, float fov, float aspect, float scale_s, float scale_t, float trans_s,
                                   float trans_t)
{
    add(&Counts::distortions);
    xdg_C_MTXLightPerspective(m, fov, aspect, scale_s * render_wide_scale(), scale_t, trans_s, trans_t);
}
#endif

#if defined(XDH_screen_texture_projection)
XDG void XDH_screen_texture_projection(u32 m, float fov, float aspect, float scale_s, float scale_t, float trans_s,
                                       float trans_t)
{
    add(&Counts::screen_textures);
    xdg_C_MTXLightPerspective(m, fov, aspect, scale_s * render_wide_scale(), scale_t, trans_s, trans_t);
}
#endif
