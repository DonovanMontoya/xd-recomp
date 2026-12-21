// MusyX DSP: runs the command list salBuildCommandList writes for the DSP.
//
// XD's MusyX 2.0.3 drives an AX-family DSP microcode. Retail salCtrlDsp
// builds a command list (guest code, hw_dspctrl.c) and mails it to the DSP,
// which mixes every voice parameter block (PB) into 5 ms of 32 kHz output and
// writes the PBs back. MusyX then reads each PB's current address to follow
// playback: streamed audio (THP movie sound, music streams) only advances when
// the DSP does. This file executes that command list synchronously on the host.
//
// Command semantics follow the AX microcode family (command numbers, buffer
// layouts and PB field use match the layouts hw_dspctrl.c writes). Two parts
// are approximations and are named here:
//  - polyphase sample-rate conversion uses a 4-tap Catmull-Rom interpolator
//    instead of the DSP ROM coefficient tables, which are not available;
//  - initial time delay (ITD, 3D phase shift) is not applied.
#include "host.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace xdh;

XDG void xdg_salBuildCommandList(u32 dest, u32 ns_delay);
extern "C" u32 xdg_dspCmdList;  // holder of MusyX's u16* dspCmdList

namespace {

constexpr int kFrame = 160;  // 5 ms at 32 kHz
constexpr int kMs = 32;      // samples per 1 ms sub-frame

// The DSP's internal mix buffers.
s32 g_main[3][kFrame];  // L, R, S
s32 g_auxa[3][kFrame];
s32 g_auxb[3][kFrame];

u32 g_pb_list = 0;

u32 addr(u16 hi, u16 lo) { return 0x80000000u | (((u32(hi) << 16) | lo) & 0x01FFFFFFu); }

s32 rds32(const u8* p) { return s32((u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3]); }
void wrs32(u8* p, s32 v)
{
    p[0] = u8(u32(v) >> 24);
    p[1] = u8(u32(v) >> 16);
    p[2] = u8(u32(v) >> 8);
    p[3] = u8(v);
}

void read_buffers(u32 a, s32 (*bufs)[kFrame], int count)
{
    const u8* p = host(a);
    for (int b = 0; b < count; ++b)
        for (int i = 0; i < kFrame; ++i, p += 4) bufs[b][i] = rds32(p);
}

void write_buffers(u32 a, s32 (*bufs)[kFrame], int count)
{
    u8* p = host(a);
    for (int b = 0; b < count; ++b)
        for (int i = 0; i < kFrame; ++i, p += 4) wrs32(p, bufs[b][i]);
}

s16 clamp16(s32 v) { return s16(std::clamp(v, -32767, 32767)); }

// ---- parameter blocks ---------------------------------------------------------------------------
// Word indices into MusyX's _PB (dspvoice.h, MusyX 2.0.3 layout, 0xC4 bytes).
enum Pb : int {
    kNextHi = 0, kNextLo = 1, kSrcSelect = 4, kCoefSelect = 5, kMixerCtrl = 6, kState = 7,
    kLoopType = 8, kMix = 9, kUpdNum = 34, kUpdHi = 39, kUpdLo = 40, kDpop = 41,
    kVeVolume = 50, kVeDelta = 51, kLoopFlag = 55, kFormat = 56, kLoopHi = 57, kLoopLo = 58,
    kEndHi = 59, kEndLo = 60, kCurHi = 61, kCurLo = 62, kCoefs = 63, kGain = 79, kPredScale = 80,
    kYn1 = 81, kYn2 = 82, kRatioHi = 83, kRatioLo = 84, kFrac = 85, kLast = 86,
    kLoopPredScale = 90, kLoopYn1 = 91, kLoopYn2 = 92, kLpfFlag = 93, kLpfYn1 = 94, kLpfA0 = 95,
    kLpfB0 = 96, kStreamLoopCnt = 97, kPbWords = 98,
};

// Mixer control bits (MusyX >= 2.0.1).
enum : u16 {
    kMainL = 0x0001, kMainR = 0x0002, kMainS = 0x0004, kMainRamp = 0x0008,
    kAuxAL = 0x0010, kAuxAR = 0x0020, kAuxALRRamp = 0x0040, kAuxAS = 0x0080, kAuxASRamp = 0x0100,
    kAuxBL = 0x0200, kAuxBR = 0x0400, kAuxBLRRamp = 0x0800, kAuxBS = 0x1000, kAuxBSRamp = 0x2000,
};

struct Voice {
    u16 w[kPbWords];
    u32 cur, end, loop;
    bool ended;

    u8 aram(u32 byte) const;
    s16 sample();
};

const std::vector<u8>* g_aram = nullptr;

u8 Voice::aram(u32 byte) const
{
    const auto& a = *g_aram;
    return byte < a.size() ? a[byte] : 0;
}

// One accelerator read: decodes the sample at the current address, advances,
// and handles the end address (loop or stop).
s16 Voice::sample()
{
    if (ended) return 0;
    s16 value = 0;
    switch (w[kFormat]) {
    case 0x00: {  // 4-bit ADPCM, addresses in nibbles
        if ((cur & 15) == 0) {
            w[kPredScale] = aram(cur >> 1);
            cur += 2;
        }
        u16 ps = w[kPredScale];
        s32 scale = 1 << (ps & 15);
        u32 index = (ps >> 4) & 7;
        s32 c1 = s16(w[kCoefs + index * 2]);
        s32 c2 = s16(w[kCoefs + index * 2 + 1]);
        u8 byte = aram(cur >> 1);
        s32 nibble = (cur & 1) ? (byte & 15) : (byte >> 4);
        if (nibble >= 8) nibble -= 16;
        s32 v = scale * nibble + ((0x400 + c1 * s16(w[kYn1]) + c2 * s16(w[kYn2])) >> 11);
        value = s16(std::clamp(v, -0x7FFF, 0x7FFF));
        w[kYn2] = w[kYn1];
        w[kYn1] = u16(value);
        break;
    }
    case 0x0A:  // 16-bit PCM, addresses in samples
        value = s16((u16(aram(cur * 2)) << 8) | aram(cur * 2 + 1));
        break;
    case 0x19:  // 8-bit PCM, addresses in bytes
        value = s16(s8(aram(cur)) * 256);
        break;
    default:
        fatal("DSP: unknown PB sample format 0x%x", w[kFormat]);
    }
    cur++;
    if (cur == end + 1) {
        if (w[kLoopFlag]) {
            w[kPredScale] = w[kLoopPredScale];
            if (!w[kLoopType]) {
                w[kYn1] = w[kLoopYn1];
                w[kYn2] = w[kLoopYn2];
            } else {
                w[kStreamLoopCnt]++;
            }
            cur = loop;
        } else {
            w[kState] = 0;
            ended = true;
        }
    }
    return value;
}

// Sample-rate conversion over the PB's 4-sample history.
void resample(Voice& v, s16* out, int count)
{
    u32 ratio = (u32(v.w[kRatioHi]) << 16) | v.w[kRatioLo];
    u32 pos = v.w[kFrac];
    s16* h = reinterpret_cast<s16*>(&v.w[kLast]);
    auto push = [&] {
        h[0] = h[1];
        h[1] = h[2];
        h[2] = h[3];
        h[3] = v.sample();
    };
    u16 type = v.w[kSrcSelect];
    for (int i = 0; i < count; ++i) {
        if (type == 2) {  // none: one input sample per output sample
            push();
            out[i] = h[3];
            continue;
        }
        s32 t = s32(pos & 0xFFFF);
        if (type == 1) {
            out[i] = clamp16(h[2] + s32((s64(h[3]) - h[2]) * t >> 16));
        } else {
            // Catmull-Rom between h[1] and h[2] (stand-in for the ROM polyphase taps).
            double x = t / 65536.0;
            double p0 = h[0], p1 = h[1], p2 = h[2], p3 = h[3];
            double y = p1 + 0.5 * x * (p2 - p0 + x * (2 * p0 - 5 * p1 + 4 * p2 - p3 + x * (3 * (p1 - p2) + p3 - p0)));
            out[i] = clamp16(s32(y >= 0 ? y + 0.5 : y - 0.5));
        }
        pos += ratio;
        while (pos >= 0x10000) {
            push();
            pos -= 0x10000;
        }
    }
    v.w[kFrac] = u16(pos);
}

void mix_add(s32* out, const s16* in, int count, u16* vol, u16* dpop, bool ramp)
{
    u16 volume = vol[0];
    s16 delta = ramp ? s16(vol[1]) : 0;
    s32 last = s16(*dpop);
    for (int i = 0; i < count; ++i) {
        s32 s = s32((s64(in[i]) * volume) >> 15);
        s = std::clamp(s, -32767, 32767);
        out[i] += s;
        volume = u16(volume + delta);
        last = s;
    }
    vol[0] = volume;
    *dpop = u16(s16(last));
}

void process_voice(Voice& v, int ms)
{
    s16 samples[kMs];
    resample(v, samples, kMs);
    u16 volume = v.w[kVeVolume];
    s16 delta = s16(v.w[kVeDelta]);
    for (int i = 0; i < kMs; ++i) {
        samples[i] = clamp16(s32((s64(samples[i]) * volume) >> 15));
        volume = u16(volume + delta);
    }
    v.w[kVeVolume] = volume;
    if (v.w[kLpfFlag]) {
        s32 yn1 = s16(v.w[kLpfYn1]);
        u32 a0 = v.w[kLpfA0], b0 = v.w[kLpfB0];
        for (int i = 0; i < kMs; ++i) {
            yn1 = s16((s64(a0) * samples[i] + s64(b0) * yn1) >> 15);
            samples[i] = s16(yn1);
        }
        v.w[kLpfYn1] = u16(s16(yn1));
    }
    u16 mc = v.w[kMixerCtrl];
    u16* mix = &v.w[kMix];
    u16* dpop = &v.w[kDpop];
    int o = ms * kMs;
    // _PBMIX order: L, R, AuxAL, AuxAR, AuxBL, AuxBR, AuxBS, S, AuxAS.
    // _PBDPOP order: L, AuxAL, AuxBL, R, AuxAR, AuxBR, S, AuxAS, AuxBS.
    if (mc & kMainL) mix_add(g_main[0] + o, samples, kMs, mix + 0, dpop + 0, mc & kMainRamp);
    if (mc & kMainR) mix_add(g_main[1] + o, samples, kMs, mix + 2, dpop + 3, mc & kMainRamp);
    if (mc & kMainS) mix_add(g_main[2] + o, samples, kMs, mix + 14, dpop + 6, mc & kMainRamp);
    if (mc & kAuxAL) mix_add(g_auxa[0] + o, samples, kMs, mix + 4, dpop + 1, mc & kAuxALRRamp);
    if (mc & kAuxAR) mix_add(g_auxa[1] + o, samples, kMs, mix + 6, dpop + 4, mc & kAuxALRRamp);
    if (mc & kAuxAS) mix_add(g_auxa[2] + o, samples, kMs, mix + 16, dpop + 7, mc & kAuxASRamp);
    if (mc & kAuxBL) mix_add(g_auxb[0] + o, samples, kMs, mix + 8, dpop + 2, mc & kAuxBLRRamp);
    if (mc & kAuxBR) mix_add(g_auxb[1] + o, samples, kMs, mix + 10, dpop + 5, mc & kAuxBLRRamp);
    if (mc & kAuxBS) mix_add(g_auxb[2] + o, samples, kMs, mix + 12, dpop + 8, mc & kAuxBSRamp);
}

void process_pbs(u32 pb_addr)
{
    int guard = 0;
    while (pb_addr) {
        if (++guard > 256) fatal("DSP: PB list does not terminate");
        Voice v;
        for (int i = 0; i < kPbWords; ++i) v.w[i] = rd16(pb_addr + 2 * i);
        v.cur = (u32(v.w[kCurHi]) << 16) | v.w[kCurLo];
        v.end = (u32(v.w[kEndHi]) << 16) | v.w[kEndLo];
        v.loop = (u32(v.w[kLoopHi]) << 16) | v.w[kLoopLo];
        v.ended = false;
        u32 updates = addr(v.w[kUpdHi], v.w[kUpdLo]);
        u32 update_index = 0;
        for (int ms = 0; ms < 5; ++ms) {
            for (u32 n = 0; n < v.w[kUpdNum + ms]; ++n, ++update_index) {
                u16 word = rd16(updates + 4 * update_index);
                u16 value = rd16(updates + 4 * update_index + 2);
                if (word >= kPbWords) fatal("DSP: PB update of word %u", word);
                v.w[word] = value;
                if (word == kCurHi || word == kCurLo) v.cur = (u32(v.w[kCurHi]) << 16) | v.w[kCurLo];
            }
            if (v.w[kState] == 1 && !v.ended) process_voice(v, ms);
        }
        v.w[kCurHi] = u16(v.cur >> 16);
        v.w[kCurLo] = u16(v.cur);
        for (int i = 0; i < kPbWords; ++i) wr16(pb_addr + 2 * i, v.w[i]);
        pb_addr = (v.w[kNextHi] | v.w[kNextLo]) ? addr(v.w[kNextHi], v.w[kNextLo]) : 0;
    }
}

void setup(u32 spb)
{
    s32* lines[9] = {g_main[0], g_main[1], g_main[2], g_auxa[0], g_auxa[1], g_auxa[2],
                     g_auxb[0], g_auxb[1], g_auxb[2]};
    for (int b = 0; b < 9; ++b) {
        s32 value = s32((u32(rd16(spb + 6 * b)) << 16) | rd16(spb + 6 * b + 2));
        s16 delta = s16(rd16(spb + 6 * b + 4));
        for (int i = 0; i < kFrame; ++i) {
            lines[b][i] = value;
            value += delta;
        }
    }
}

void add_from(u32 a, s32 (*dst)[kFrame], int count, u16 volume = 0x8000)
{
    const u8* p = host(a);
    for (int b = 0; b < count; ++b)
        for (int i = 0; i < kFrame; ++i, p += 4) {
            s32 v = rds32(p);
            dst[b][i] += volume == 0x8000 ? v : s32((s64(v) * volume) >> 15);
        }
}

// ---- host audio sink ----------------------------------------------------------------------------

std::FILE* g_dump = nullptr;
u32 g_dump_frames = 0;

void dump_header(u32 frames)
{
    auto le32 = [](u8* p, u32 v) { p[0] = u8(v); p[1] = u8(v >> 8); p[2] = u8(v >> 16); p[3] = u8(v >> 24); };
    u8 h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0,
                1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0};
    le32(h + 4, 36 + frames * 4);
    le32(h + 24, 32000);
    le32(h + 28, 32000 * 4);
    le32(h + 40, frames * 4);
    std::fseek(g_dump, 0, SEEK_SET);
    std::fwrite(h, 1, 44, g_dump);
    std::fseek(g_dump, 0, SEEK_END);
}

void output(const s16* lr, u32 frames)
{
    static bool init = false;
    if (!init) {
        init = true;
        if (const char* path = std::getenv("XD_AUDIO_DUMP")) {
            g_dump = std::fopen(path, "wb");
            if (g_dump) dump_header(0);
            else log("audio: cannot write %s", path);
        }
    }
    if (g_dump) {
        std::fwrite(lr, 4, frames, g_dump);
        g_dump_frames += frames;
        if ((g_dump_frames & 0x7FFF) < frames) dump_header(g_dump_frames);
    }
    render_audio(lr, frames);
}

void output_samples(u32 surround, u32 lr)
{
    write_buffers(surround, &g_main[2], 1);
    u8* p = host(lr);
    s16 host_lr[kFrame * 2];
    for (int i = 0; i < kFrame; ++i) {
        s16 l = clamp16(g_main[0][i]), r = clamp16(g_main[1][i]);
        // The AI DMA buffer holds right then left, big-endian.
        p[4 * i + 0] = u8(u16(r) >> 8);
        p[4 * i + 1] = u8(r);
        p[4 * i + 2] = u8(u16(l) >> 8);
        p[4 * i + 3] = u8(l);
        host_lr[2 * i] = l;
        host_lr[2 * i + 1] = r;
    }
    output(host_lr, kFrame);
}

void run_command_list(u32 p)
{
    ProfileScope prof(kProfDsp);
    for (int guard = 0;; ++guard) {
        if (guard > 4096) fatal("DSP: command list does not end");
        u16 cmd = rd16(p);
        auto arg = [&](int i) { return rd16(p + 2 * i); };
        switch (cmd) {
        case 0:  // SETUP
            setup(addr(arg(1), arg(2)));
            p += 6;
            break;
        case 1: {  // DL_AND_VOL_MIX: another studio's previous output into this one
            u32 a = addr(arg(1), arg(2));
            add_from(a, g_main, 3, arg(3));
            add_from(a, g_auxa, 3, arg(4));
            add_from(a, g_auxb, 3, arg(5));
            p += 12;
            break;
        }
        case 2:  // PB_ADDR
            g_pb_list = addr(arg(1), arg(2));
            p += 6;
            break;
        case 3:  // PROCESS
            process_pbs(g_pb_list);
            p += 2;
            break;
        case 4:    // MIX_AUXA: send this frame's AUX A, add the processed return
        case 5: {  // MIX_AUXB
            s32 (*aux)[kFrame] = cmd == 4 ? g_auxa : g_auxb;
            write_buffers(addr(arg(1), arg(2)), aux, 3);
            add_from(addr(arg(3), arg(4)), g_main, 3);
            p += 10;
            break;
        }
        case 6:  // UPLOAD_LRS
            write_buffers(addr(arg(1), arg(2)), g_main, 3);
            p += 6;
            break;
        case 9:  // MIX_AUXB_NOWRITE: add a studio's main output
            add_from(addr(arg(1), arg(2)), g_main, 3);
            p += 6;
            break;
        case 13:  // MORE: continue in the next block
            p = addr(arg(1), arg(2));
            break;
        case 14:  // OUTPUT
            output_samples(addr(arg(1), arg(2)), addr(arg(3), arg(4)));
            p += 10;
            break;
        case 15:  // END
            return;
        case 16: {  // MIX_AUXB_LR (Dolby Pro Logic II studios)
            write_buffers(addr(arg(1), arg(2)), g_auxb, 2);
            const u8* src = host(addr(arg(3), arg(4)));
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < kFrame; ++i, src += 4) {
                    s32 v = rds32(src);
                    g_auxb[c][i] = v;
                    g_main[c][i] += v;
                }
            p += 10;
            break;
        }
        case 17: {  // SET_OPPOSITE_LR: last frame's surround, matrixed
            const u8* src = host(addr(arg(1), arg(2)));
            for (int i = 0; i < kFrame; ++i, src += 4) {
                s32 v = rds32(src);
                g_main[0][i] = -v;
                g_main[1][i] = v;
                g_main[2][i] = 0;
            }
            p += 6;
            break;
        }
        case 18: {  // compressor (sndCompressorEnable): not modelled
            static bool told = false;
            if (!told) log("audio: DSP output compressor is not applied");
            told = true;
            p += 10;
            break;
        }
        default:
            fatal("DSP: unknown MusyX command %u at 0x%08x", cmd, p);
        }
    }
}

} // namespace

namespace xdh {
void dsp_set_aram(const std::vector<u8>* aram) { g_aram = aram; }
}

// Retail: salBuildCommandList, then mail the list to the DSP. The DSP finishes
// before the next AI interrupt; here it runs at once.
XDG void xdg_salCtrlDsp(u32 dest)
{
    xdg_salBuildCommandList(dest, 0);
    if (!g_aram) fatal("DSP: no ARAM");
    run_command_list(rd32(xdg_dspCmdList));
}
