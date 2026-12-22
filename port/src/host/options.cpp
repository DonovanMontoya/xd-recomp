// Play options. Values come from an INI-style file (key = value, '#' or ';'
// comments, [sections] ignored), by default native.ini in the user directory,
// and then from command-line flags, which override the file.
//
//   xd-native [--disc DIR] [--card-a FILE|none] [--user DIR] [--config FILE]
//             [--frames N] [--unthrottled] [--host-clock] [--deterministic]
//             [--fps60] [--widescreen] [--async-shaders] [--fullscreen] [--msaa N]
//             [--anisotropy N] [--window WxH] [--internal-scale N]
//             [--volume 0-100] [--vsync on|off]
//             [--text-speed normal|fast] [--battle-speed 1|1.5|2]
//             [--set KEY=VALUE]
//
// The user directory defaults to build/user/native under the working directory;
// it holds the memory card image, native.ini and the renderer's controller
// profiles.
#include "host.hpp"
#include "hooks.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace xdh {

namespace {

[[noreturn]] void usage(const char* why)
{
    if (why) std::fprintf(stderr, "xd-native: %s\n", why);
    std::fprintf(stderr,
                 "usage: xd-native [--disc DIR] [--card-a FILE|none] [--user DIR] [--config FILE]\n"
                 "                 [--frames N] [--unthrottled] [--host-clock] [--deterministic]\n"
                 "                 [--fps60] [--widescreen] [--async-shaders] [--fullscreen] [--msaa N] [--anisotropy N]\n"
                 "                 [--window WxH] [--internal-scale N] [--volume 0-100] [--vsync on|off]\n"
                 "                 [--text-speed normal|fast] [--battle-speed 1|1.5|2] [--set KEY=VALUE]\n");
    std::exit(2);
}

std::string trim(const std::string& s)
{
    size_t b = s.find_first_not_of(" \t\r\n"), e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}

bool parse_bool(const std::string& key, const std::string& v)
{
    if (v == "1" || v == "true" || v == "on" || v == "yes") return true;
    if (v == "0" || v == "false" || v == "off" || v == "no") return false;
    usage((key + ": expected on or off, got '" + v + "'").c_str());
}

u32 parse_u32(const std::string& key, const std::string& v, u32 lo, u32 hi)
{
    char* end;
    unsigned long n = std::strtoul(v.c_str(), &end, 10);
    if (v.empty() || *end || n < lo || n > hi)
        usage((key + ": expected a number from " + std::to_string(lo) + " to " + std::to_string(hi) + ", got '" + v +
               "'")
                  .c_str());
    return u32(n);
}

// Applies one option. Unknown keys are errors, so a typo never silently
// leaves an option at its default.
void apply(const std::string& key, const std::string& value, std::string& card_a)
{
    Settings& s = settings();
    if (key == "fps60") s.fps60 = parse_bool(key, value);
    else if (key == "widescreen") s.widescreen = parse_bool(key, value);
    else if (key == "async_shaders") s.async_shaders = parse_bool(key, value);
    else if (key == "fullscreen") s.fullscreen = parse_bool(key, value);
    else if (key == "msaa") {
        s.msaa = parse_u32(key, value, 1, 8);
        if (s.msaa & (s.msaa - 1)) usage("msaa: expected 1, 2, 4 or 8");
    } else if (key == "anisotropy") s.anisotropy = parse_u32(key, value, 1, 16);
    else if (key == "window") {
        size_t x = value.find('x');
        if (x == std::string::npos) usage("window: expected WIDTHxHEIGHT");
        s.window_width = parse_u32(key, value.substr(0, x), 320, 16384);
        s.window_height = parse_u32(key, value.substr(x + 1), 240, 16384);
    } else if (key == "internal_scale") s.internal_scale = float(parse_u32(key, value, 0, 8));
    else if (key == "volume") s.volume = parse_u32(key, value, 0, 100);
    else if (key == "vsync") s.vsync = parse_bool(key, value);
    else if (key == "text_speed") {
        if (value == "normal" || value == "0") hooks_set_text_speed(0);
        else if (value == "fast" || value == "1") hooks_set_text_speed(1);
        else usage("text_speed: expected normal or fast");
        s.text_speed = value == "fast" || value == "1" ? 1 : 0;
    } else if (key == "battle_speed") {
        if (value == "1" || value == "1.0") s.battle_speed = 1;
        else if (value == "1.5") s.battle_speed = 1.5f;
        else if (value == "2" || value == "2.0") s.battle_speed = 2;
        else usage("battle_speed: expected 1, 1.5 or 2");
        hooks_set_battle_speed(s.battle_speed);
    }
    else if (key == "disc") s.disc_root = value;
    else if (key == "card_a") card_a = value;
    else usage(("unknown option '" + key + "'").c_str());
}

void load_file(const std::string& path, bool required, std::string& card_a)
{
    std::ifstream in(path);
    if (!in) {
        if (required) usage(("cannot read " + path).c_str());
        return;
    }
    std::string line;
    for (int n = 1; std::getline(in, line); n++) {
        if (n == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);  // written by Windows editors
        std::string t = trim(line);
        if (t.empty() || t[0] == '#' || t[0] == ';' || t[0] == '[') continue;
        size_t eq = t.find('=');
        if (eq == std::string::npos) usage((path + ":" + std::to_string(n) + ": expected key = value").c_str());
        apply(trim(t.substr(0, eq)), trim(t.substr(eq + 1)), card_a);
    }
}

std::string g_config_path;
bool g_config_loaded = false;

} // namespace

void options_parse(int argc, char** argv, std::string& card_a)
{
    Settings& s = settings();
    s.disc_root = "extracted/GXXE01";
    s.user_dir = "build/user/native";

    // The user directory and config file are found first; the file's values
    // then apply, and the remaining flags override them in order.
    std::string config;
    bool explicit_config = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--user" && i + 1 < argc) s.user_dir = argv[++i];
        else if (a == "--config" && i + 1 < argc) {
            config = argv[++i];
            explicit_config = true;
        }
    }
    card_a = s.user_dir + "/MemoryCardA.USA.raw";
    if (!explicit_config) config = s.user_dir + "/native.ini";
    {
        std::ifstream probe(config);
        g_config_loaded = bool(probe);
    }
    g_config_path = config;
    load_file(config, explicit_config, card_a);

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) usage((a + " needs a value").c_str());
            return argv[++i];
        };
        if (a == "--user" || a == "--config") next();
        else if (a == "--disc") s.disc_root = next();
        else if (a == "--card-a") card_a = next();
        else if (a == "--frames") s.max_frames = std::strtoull(next().c_str(), nullptr, 10);
        // The VI then runs as fast as the host allows; OSGetTime must follow it, or
        // game waits measured in OS time never end at the scripted retraces.
        else if (a == "--unthrottled") s.unthrottled = s.virtual_clock = true;
        else if (a == "--virtual-clock") s.virtual_clock = true;  // the default; kept for old scripts
        // OS time from the host clock instead of retraces: host stalls then become
        // long game frames, which XD's movement and collision step through.
        else if (a == "--host-clock") s.virtual_clock = false;
        // Repeatable runs for tests and bug reproduction: unthrottled, retraces only
        // when the game waits for one, and OS time derived from guest progress alone.
        else if (a == "--deterministic") s.unthrottled = s.virtual_clock = s.deterministic = true;
        else if (a == "--fps60") s.fps60 = true;
        else if (a == "--widescreen") s.widescreen = true;
        else if (a == "--async-shaders") s.async_shaders = true;
        else if (a == "--fullscreen") s.fullscreen = true;
        else if (a == "--msaa") apply("msaa", next(), card_a);
        else if (a == "--anisotropy") apply("anisotropy", next(), card_a);
        else if (a == "--window") apply("window", next(), card_a);
        else if (a == "--internal-scale") apply("internal_scale", next(), card_a);
        else if (a == "--volume") apply("volume", next(), card_a);
        else if (a == "--vsync") apply("vsync", next(), card_a);
        else if (a == "--text-speed") apply("text_speed", next(), card_a);
        else if (a == "--battle-speed") apply("battle_speed", next(), card_a);
        else if (a == "--set") {
            std::string kv = next();
            size_t eq = kv.find('=');
            if (eq == std::string::npos) usage("--set expects KEY=VALUE");
            apply(trim(kv.substr(0, eq)), trim(kv.substr(eq + 1)), card_a);
        } else if (a == "--help" || a == "-h") usage(nullptr);
        else usage(("unknown argument '" + a + "'").c_str());
    }
}

void options_log()
{
    const Settings& s = settings();
    log("options: config %s (%s); user %s; disc %s", g_config_path.c_str(), g_config_loaded ? "loaded" : "absent",
        s.user_dir.c_str(), s.disc_root.c_str());
    log("options: fps60=%d widescreen=%d async_shaders=%d fullscreen=%d msaa=%u anisotropy=%u window=%ux%u internal_scale=%g "
        "volume=%u vsync=%d text_speed=%s battle_speed=%g unthrottled=%d virtual_clock=%d deterministic=%d frames=%llu",
        int(s.fps60), int(s.widescreen), int(s.async_shaders), int(s.fullscreen), s.msaa, s.anisotropy, s.window_width, s.window_height,
        double(s.internal_scale), s.volume, int(s.vsync), s.text_speed ? "fast" : "normal", double(s.battle_speed), int(s.unthrottled), int(s.virtual_clock), int(s.deterministic), (unsigned long long)s.max_frames);
}

} // namespace xdh
