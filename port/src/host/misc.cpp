// ARAM, audio interface glue, GBA link, THP and PERF (memory cards are card.cpp).
#include "host.hpp"

#include <cstdio>
#include <vector>

using namespace xdh;

namespace {
std::vector<u8> g_aram;
u32 g_aram_chunk = 4096;
u32 g_ai_dest = 0;
} // namespace

// ---- ARAM ------------------------------------------------------------------------------

XDG void xdg_ARInit(u32, u32)
{
    g_aram.assign(0x1000000, 0);
    dsp_set_aram(&g_aram);
}
XDG u32 xdg_ARGetBaseAddress() { return 0x4000; }
XDG u32 xdg_ARGetSize() { return 0x1000000; }
XDG u32 xdg_ARGetDMAStatus() { return 0; }
XDG void xdg_ARQInit() {}
XDG void xdg_ARQSetChunkSize(u32 n) { g_aram_chunk = (n + 31) & ~31u; }
XDG u32 xdg_ARQGetChunkSize() { return g_aram_chunk; }

XDG void xdg_ARQPostRequest(u32 req, u32 owner, u32 type, u32 prio, u32 src, u32 dst, u32 length, u32 callback)
{
    if (g_aram.empty()) fatal("ARQPostRequest before ARInit");
    wr32(req + 0x00, 0);
    wr32(req + 0x04, owner);
    wr32(req + 0x08, type);
    wr32(req + 0x0c, prio);
    wr32(req + 0x10, src);
    wr32(req + 0x14, dst);
    wr32(req + 0x18, length);
    wr32(req + 0x1c, callback);
    if (type == 0) {  // main memory -> ARAM
        if (u64(dst) + length > g_aram.size()) fatal("ARAM write 0x%x+%u out of range", dst, length);
        std::memcpy(&g_aram[dst], host(src), length);
    } else {          // ARAM -> main memory
        if (u64(src) + length > g_aram.size()) fatal("ARAM read 0x%x+%u out of range", src, length);
        std::memcpy(host(dst), &g_aram[src], length);
    }
    if (callback) defer([callback, req] { call<void>(callback, req); });
}

// ---- AI / MusyX hardware glue (the DSP is audio.cpp) ------------------------------------------

XDG void xdg_AIInit(u32) {}
// MusyX's hw_dolphin.c is replaced, but its heap use is kept: retail
// salInitAi takes the four AI DMA buffers from salMallocPhysical, and the
// game's later allocations depend on that heap layout.
constexpr u32 kAiBufferLength = 0x280;
XDG u32 xdg_salMallocPhysical(u32 length);
XDG void xdg_salFree(u32 address);

// The AI DMA interrupt: retail MusyX runs its whole frame (sequencer, synth,
// DSP command list) from it, every 160 output frames at 32 kHz (200 Hz).
static u32 g_ai_callback = 0;
static u64 g_ai_phase = 0;
extern "C" u32 xdg_synthInfo;  // holder of MusyX's SynthInfo synthInfo

XDG u32 xdg_salInitAi(u32 callback, u32, u32 out_freq)
{
    g_ai_callback = callback;
    g_ai_dest = xdg_salMallocPhysical(kAiBufferLength * 4);
    if (!g_ai_dest) return 0;
    std::memset(host(g_ai_dest), 0, kAiBufferLength * 4);
    // Retail sets the synth's samples per 1 ms sub-frame here; synthHandle
    // (macros, voice handling, voice end) does nothing while it is zero.
    wr32(xdg_synthInfo + 4, 0x20);  // synthInfo.numSamples
    wr32(out_freq, 32000);
    return 1;
}
XDG u32 xdg_salInitDsp(u32) { return 1; }
XDG u32 xdg_salStartAi() { return 1; }
XDG u32 xdg_salExitAi()
{
    g_ai_callback = 0;
    xdg_salFree(g_ai_dest);
    g_ai_dest = 0;
    return 1;
}
XDG u32 xdg_salExitDsp() { return 1; }
XDG u32 xdg_salAiGetDest()
{
    // Retail: (salAIBufferIndex + 2) % 4 with the index starting at 1.
    return g_ai_dest + 3 * kAiBufferLength;
}
XDG void xdg_hwInitIrq() {}
XDG void xdg_hwExitIrq() {}
XDG void xdg_hwEnableIrq() {}
XDG void xdg_hwDisableIrq() {}
XDG void xdg_hwIRQEnterCritical() {}
XDG void xdg_hwIRQLeaveCritical() {}

// ---- GBA link: no Game Boy Advance attached ----------------------------------------------------

constexpr s32 kGbaNotReady = 1;
XDG s32 xdg_GBAInit() { return 0; }
XDG s32 xdg_GBAGetStatus(u32, u32) { return kGbaNotReady; }
XDG s32 xdg_GBAGetStatusAsync(u32, u32, u32) { return kGbaNotReady; }
XDG s32 xdg_GBAReset(u32, u32) { return kGbaNotReady; }
XDG s32 xdg_GBAResetAsync(u32, u32, u32) { return kGbaNotReady; }
XDG s32 xdg_GBARead(u32, u32, u32) { return kGbaNotReady; }
XDG s32 xdg_GBAReadAsync(u32, u32, u32, u32) { return kGbaNotReady; }
XDG s32 xdg_GBAWrite(u32, u32, u32) { return kGbaNotReady; }
XDG s32 xdg_GBAWriteAsync(u32, u32, u32, u32) { return kGbaNotReady; }

// ---- PERF (development performance bars) -----------------------------------------------------

XDG s32 xdg_PERFInit(u32, u32, u32, u32, u32, u32) { return 1; }
XDG void xdg_PERFStartFrame() {}
XDG void xdg_PERFEndFrame() {}
XDG void xdg_PERFPreDraw() {}
XDG void xdg_PERFPostDraw() {}
XDG void xdg_PERFDumpScreen() {}
XDG void xdg_PERFSetDrawBWBarKey(u32) {}
XDG void xdg_PERFSetDrawSyncCallback(u32) {}
XDG void xdg_PERFStartAutoSampling(float) {}
XDG void xdg_PERFStopAutoSampling() {}

namespace xdh {

// Called once per retrace (59.94 Hz): delivers the AI interrupts due by then,
// 200 per second of guest time.
void ai_retrace()
{
    if (!g_ai_callback) return;
    ProfileScope prof(kProfAi);
    g_ai_phase += 200ull * 1001;
    while (g_ai_phase >= 60000) {
        g_ai_phase -= 60000;
        call<void>(g_ai_callback);
    }
}

} // namespace xdh
