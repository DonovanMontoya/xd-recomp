// Native port entry point: lays out guest memory, initializes the platform
// layer and runs the decomp's main(). Options are described in options.cpp.
//
// The disc is an extracted retail GXXE01 disc (files/ and sys/), by default
// extracted/GXXE01 under the working directory. The memory card is a raw
// 251-block image, by default MemoryCardA.USA.raw in the user directory; it is
// formatted when it does not exist yet.
#include "host.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

using namespace xdh;

XDG void xdg_main(u32 argc, u32 argv);
XDG void xdg_OSSetArenaLo(u32);
XDG void xdg_OSSetArenaHi(u32);

namespace {
// The retail memory map. The DOL occupies 0x80003100-0x804EFD84 with the main
// stack (64 KiB) above it and the debugger stack after that; OSInit starts the
// arena at __ArenaLo, and the apploader ends it at the FST it copies to the
// top of MEM1. The port's static data is smaller than retail's code and data,
// so it and the host pool fit below the retail stack, and the arena keeps the
// retail bounds: the game's heaps then have the retail sizes and allocation
// layout, which XD depends on (layer configs reuse freed layer memory).
constexpr u32 kStaticBase = 0x80003100;
constexpr u32 kStackTop = 0x804FFD80;    // _stack_addr 0x804FFD88, 16-byte aligned
constexpr u32 kStackSize = 0x10000;
constexpr u32 kStaticLimit = 0x804EFD88; // _stack_end
constexpr u32 kArenaLo = 0x80507DA0;     // __ArenaLo
constexpr u32 kFstMaxSize = 0x15958;     // boot.bin; the apploader puts the FST at the top of MEM1
constexpr u32 kArenaHi = (0x81800000u - kFstMaxSize) & ~31u;
constexpr u32 kHostPool = 0x40000;

} // namespace

int main(int argc, char** argv)
{
    std::string card_a;
    options_parse(argc, argv, card_a);
    options_log();
#ifdef _WIN32
    // Every orderly exit shuts the renderer down first. Unloading its DLLs afterwards runs
    // their destructors in an order the shader compiler does not survive on real GPUs
    // (0x80000003 in dxcompiler.dll), so end the process here instead. Registered first,
    // this runs after the other exit handlers.
    std::atexit([] {
        std::fflush(nullptr);
        TerminateProcess(GetCurrentProcess(), 0);
    });
#endif
    sampler_start();

    if (int rc = xd_guest_start(XD_MEM1_SIZE, kStaticBase, kStaticLimit - kStaticBase, kStackTop)) {
        std::fprintf(stderr, "guest memory setup failed (%d)\n", rc);
        return 1;
    }
    u32 static_end = xd_guest_static_end();
    log("guest static data 0x%08x-0x%08x (%u KiB)", kStaticBase, static_end, (static_end - kStaticBase) >> 10);

    card_set_path(card_a == "none" ? std::string() : card_a);
    gx_init_host();
    render_init();
    os_init();
    dvd_init_host();
    vi_init_host();
    watchdog_start();

    // A pool for host-owned guest objects follows the static data.
    guest_pool_init(xd_guest_static_alloc(kHostPool, 32), kHostPool);
    if (xd_guest_static_end() > kStackTop - kStackSize) fatal("static data overlaps the retail main stack");
    u32 lo = kArenaLo, hi = kArenaHi;
    xdg_OSSetArenaLo(lo);
    xdg_OSSetArenaHi(hi);
    log("arena 0x%08x-0x%08x (%u KiB)", lo, hi, (hi - lo) >> 10);

    xd_guest_run_ctors();
    log("static constructors done; entering main");

    u32 argv_guest = guest_alloc(8, 8);
    xdg_main(0, argv_guest);
    log("main returned");
    return 0;
}
