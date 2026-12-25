/* Renderer bridge between the port's GP emulation and a GX backend.
 *
 * The port emulates the GameCube's PI/CP/PE hardware and decodes the command
 * stream the guest GX library writes. It hands every complete command to the
 * bridge, which resolves physical addresses against guest memory and forwards
 * the stream to Aurora's GX command processor (WebGPU: D3D12, Vulkan, Metal).
 *
 * The bridge is a separate shared library (port/render) so that the port binary
 * runs without a GPU stack; the host loads it at startup when it is available.
 */
#ifndef XD_PORT_RENDER_H
#define XD_PORT_RENDER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XDR_API_VERSION 7

/* Lens flares use the 2D screen's orthographic projection but belong to the wide scene.
   The host marks them with this depth scale ([2][2]); they are flat at depth 0, so it
   changes nothing they draw. XD's own 2D uses 1/30000. */
#define XDR_FLARE_DEPTH_SCALE (1.0f / 40000.0f)
/* Marks fades and battle-start effects in the same way: they cover the whole wide screen. */
#define XDR_EFFECT_DEPTH_SCALE (1.0f / 50000.0f)
// The same for movies: 4:3 pictures that must not be stretched over the wide screen.
#define XDR_MOVIE_DEPTH_SCALE (1.0f / 60000.0f)

typedef struct {
    uint32_t api_version;   /* XDR_API_VERSION */
    uint8_t* memory;        /* host address of guest physical address 0 */
    uint32_t memory_size;   /* bytes of guest physical memory */
    int headless;           /* no window; render offscreen */
    uint32_t window_width;  /* 0: default */
    uint32_t window_height; /* 0: default */
    int fullscreen;
    int vsync;
    const char* user_path;  /* configuration and cache directory, or NULL */
    const char* app_name;
    uint32_t msaa;          /* samples: 1, 2, 4 or 8; 0: default */
    uint32_t anisotropy;    /* maximum texture anisotropy 1-16; 0: default */
    float internal_scale;   /* 0: window resolution; N: N x the 640x480 EFB */
    int widescreen;         /* stretch the content framebuffer to the window aspect (preview) */
    int async_shaders;      /* skip draws whose pipeline is still compiling (pop-in) instead of waiting */
    uint32_t volume;        /* gain of the audio output, percent (0-100) */
} XdrConfig;

typedef struct {
    uint64_t commands, draws, texture_loads, tlut_loads, array_loads, efb_copies, xfb_copies, frames;
} XdrStats;

/* Returns 0 on success. */
typedef int (*XdrInitFn)(const XdrConfig* config);
/* One complete GP command: opcode and payload, big-endian as in the FIFO. */
typedef void (*XdrCommandFn)(const uint8_t* bytes, uint32_t size);
/* Processes window events; returns 0 when the user asked to quit. */
typedef int (*XdrPollFn)(void);
/* Writes the next completed frame to an RGBA PPM file (P7 PAM). */
typedef void (*XdrCaptureFn)(const char* path);
typedef void (*XdrStatsFn)(XdrStats* out);

/* One GameCube controller sample, in PADStatus field order (host endianness). */
typedef struct {
    uint16_t button;
    int8_t stick_x, stick_y, substick_x, substick_y;
    uint8_t trigger_left, trigger_right, analog_a, analog_b;
    int8_t err; /* 0: connected, -1: no controller */
} XdrPad;
/* Samples keyboard and gamepads for the four ports. */
typedef void (*XdrPadFn)(XdrPad out[4]);
/* THPVideoDecode: decodes one THP video frame into GX I8-tiled Y, U and V planes.
   Returns 0 on success or the SDK's error code. */
typedef int32_t (*XdrThpDecodeFn)(const uint8_t* frame, uint8_t* y, uint8_t* u, uint8_t* v);
/* Queues interleaved left/right 16-bit samples at 32 kHz for playback. */
typedef void (*XdrAudioFn)(const int16_t* lr, uint32_t frames);
typedef void (*XdrShutdownFn)(void);
/* Optional (absent in older bridges). PADControlAllMotors: PAD_MOTOR_* per port. */
typedef void (*XdrRumbleFn)(const uint32_t commands[4]);
/* Optional. Once per retrace after XdrPollFn: window hotkeys (Alt+Enter, F11). */
typedef void (*XdrInputTickFn)(void);
/* Optional. Horizontal scale the bridge applies to world projections: 4:3 over the
   content aspect with widescreen on, 1 otherwise. Follows window resizes. */
typedef float (*XdrWideScaleFn)(void);

#ifdef __cplusplus
}
#endif

#endif
