// Bridge extras that sit beside the GX path: controller rumble and window
// hotkeys. Exported through the C API in port/include/port/render.h.
#include "port/render.h"

#include <dolphin/pad.h>
#include <dolphin/vi.h>
#include <SDL3/SDL.h>

#ifdef _WIN32
#define XDR_EXPORT extern "C" __declspec(dllexport)
#else
#define XDR_EXPORT extern "C" __attribute__((visibility("default")))
#endif

// PADControlAllMotors: one PAD_MOTOR_* command per port. Aurora routes rumble to
// the SDL gamepad mapped to that port.
XDR_EXPORT void xdr_rumble(const uint32_t commands[4])
{
    u32 cmd[4] = {commands[0], commands[1], commands[2], commands[3]};
    PADControlAllMotors(cmd);
}

// Called once per retrace after xdr_poll. Alt+Enter (or F11) toggles fullscreen.
XDR_EXPORT void xdr_input_tick(void)
{
    static bool was_down = false;
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    if (!keys || count <= SDL_SCANCODE_F11) return;
    const bool alt = keys[SDL_SCANCODE_LALT] || keys[SDL_SCANCODE_RALT];
    const bool enter = keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER];
    const bool down = (alt && enter) || keys[SDL_SCANCODE_F11];
    if (down && !was_down) VISetWindowFullscreen(!VIGetWindowFullscreen());
    was_down = down;
    // Return is START too: keep Alt+Enter from the game until Return is released.
    static bool blocked = false;
    const bool block = enter && (alt || blocked);
    if (block != blocked) PADBlockInput(block);
    blocked = block;
}
