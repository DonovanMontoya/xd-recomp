// Loads the renderer bridge (port/render, libxdrender) and feeds it the GP
// command stream. Without the bridge the port still runs, emulating the GP
// registers only (useful for headless boot measurements).
//
//   XD_RENDER=PATH     bridge library (default: next to the executable)
//   XD_RENDER=0        do not load a renderer
//   XD_HEADLESS=1      render offscreen
//   XD_CAPTURE=N:PATH  write the frame presented at retrace N to PATH (PAM)
//   XD_CAPTURE_EVERY=K:DIR  write every Kth retrace's frame to DIR/frameNNNNNN.pam
//   XD_INPUT=N:KEYS[*H],...  scripted controller 1 input: hold KEYS (A B X Y Z
//                      START L R UP DOWN LEFT RIGHT SU SD SL SR, joined by +) from
//                      retrace N for H retraces (default 6); merged with live input
#include "host.hpp"

#include "port/render.h"

#include <cstdio>
#include <filesystem>
#include <iterator>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

using namespace xdh;

namespace {

struct Renderer {
    XdrCommandFn command = nullptr;
    XdrPollFn poll = nullptr;
    XdrCaptureFn capture = nullptr;
    XdrStatsFn stats = nullptr;
    XdrShutdownFn shutdown = nullptr;
    XdrPadFn pad = nullptr;
    XdrThpDecodeFn thp_decode = nullptr;
    XdrAudioFn audio = nullptr;
    XdrRumbleFn rumble = nullptr;
    XdrInputTickFn input_tick = nullptr;
    XdrWideScaleFn wide_scale = nullptr;
} g_render;

bool g_headless = false;

struct ScriptedInput {
    u64 from, until;
    u16 buttons;
    s8 x, y;
};
std::vector<ScriptedInput> g_script;
u64 g_retrace = 0;

void parse_script(const char* text)
{
    static const struct { const char* name; u16 button; s8 x, y; } kKeys[] = {
        {"LEFT", 0x0001, 0, 0}, {"RIGHT", 0x0002, 0, 0}, {"DOWN", 0x0004, 0, 0}, {"UP", 0x0008, 0, 0},
        {"Z", 0x0010, 0, 0},    {"R", 0x0020, 0, 0},     {"L", 0x0040, 0, 0},    {"A", 0x0100, 0, 0},
        {"B", 0x0200, 0, 0},    {"X", 0x0400, 0, 0},     {"Y", 0x0800, 0, 0},    {"START", 0x1000, 0, 0},
        {"SU", 0, 0, 127},      {"SD", 0, 0, -127},      {"SL", 0, -127, 0},     {"SR", 0, 127, 0},
    };
    std::string all = text;
    size_t at = 0;
    while (at < all.size()) {
        size_t end = all.find(',', at);
        if (end == std::string::npos) end = all.size();
        std::string entry = all.substr(at, end - at);
        at = end + 1;
        size_t colon = entry.find(':');
        if (colon == std::string::npos) fatal("XD_INPUT: '%s' lacks RETRACE:KEYS", entry.c_str());
        ScriptedInput in{};
        in.from = std::strtoull(entry.c_str(), nullptr, 10);
        std::string keys = entry.substr(colon + 1);
        u64 hold = 6;
        size_t star = keys.find('*');
        if (star != std::string::npos) {
            hold = std::strtoull(keys.c_str() + star + 1, nullptr, 10);
            keys.resize(star);
        }
        in.until = in.from + hold;
        size_t k = 0;
        while (k <= keys.size()) {
            size_t plus = keys.find('+', k);
            if (plus == std::string::npos) plus = keys.size();
            std::string name = keys.substr(k, plus - k);
            k = plus + 1;
            bool found = false;
            for (const auto& key : kKeys)
                if (name == key.name) {
                    in.buttons |= key.button;
                    if (key.x) in.x = key.x;
                    if (key.y) in.y = key.y;
                    found = true;
                }
            if (!found) fatal("XD_INPUT: unknown key '%s'", name.c_str());
        }
        g_script.push_back(in);
    }
    log("input: %zu scripted entries", g_script.size());
}

u64 g_capture_at = 0, g_capture_every = 0;
std::string g_capture_path, g_capture_dir;

std::string executable_dir()
{
#ifdef _WIN32
    wchar_t path[4096];
    GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
    std::string s = std::filesystem::path(path).string();  // UTF-8, see main()
#elif defined(__APPLE__)
    char path[4096];
    uint32_t size = sizeof(path);
    std::string s = _NSGetExecutablePath(path, &size) == 0 ? std::string(path) : std::string();
#else
    char path[4096];
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    std::string s(path, n > 0 ? size_t(n) : 0);
#endif
    size_t slash = s.find_last_of("/\\");
    return slash == std::string::npos ? "." : s.substr(0, slash);
}

void* open_library(const std::string& path)
{
#ifdef _WIN32
    return LoadLibraryW(std::filesystem::path(path).c_str());
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void* symbol(void* lib, const char* name)
{
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

const char* library_error()
{
#ifdef _WIN32
    static char text[32];
    std::snprintf(text, sizeof(text), "error %lu", GetLastError());
    return text;
#else
    return dlerror();
#endif
}

} // namespace

namespace xdh {

void render_init()
{
    if (const char* script = std::getenv("XD_INPUT")) parse_script(script);
    const char* env = std::getenv("XD_RENDER");
    if (env && std::string(env) == "0") return;
#ifdef _WIN32
    const char* name = "xdrender.dll";
#elif defined(__APPLE__)
    const char* name = "libxdrender.dylib";
#else
    const char* name = "libxdrender.so";
#endif
    std::string path = env ? env : executable_dir() + "/" + name;
    void* lib = open_library(path);
    const char* headless = std::getenv("XD_HEADLESS");
    const bool offscreen = headless && *headless && std::string(headless) != "0";
    if (!lib) {
        // Without a window the game would run on unseen.
        if (!offscreen) fatal("renderer: %s not loaded (%s); XD_RENDER=0 runs without one", path.c_str(), library_error());
        log("renderer: %s not loaded (%s); GP emulation only", path.c_str(), library_error());
        return;
    }
    auto init = reinterpret_cast<XdrInitFn>(symbol(lib, "xdr_init"));
    g_render.command = reinterpret_cast<XdrCommandFn>(symbol(lib, "xdr_command"));
    g_render.poll = reinterpret_cast<XdrPollFn>(symbol(lib, "xdr_poll"));
    g_render.capture = reinterpret_cast<XdrCaptureFn>(symbol(lib, "xdr_capture"));
    g_render.stats = reinterpret_cast<XdrStatsFn>(symbol(lib, "xdr_stats"));
    g_render.shutdown = reinterpret_cast<XdrShutdownFn>(symbol(lib, "xdr_shutdown"));
    g_render.pad = reinterpret_cast<XdrPadFn>(symbol(lib, "xdr_pad"));
    g_render.thp_decode = reinterpret_cast<XdrThpDecodeFn>(symbol(lib, "xdr_thp_decode"));
    g_render.audio = reinterpret_cast<XdrAudioFn>(symbol(lib, "xdr_audio"));
    g_render.rumble = reinterpret_cast<XdrRumbleFn>(symbol(lib, "xdr_rumble"));
    g_render.input_tick = reinterpret_cast<XdrInputTickFn>(symbol(lib, "xdr_input_tick"));
    g_render.wide_scale = reinterpret_cast<XdrWideScaleFn>(symbol(lib, "xdr_wide_scale"));
    if (!init || !g_render.command || !g_render.poll) fatal("renderer: %s lacks the bridge API", path.c_str());

    XdrConfig config{};
    config.api_version = XDR_API_VERSION;
    config.memory = host(0x80000000u);
    config.memory_size = XD_MEM1_SIZE;
    config.headless = offscreen;
    g_headless = config.headless != 0;
    config.app_name = "Pokemon XD";
    const Settings& s = settings();
    config.window_width = s.window_width;
    config.window_height = s.window_height;
    config.fullscreen = s.fullscreen;
    config.msaa = s.msaa;
    config.anisotropy = s.anisotropy;
    config.internal_scale = s.internal_scale;
    config.widescreen = s.widescreen;
    config.async_shaders = s.async_shaders;
    config.vsync = s.vsync;  // off by default: the VI emulation paces frames
    config.volume = s.volume;
    static std::string user_path;
    user_path = s.user_dir;
    if (!user_path.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(user_path, ec);
    }
    config.user_path = user_path.empty() ? nullptr : user_path.c_str();
    if (init(&config) != 0) fatal("renderer: initialization failed");
    log("renderer: %s (%s)", path.c_str(), config.headless ? "headless" : "window");

    if (const char* every = std::getenv("XD_CAPTURE_EVERY")) {
        std::string c = every;
        size_t colon = c.find(':');
        if (colon != std::string::npos) {
            g_capture_every = std::strtoull(c.substr(0, colon).c_str(), nullptr, 10);
            g_capture_dir = c.substr(colon + 1);
        }
    }
    if (const char* capture = std::getenv("XD_CAPTURE")) {
        std::string c = capture;
        size_t colon = c.find(':');
        if (colon != std::string::npos) {
            g_capture_at = std::strtoull(c.substr(0, colon).c_str(), nullptr, 10);
            g_capture_path = c.substr(colon + 1);
        }
    }
}

bool render_active() { return g_render.command != nullptr; }

bool g_profile = std::getenv("XD_PROFILE") != nullptr;
u64 g_profile_ns[kProfSlots] = {};

void render_command(const u8* bytes, u32 size)
{
    ProfileScope prof(kProfRender);
    if (g_render.command) g_render.command(bytes, size);
}

// Once per retrace: window events, capture requests.
void render_retrace(u64 retrace)
{
    g_retrace = retrace;
    ProfileScope prof(kProfPoll);
    if (!g_render.poll) return;
    if (!g_render.poll()) {
        log("renderer: window closed");
        render_shutdown();
        std::exit(0);
    }
    if (g_render.input_tick && !g_headless) g_render.input_tick();
    if (g_capture_at && retrace == g_capture_at && g_render.capture) g_render.capture(g_capture_path.c_str());
    if (g_capture_every && retrace % g_capture_every == 0 && g_render.capture) {
        char name[64];
        std::snprintf(name, sizeof(name), "/frame%06llu.pam", (unsigned long long)retrace);
        g_render.capture((g_capture_dir + name).c_str());
    }
}

// Live keyboard/gamepad state from the bridge merged with scripted input.
// Without either, port 1 reports an idle controller and ports 2-4 none.
void render_pad(XdrPad out[4])
{
    for (int i = 0; i < 4; i++) out[i] = XdrPad{};
    for (int i = 1; i < 4; i++) out[i].err = -1;
    if (g_render.pad) g_render.pad(out);
    for (const ScriptedInput& in : g_script) {
        if (g_retrace < in.from || g_retrace >= in.until) continue;
        out[0].err = 0;
        out[0].button |= in.buttons;
        if (in.x) out[0].stick_x = in.x;
        if (in.y) out[0].stick_y = in.y;
    }
}

// THP video frames decode in the bridge (Aurora's decoder); without a renderer
// nothing would show them, so they are skipped.
s32 render_thp_decode(u32 frame, u32 y, u32 u, u32 v)
{
    if (!g_render.thp_decode) return 0;
    return g_render.thp_decode(host(frame), host(y), host(u), host(v));
}

// Mixed DSP output (32 kHz stereo) goes to the bridge's audio device.
void render_audio(const s16* lr, u32 frames)
{
    ProfileScope prof(kProfAudio);
    if (g_render.audio) g_render.audio(lr, frames);
}

void render_rumble(const u32 commands[4])
{
    if (g_render.rumble) g_render.rumble(commands);
}

float render_wide_scale() { return g_render.wide_scale ? g_render.wide_scale() : 1.0f; }

void render_report()
{
    if (!g_render.stats) return;
    XdrStats s{};
    g_render.stats(&s);
    log("renderer: %llu frames, %llu draws, %llu texture loads, %llu palette loads, %llu array loads, %llu EFB "
        "copies, %llu XFB copies",
        (unsigned long long)s.frames, (unsigned long long)s.draws, (unsigned long long)s.texture_loads,
        (unsigned long long)s.tlut_loads, (unsigned long long)s.array_loads, (unsigned long long)s.efb_copies,
        (unsigned long long)s.xfb_copies);
}

void render_shutdown()
{
    if (g_render.shutdown) g_render.shutdown();
    g_render = {};
}

} // namespace xdh
