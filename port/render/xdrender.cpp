// Renderer bridge: forwards the guest's GP command stream to Aurora.
//
// The guest GX library writes hardware commands whose memory references are
// physical addresses (vertex arrays, textures, palettes, copy destinations).
// Aurora's command processor takes the same stream, but receives memory
// through host pointers in its private GX_AURORA commands. This bridge tracks
// the registers that carry addresses, resolves them against guest memory and
// emits the matching Aurora commands before each draw or copy that uses them.
// Every other command is forwarded unchanged.
#include "port/render.h"

#include <aurora/aurora.h>
#include <aurora/event.h>
#include <aurora/gfx.h>
#include <dolphin/gx.h>
#include <dolphin/gx/GXAurora.h>
#include <dolphin/gx/GXCommandList.h>
#include <dolphin/pad.h>
#include <dolphin/thp.h>
#include <dolphin/vi.h>
#include <aurora/pad.hpp>
#include <SDL3/SDL.h>

#include <xxhash.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The recomp's per-draw UI classifier (no Dolphin dependencies), shared read-only.
#include "../../frontend/widescreen_policy.hpp"

#ifdef _WIN32
#define XDR_EXPORT extern "C" __declspec(dllexport)
#else
#define XDR_EXPORT extern "C" __attribute__((visibility("default")))
#endif


// port/render/aurora.cmake: per-frame vertex array uploads.
namespace aurora::gx::fifo {
void xd_array_uploads_reset() noexcept;
}
namespace {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s32 = int32_t;

u16 be16(const u8* p) { return u16((p[0] << 8) | p[1]); }
u32 be32(const u8* p) { return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3]; }

struct Texture {
    u32 mode0 = 0, mode1 = 0, image0 = 0, image3 = 0, tlut = 0;
    bool dirty = false;
};

struct TlutLoad {
    u32 address = 0;
    u16 entries = 0;
};

struct Cached {
    u32 frame = ~0u;
    u32 version = 0;
};

// Per-draw projection, viewport and scissor state. It drives widescreen (preview, only
// when XdrConfig.widescreen is set) and tall off-screen passes (always).
struct Wide {
    float scale = 1.0f;          // (4/3) / content framebuffer aspect; 1: inactive
    float aspect = 4.0f / 3.0f;  // content framebuffer aspect
    u32 xf[256] = {};            // XF position matrix memory (0x000-0x0FF), raw bits
    u32 pos_mtx = 0;             // current position matrix (row address / 3 units as GX writes them)
    u32 proj[7] = {};            // guest projection block (0x1020-0x1026)
    float vp[6] = {};            // guest viewport block (0x101A-0x101F), retail encoding
    bool have_proj = false, have_vp = false;
    u32 sent_proj[7] = {};       // what Aurora currently holds
    float sent_vp[6] = {};
    u32 sent_scissor[2] = {0x20000000u, 0x21000000u};  // BP 0x20/0x21 as last written
    std::unordered_set<u32> copy_dests;  // EFB copy destinations (physical)
    struct Rect { float left, top, width, height; };
    std::vector<Rect> remapped;          // logical viewports remapped since the last EFB copy
    float pixels_x = 1.0f, pixels_y = 1.0f;  // framebuffer pixels per logical unit
    struct Panel { int sides; float left, right, bottom, top; };
    std::vector<Panel> panels;               // panels attached to the 4:3 edge, drawn in this frame
    std::vector<u8> extension;               // draws that replace a panel attached to the screen edge
    float tall_extent = 0.0f;            // bottom of a viewport past the 480 lines, since the last copy
    bool logged_first = false;
    // Counters for the current report interval.
    u64 world = 0, ui = 0, full_ui = 0, full_world = 0, vp_remaps = 0, scissor_remaps = 0, copy_remaps = 0,
        ortho = 0, ortho_ui = 0, full_ortho = 0, draws = 0;
    u32 report_frame = 0;
};

struct Bridge {
    u8* memory = nullptr;
    u32 memory_size = 0;
    std::vector<u8> out;

    u32 vcd_lo = 0, vcd_hi = 0, vat[3][8] = {};
    u32 array_base[16] = {}, array_stride[16] = {};
    const u8* emitted_array[16] = {};
    u32 emitted_size[16] = {};

    u32 bp[256] = {};
    u32 bp_mask = 0xFFFFFF;
    Texture tex[8];
    TlutLoad tlut_at[1024];
    u8 tlut_slot[1024] = {};
    u32 next_tlut_slot = 0;
    std::unordered_map<u64, u32> texture_ids, tlut_ids;
    std::unordered_map<u32, Cached> versions;  // by object id (textures) or id | 0x80000000 (palettes)
    u32 next_id = 1;

    u32 frame = 0;
    bool in_frame = false;
    bool quit = false;
    bool widescreen = false;
    bool async_shaders = false;
    Wide wide;
    SDL_AudioStream* audio = nullptr;
    bool audio_enabled = false;
    u64 audio_retry_at = 0;  // SDL_GetTicks() of the next attempt while no device opens
    float volume = 1.0f;
    XdrStats stats = {};
    u64 skipped_vertices = 0;  // position index all ones

    AuroraReadbackStream readback = 0;
    u64 capture_key = 0;  // new for each capture: a stream keeps returning its last completed one
    std::string capture_path;
    bool capture_issued = false;
    u32 capture_width = 0, capture_height = 0, capture_frame = 0;
    std::vector<u8> capture_pixels;
} g;

void put8(u8 v) { g.out.push_back(v); }
void put16(u16 v) { put8(u8(v >> 8)), put8(u8(v)); }
void put32(u32 v) { put16(u16(v >> 16)), put16(u16(v)); }
void put64(u64 v) { put32(u32(v >> 32)), put32(u32(v)); }
void aurora_cmd(u16 cmd) { put8(GX_AURORA), put16(cmd); }

void flush()
{
    if (g.out.empty()) return;
    if (g.in_frame) GXCallDisplayList(g.out.data(), u32(g.out.size()));
    g.out.clear();
}

const u8* host(u32 physical, u32 size)
{
    physical &= 0x3FFFFFFFu;
    if (physical >= g.memory_size || size > g.memory_size - physical) return nullptr;
    return g.memory + physical;
}

u32 hash32(const void* data, size_t size) { return u32(XXH3_64bits(data, size)) | 1u; }

u32 object_id(std::unordered_map<u64, u32>& ids, u64 key)
{
    auto [it, inserted] = ids.try_emplace(key, g.next_id);
    if (inserted) g.next_id++;
    return it->second;
}

// Version of guest data behind an object, rehashed once per frame.
u32 data_version(u32 key, const u8* data, u32 size)
{
    Cached& c = g.versions[key];
    if (c.frame != g.frame) {
        c.frame = g.frame;
        c.version = hash32(data, size);
    }
    return c.version;
}

// ---- Vertex layout ------------------------------------------------------------------

u32 component_size(u32 format)
{
    static const u32 kSize[8] = {1, 1, 2, 2, 4, 0, 0, 0};
    return kSize[format & 7];
}

u32 color_size(u32 type)
{
    static const u32 kSize[8] = {2, 3, 4, 2, 3, 4, 0, 0};
    return kSize[type & 7];
}

struct Attribute {
    u32 array;      // GX array index (0 = position ... 11 = texture coordinate 7)
    u32 offset;     // byte offset in the vertex
    u32 index_size; // 1 or 2 bytes when indexed, 0 when direct
    u32 element;    // bytes of one array element
    u32 indices;    // index count (3 for NBT with per-component indices)
};

// Builds the vertex layout of a format; returns the vertex size.
u32 vertex_layout(u32 fmt, std::vector<Attribute>& attributes)
{
    const u32 a = g.vat[0][fmt], b = g.vat[1][fmt], c = g.vat[2][fmt];
    const u32 lo = g.vcd_lo, hi = g.vcd_hi;
    u32 offset = 0;
    for (int i = 0; i < 9; i++) offset += (lo >> i) & 1;  // matrix indices
    auto add = [&](u32 array, u32 desc, u32 direct, u32 element, u32 indices) {
        if (desc == 1) {
            offset += direct;
        } else if (desc >= 2) {
            const u32 size = desc == 2 ? 1 : 2;
            attributes.push_back({array, offset, size, element, indices});
            offset += size * indices;
        }
    };
    const u32 pos = (((a >> 0) & 1) ? 3 : 2) * component_size((a >> 1) & 7);
    add(0, (lo >> 9) & 3, pos, pos, 1);
    const bool nbt = (a >> 9) & 1;
    const u32 nrm = (nbt ? 9 : 3) * component_size((a >> 10) & 7);
    add(1, (lo >> 11) & 3, nrm, nrm, (nbt && ((a >> 31) & 1)) ? 3 : 1);
    for (u32 i = 0; i < 2; i++) {
        const u32 col = color_size((a >> (14 + 4 * i)) & 7);
        add(2 + i, (lo >> (13 + 2 * i)) & 3, col, col, 1);
    }
    const u32 elem[8] = {(a >> 21) & 1, (b >> 0) & 1, (b >> 9) & 1, (b >> 18) & 1,
                         (b >> 27) & 1, (c >> 5) & 1, (c >> 14) & 1, (c >> 23) & 1};
    const u32 fmts[8] = {(a >> 22) & 7, (b >> 1) & 7, (b >> 10) & 7, (b >> 19) & 7,
                         (b >> 28) & 7, (c >> 6) & 7, (c >> 15) & 7, (c >> 24) & 7};
    for (u32 i = 0; i < 8; i++) {
        const u32 tc = (elem[i] ? 2 : 1) * component_size(fmts[i]);
        add(4 + i, (hi >> (2 * i)) & 3, tc, tc, 1);
    }
    return offset;
}

// Vertex layouts by format, rebuilt after a VCD or VAT write.
struct Layout {
    bool valid = false;
    u32 vertex = 0;
    std::vector<Attribute> attributes;
};
Layout g_layouts[8];

const Layout& layout(u32 fmt)
{
    Layout& l = g_layouts[fmt];
    if (!l.valid) {
        l.attributes.clear();
        l.vertex = vertex_layout(fmt, l.attributes);
        l.valid = true;
    }
    return l;
}

void invalidate_layouts(int fmt = -1)
{
    for (int i = 0; i < 8; i++)
        if (fmt < 0 || fmt == i) g_layouts[i].valid = false;
}

// Largest index an attribute uses in a draw.
u32 max_index(const u8* vertices, u32 count, u32 vertex, const Attribute& at)
{
    u32 max = 0;
    const u8* p = vertices + at.offset;
    if (at.index_size == 1) {
        for (u32 v = 0; v < count; v++, p += vertex)
            for (u32 k = 0; k < at.indices; k++) max = std::max(max, u32(p[k]));
    } else {
        for (u32 v = 0; v < count; v++, p += vertex)
            for (u32 k = 0; k < at.indices; k++) max = std::max(max, u32(be16(p + 2 * k)));
    }
    return max;
}

void ensure_array(u32 array, u32 bytes)
{
    const u32 base = g.array_base[array] & 0x3FFFFFFFu;
    if (base >= g.memory_size) return;
    bytes = std::min((bytes + 31) & ~31u, g.memory_size - base);
    const u8* data = g.memory + base;
    if (g.emitted_array[array] == data && g.emitted_size[array] >= bytes) return;
    // Each array is loaded with the largest extent seen for its address, so it is
    // uploaded once per frame instead of again whenever a draw indexes further.
    static std::unordered_map<const u8*, u32> extent;
    u32& seen = extent[data];
    bytes = seen = std::max(seen, bytes);
    if (g.emitted_array[array] == data && g.emitted_size[array] >= bytes) return;
    aurora_cmd(u16(GX_AURORA_LOAD_ARRAYBASE + array));
    put64(u64(uintptr_t(data)));
    put32(bytes);
    put8(0);  // big-endian guest data
    g.emitted_array[array] = data;
    g.emitted_size[array] = bytes;
    g.stats.array_loads++;
}

// ---- Textures -----------------------------------------------------------------------

u32 texture_bytes(u32 fmt, u32 width, u32 height, u32 levels)
{
    u32 tw = 4, th = 4, tile = 32;
    switch (fmt) {
    case 0: case 8: case 14: tw = 8; th = 8; break;  // I4, C4, CMPR
    case 1: case 2: case 9: tw = 8; th = 4; break;   // I8, IA4, C8
    case 6: tile = 64; break;                        // RGBA8
    default: break;
    }
    u32 total = 0;
    for (u32 l = 0; l < levels; l++) {
        total += ((width + tw - 1) / tw) * ((height + th - 1) / th) * tile;
        if (width == 1 && height == 1) break;
        width = std::max(1u, width >> 1);
        height = std::max(1u, height >> 1);
    }
    return total;
}

u32 tlut_slot(u32 tmem)
{
    tmem &= 0x3FF;
    if (!g.tlut_slot[tmem]) {
        g.tlut_slot[tmem] = u8(1 + g.next_tlut_slot % 20);
        g.next_tlut_slot++;
    }
    return g.tlut_slot[tmem] - 1u;
}

void emit_tlut(u32 tlut_reg)
{
    const u32 tmem = tlut_reg & 0x3FF, format = (tlut_reg >> 10) & 3;
    const TlutLoad& load = g.tlut_at[tmem];
    const u8* data = host(load.address, load.entries * 2u);
    if (!data || !load.entries) return;
    const u32 id = object_id(g.tlut_ids, (u64(load.address) << 16) | load.entries);
    aurora_cmd(GX_AURORA_LOAD_TLUT);
    put8(u8(tlut_slot(tmem)));
    put64(u64(uintptr_t(data)));
    put32(format);
    put16(load.entries);
    put32(id);
    put32(data_version(id | 0x80000000u, data, load.entries * 2u));
    g.stats.tlut_loads++;
}

u32 trace_frame();

void emit_textures()
{
    for (u32 m = 0; m < 8; m++) {
        Texture& t = g.tex[m];
        if (!t.dirty) continue;
        t.dirty = false;
        const u32 address = (t.image3 & 0xFFFFFF) << 5;
        if (!address) continue;
        const u32 width = (t.image0 & 0x3FF) + 1, height = ((t.image0 >> 10) & 0x3FF) + 1;
        const u32 fmt = (t.image0 >> 20) & 0xF;
        const u32 min_filter = (t.mode0 >> 5) & 7;
        const u32 max_lod = (t.mode1 >> 8) & 0xFF;
        const bool mips = min_filter != 0 && min_filter != 4 && max_lod > 0;
        const u32 levels = mips ? 1 + (max_lod + 15) / 16 : 1;
        u32 bytes = texture_bytes(fmt, width, height, levels);
        const u8* data = host(address, bytes);
        if (!data) {
            data = host(address, 32);
            if (!data) continue;
            bytes = g.memory_size - (address & 0x3FFFFFFFu);
        }
        const bool palette = fmt == 8 || fmt == 9 || fmt == 10;
        u32 slot = 0;
        if (palette) {
            emit_tlut(t.tlut);
            slot = tlut_slot(t.tlut);
        }
        if (g.frame == trace_frame()) {
            u32 nonzero = 0;
            for (u32 i = 0; i < bytes; i++) nonzero += data[i] != 0;
            std::fprintf(stderr, "[xdr] f%u: texmap %u at %08x %ux%u fmt %u mips %d: %u bytes, %u nonzero\n", g.frame, m,
                         address, width, height, fmt, int(mips), bytes, nonzero);
        }
        const u64 key = (u64(address) << 32) ^ (u64(fmt) << 28) ^ (u64(width) << 14) ^ height ^ (u64(mips) << 27);
        const u32 id = object_id(g.texture_ids, key);
        aurora_cmd(GX_AURORA_LOAD_TEXOBJ);
        put8(u8(m));
        put64(u64(uintptr_t(data)));
        put32(width);
        put32(height);
        put32(fmt);
        put32(slot);
        put8(mips ? 1 : 0);
        put32(id);
        put32(data_version(id, data, bytes));
        g.stats.texture_loads++;
    }
}

// ---- EFB copies ---------------------------------------------------------------------

u32 copy_format(u32 copy, u32 pe_control)
{
    const u32 pe = ((copy >> 4) & 7) | (((copy >> 3) & 1) << 3);
    const bool intensity = ((copy >> 15) & 3) == 3;
    if ((pe_control & 7) == 3) {  // Z24 pixel format: depth copy
        switch (pe) {
        case 1: return GX_TF_Z8;
        case 3: return GX_TF_Z16;
        case 6: return GX_TF_Z24X8;
        default: return 0x30u | pe;  // GX_CTF_Z4, Z8M, Z8L, Z16L
        }
    }
    if (intensity) return pe == 6 ? GX_CTF_YUVA8 : pe;  // GX_TF_I4/I8/IA4/IA8
    if (pe == 4 || pe == 5 || pe == 6) return pe;     // RGB565, RGB5A3, RGBA8
    return 0x20u | pe;                                 // GX_CTF_R4 ... GB8
}

void write_capture()
{
    std::FILE* f = std::fopen(g.capture_path.c_str(), "wb");
    if (f) {
        std::fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", g.capture_width,
                     g.capture_height);
        std::fwrite(g.capture_pixels.data(), 1, g.capture_pixels.size(), f);
        std::fclose(f);
        std::fprintf(stderr, "[xdr] captured %ux%u frame %u to %s\n", g.capture_width, g.capture_height,
                     g.capture_frame, g.capture_path.c_str());
    }
    g.capture_path.clear();
    g.capture_issued = false;
}

void poll_capture()
{
    if (!g.capture_issued) return;
    g.capture_pixels.resize(size_t(g.capture_width) * g.capture_height * 4);
    AuroraReadbackDest dest = {g.capture_key, g.capture_pixels.data(), u32(g.capture_pixels.size()), GX_FALSE};
    if (AuroraReadbackGet(g.readback, &dest, 1) && dest.found) write_capture();
}


// Lines Aurora's logical framebuffer has. Retail's EFB has 528: see wide_fit_tall().
constexpr s32 kEfbLines = 480;

void wide_frame();
void wide_copy_source(s32& left, s32 top, s32& width, s32 height);

void next_frame()
{
    flush();
    if (g.in_frame) aurora_end_frame();
    aurora::gx::fifo::xd_array_uploads_reset();
    g.stats.frames++;
    g.frame++;
    g.wide.panels.clear();
    for (auto& size : g.emitted_size) size = 0;
    for (auto& t : g.tex) t.dirty = true;
    g.in_frame = aurora_begin_frame();
    // Draws wait for their pipeline unless asynchronous shaders were chosen:
    // a first-time compile stalls a frame instead of dropping geometry from it.
    AuroraSetDrawsBlocking(!g.async_shaders);
    poll_capture();
    wide_frame();
}

void efb_copy(u32 value)
{
    const u32 tl = g.bp[0x49], wh = g.bp[0x4A];
    const s32 left = s32(tl & 0x3FF), top = s32((tl >> 10) & 0x3FF);
    const s32 width = s32((wh & 0x3FF) + 1), height = s32(((wh >> 10) & 0x3FF) + 1);
    if (value & (1u << 14)) {
        if (!g.capture_path.empty() && !g.capture_issued && g.in_frame) {
            flush();
            g.capture_issued = AuroraReadbackCaptureColor(g.readback, ++g.capture_key, &g.capture_width, &g.capture_height);
            g.capture_frame = g.frame;
        }
        aurora_cmd(GX_AURORA_LOAD_DISP_COPY_SRC);
        put32(u32(left)), put32(u32(top)), put32(u32(width)), put32(u32(height));
        put8(GX_LOAD_BP_REG), put32(value);
        g.stats.xfb_copies++;
        next_frame();
        return;
    }
    const bool half = (value >> 9) & 1;
    const u32 dw = half ? std::max(1, width / 2) : u32(width), dh = half ? std::max(1, height / 2) : u32(height);
    const u32 dest = (g.bp[0x4B] & 0xFFFFFF) << 5;
    const u8* data = host(dest, 32);
    if (!data) return;
    s32 src_left = left, src_top = top, src_width = width, src_height = height;
    if (g.wide.tall_extent > 0.0f && top + height > kEfbLines) {
        const float f = float(kEfbLines) / g.wide.tall_extent;
        src_top = s32(std::lround(float(top) * f));
        src_height = std::clamp(s32(std::lround(float(top + height) * f)), src_top + 1, kEfbLines) - src_top;
    }
    g.wide.tall_extent = 0.0f;
    if (g.widescreen) {
        wide_copy_source(src_left, top, src_width, height);
        if (g.wide.copy_dests.size() > 4096) g.wide.copy_dests.clear();
        g.wide.copy_dests.insert(dest);
    }
    aurora_cmd(GX_AURORA_LOAD_COPY_SRC);
    put32(u32(src_left)), put32(u32(src_top)), put32(u32(src_width)), put32(u32(src_height));
    aurora_cmd(GX_AURORA_LOAD_COPY_DST);
    put32(dw), put32(dh), put32(copy_format(value, g.bp[0x43])), put8(0);
    aurora_cmd(GX_AURORA_LOAD_COPY_DEST);
    put64(u64(uintptr_t(data)));
    put8(GX_LOAD_BP_REG), put32(value);
    flush();
    g.stats.efb_copies++;
}

// ---- Widescreen (preview) -----------------------------------------------------------
//
// With widescreen on, Aurora stretches the logical 640x480 frame to the content
// framebuffer's aspect (AURORA_VIEWPORT_STRETCH). Per draw, the bridge restores the
// proportions, with s = (4/3) / content aspect:
//  - World: a perspective draw over a full-width viewport is widened. The projection's
//    x terms are scaled by s, which keeps the vertical field of view.
//  - 2D UI: XD's mirrored sprite/text perspective (frontend/widescreen_policy.hpp) is
//    scaled by the same s, which keeps it 4:3 in the centre. Full-surface quads that
//    are untextured or sample an EFB copy (fades, framebuffer blits) are left alone and
//    keep covering the screen.
//  - Any other perspective draw in a partial viewport (menu model portraits) keeps its
//    projection; its viewport is mapped through the centre compression
//    x -> 320 + (x - 320) * s. 4:3 draws (UI and remapped viewports) also get their
//    scissor mapped; a full-width scissor becomes the original 4:3 screen. An EFB copy of a remapped viewport
//    copies the remapped rectangle.
//  - Screen-space orthographic 2D (logical 640-wide extent, full-width viewport) stays
//    4:3 in the centre too, except full-surface quads that are not movies. Other orthographic draws
//    (shadow textures in partial viewports, copy passes, the perf bar) are unchanged.
// With widescreen off the scale is 1 and none of these rules apply.

constexpr float kLogicalCentre = 320.0f;  // the port's EFB is the logical 640x480 frame
constexpr float kOriginalAspect = 4.0f / 3.0f;
constexpr float kEdge = 0.01f;  // rounding tolerance for viewport and copy edges

float bits_f(u32 v)
{
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

u32 f_bits(float f)
{
    u32 v;
    std::memcpy(&v, &f, 4);
    return v;
}

float compress_x(float x) { return kLogicalCentre + (x - kLogicalCentre) * g.wide.scale; }

u32 wide_report_interval()
{
    static const u32 interval = [] {
        const char* v = std::getenv("XDR_WIDE_REPORT");
        return v ? u32(std::strtoul(v, nullptr, 10)) : 300u;
    }();
    return interval;
}

// Once per frame: follow the content framebuffer size and report the counters.
void wide_frame()
{
    Wide& w = g.wide;
    u32 width = 0, height = 0;
    AuroraGetRenderSize(&width, &height);
    if (width && height) {
        w.pixels_x = float(width) / 640.0f;
        w.pixels_y = float(height) / float(kEfbLines);
    }
    if (g.widescreen) {
        // A window narrower than 4:3 has no room to widen into: letterbox instead of
        // squeezing the picture.
        const AuroraWindowSize window = aurora_get_window_size();
        AuroraSetViewportPolicy(window.native_fb_width * 3 < window.native_fb_height * 4 ? AURORA_VIEWPORT_FIT
                                                                                        : AURORA_VIEWPORT_STRETCH);
    }
    if (g.widescreen && width && height) {
        w.aspect = float(width) / float(height);
        w.scale = w.aspect > kOriginalAspect + 0.01f ? kOriginalAspect / w.aspect : 1.0f;
    }
    w.remapped.clear();
    w.tall_extent = 0.0f;
    const u32 interval = g.widescreen ? wide_report_interval() : 0;
    if (interval && g.frame - w.report_frame >= interval) {
        std::fprintf(stderr,
                     "[xd-wide] frames %u-%u (content %ux%u, scale %.4f): %llu draws, %llu world widened, %llu UI "
                     "4:3, %llu full-surface kept (%llu UI, %llu world), %llu viewports remapped, %llu scissors "
                     "remapped, %llu copies remapped, %llu orthographic unchanged, %llu orthographic 2D 4:3, %llu orthographic "
                     "full-surface kept\n",
                     w.report_frame, g.frame - 1, width, height, double(w.scale), (unsigned long long)w.draws,
                     (unsigned long long)w.world, (unsigned long long)w.ui,
                     (unsigned long long)(w.full_ui + w.full_world), (unsigned long long)w.full_ui,
                     (unsigned long long)w.full_world, (unsigned long long)w.vp_remaps,
                     (unsigned long long)w.scissor_remaps, (unsigned long long)w.copy_remaps,
                     (unsigned long long)w.ortho, (unsigned long long)w.ortho_ui, (unsigned long long)w.full_ortho);
        w.world = w.ui = w.full_ui = w.full_world = w.vp_remaps = w.scissor_remaps = w.copy_remaps = w.ortho =
            w.ortho_ui = w.full_ortho = w.draws = 0;
        w.report_frame = g.frame;
    }
}

// Shadows the XF state the classifier needs. Called before the load is forwarded,
// which leaves Aurora holding the guest's projection and viewport.
void wide_xf(const u8* bytes, u32 size)
{
    Wide& w = g.wide;
    const u32 count = be16(bytes + 1) + 1u, addr = be16(bytes + 3);
    if (size < 5 + count * 4) return;
    const u8* data = bytes + 5;
    for (u32 i = 0; i < count; i++) {
        const u32 a = addr + i;
        if (a < 0x100) w.xf[a] = be32(data + i * 4);
        else if (a == 0x1018) w.pos_mtx = be32(data + i * 4) & 0x3F;
    }
    if (addr <= 0x101A && addr + count >= 0x1020) {
        for (u32 j = 0; j < 6; j++) w.vp[j] = bits_f(be32(data + (0x101A - addr + j) * 4));
        std::memcpy(w.sent_vp, w.vp, sizeof(w.vp));
        w.have_vp = true;
    }
    if (addr <= 0x1020 && addr + count >= 0x1027) {
        for (u32 j = 0; j < 7; j++) w.proj[j] = be32(data + (0x1020 - addr + j) * 4);
        std::memcpy(w.sent_proj, w.proj, sizeof(w.proj));
        w.have_proj = true;
    }
}

// Indexed position matrix load (array 12).
void wide_xf_indexed(const u8* bytes)
{
    const u32 index = be16(bytes + 1), addr_len = be16(bytes + 3);
    const u32 words = (addr_len >> 12) + 1, dst = addr_len & 0xFFF;
    if (dst >= 0x100) return;
    const u8* src = host(g.array_base[12] + index * g.array_stride[12], words * 4);
    if (!src) return;
    for (u32 i = 0; i < words && dst + i < 0x100; i++) g.wide.xf[dst + i] = be32(src + i * 4);
}

bool wide_efb_copy_texture(u32 map)
{
    const u32 address = (g.tex[map & 7].image3 & 0xFFFFFF) << 5;
    return address && g.wide.copy_dests.count(address) != 0;
}

// Fades and framebuffer blits: no texture in the TEV stages, or one that samples an
// EFB copy (the recomp's full-surface test).
bool wide_surface_candidate()
{
    const u32 gen = g.bp[0x00];
    const u32 stages = ((gen >> 10) & 0xF) + 1, indirect = (gen >> 16) & 7;
    bool textured = false;
    for (u32 s = 0; s < stages; s++) {
        const u32 order = g.bp[0x28 + s / 2] >> ((s & 1) ? 12 : 0);
        if (!((order >> 6) & 1)) continue;
        textured = true;
        if (wide_efb_copy_texture(order & 7)) return true;
    }
    for (u32 i = 0; i < indirect; i++) {
        textured = true;
        if (wide_efb_copy_texture(g.bp[0x27] >> (6 * i))) return true;
    }
    return !textured;
}

float wide_component(const u8* p, u32 type, u32 frac)
{
    switch (type) {
    case 0: return std::ldexp(float(p[0]), -int(frac));
    case 1: return std::ldexp(float(int8_t(p[0])), -int(frac));
    case 2: return std::ldexp(float(be16(p)), -int(frac));
    case 3: return std::ldexp(float(int16_t(be16(p))), -int(frac));
    default: return bits_f(be32(p));
    }
}

// Clip-space x, y and w of a vertex under the guest's matrix and projection.
bool wide_clip(const u8* vtx, u32 fmt, float clip[3])
{
    const Wide& w = g.wide;
    const u32 a = g.vat[0][fmt], lo = g.vcd_lo;
    const u32 comps = (a & 1) ? 3 : 2, type = (a >> 1) & 7, frac = (a >> 4) & 31;
    const u32 csize = component_size(type);
    if (!csize) return false;
    u32 offset = 0;
    for (int i = 0; i < 9; i++) offset += (lo >> i) & 1;
    const u32 mtx = (lo & 1) ? (vtx[0] & 0x3F) : w.pos_mtx;
    const u32 desc = (lo >> 9) & 3;
    const u8* p = nullptr;
    if (desc == 1) {
        p = vtx + offset;
    } else if (desc >= 2) {
        const u32 index = desc == 2 ? u32(vtx[offset]) : u32(be16(vtx + offset));
        p = host(g.array_base[0] + index * g.array_stride[0], comps * csize);
    }
    if (!p) return false;
    float pos[3] = {0, 0, 0};
    for (u32 i = 0; i < comps; i++) pos[i] = wide_component(p + i * csize, type, frac);
    const u32 base = mtx * 4;
    if (base + 12 > 256) return false;
    float view[3];
    for (u32 r = 0; r < 3; r++) {
        const u32* m = w.xf + base + r * 4;
        view[r] = bits_f(m[0]) * pos[0] + bits_f(m[1]) * pos[1] + bits_f(m[2]) * pos[2] + bits_f(m[3]);
    }
    float raw[6];
    for (int i = 0; i < 6; i++) raw[i] = bits_f(w.proj[i]);
    if (w.proj[6] == GX_ORTHOGRAPHIC) {
        clip[0] = raw[0] * view[0] + raw[1];
        clip[1] = raw[2] * view[1] + raw[3];
        clip[2] = 1.0f;
    } else {
        clip[0] = raw[0] * view[0] + raw[1] * view[2];
        clip[1] = raw[2] * view[1] + raw[3] * view[2];
        clip[2] = -view[2];
    }
    return true;
}

bool wide_fullscreen_quad(const u8* vertices, u32 count, u32 vertex, u32 fmt, bool quads)
{
    // A batch of quads (the opening cinematic's blur draws its layers this way) can
    // cover the screen together. Only untextured or EFB-copy draws qualify: a batch
    // of sprites is ordinary 2D.
    const bool batch = quads && count > 4 && count % 4 == 0 && count <= 64;
    if (count != 4 && count != 6 && !batch) return false;
    if (batch && !wide_surface_candidate()) return false;
    xd::wide::Point corners[64];
    for (u32 v = 0; v < count; v++) {
        float clip[3];
        if (!wide_clip(vertices + v * vertex, fmt, clip)) return false;
        if (!std::isfinite(clip[0]) || !std::isfinite(clip[1]) || std::abs(clip[2]) < 0.0001f) return false;
        corners[v] = {clip[0] / clip[2], clip[1] / clip[2]};
    }
    const std::span<const xd::wide::Point> points(corners, count);
    return batch ? xd::wide::fullscreen_quads(points) : xd::wide::fullscreen_corners(points);
}

constexpr float kRetailZ = 16777216.0f, kAuroraZ = 16777215.0f;

// Emits a viewport block given in the retail encoding (see the XF load in command()).
void wide_emit_viewport(const float v[6])
{
    const float zfar = std::clamp(v[5] / kRetailZ, 0.0f, 1.0f);
    const float znear = std::clamp((v[5] - v[2]) / kRetailZ, 0.0f, 1.0f);
    const float out[6] = {v[0], v[1], (zfar - znear) * kAuroraZ, v[3] - 2.0f, v[4] - 2.0f, zfar * kAuroraZ};
    put8(GX_LOAD_XF_REG), put16(5), put16(0x101A);
    for (float f : out) put32(f_bits(f));
    std::memcpy(g.wide.sent_vp, v, sizeof(g.wide.sent_vp));
}

void wide_emit_projection(const u32 p[7])
{
    put8(GX_LOAD_XF_REG), put16(6), put16(0x1020);
    for (int i = 0; i < 7; i++) put32(p[i]);
    std::memcpy(g.wide.sent_proj, p, sizeof(g.wide.sent_proj));
}

void wide_emit_scissor(const u32 s[2])
{
    for (int i = 0; i < 2; i++) {
        if (s[i] == g.wide.sent_scissor[i]) continue;
        put8(GX_LOAD_BP_REG), put32(0xFEFFFFFFu);  // never merge with a pending guest mask
        put8(GX_LOAD_BP_REG), put32(s[i]);
        g.wide.sent_scissor[i] = s[i];
    }
}

// The scissor box offset as Aurora decodes the bridge's re-encoded BP 0x59.
s32 wide_scissor_offset_x()
{
    const u32 hx = (0u - (g.bp[0x59] & 0x3FF)) & 0x3FF;
    return s32(u32(hx) << 23) >> 22;
}

// Maps a draw's scissor through the centre compression. A full-width scissor
// becomes the original 4:3 screen, so 4:3 content the game drew past the screen
// edge (menu bars that run off-screen) stays hidden as it was on a 4:3 display.
// The sides in `attached` belong to a panel that runs to the screen edge: a scissor that
// reaches the 4:3 edge there keeps reaching the screen edge.
// `shift` moves the result sideways, in fractions of half the screen.
bool wide_compress_scissor(u32 s[2], int attached = 0, float shift = 0.0f)
{
    const s32 offset = wide_scissor_offset_x();
    s32 left = s32((s[0] >> 12) & 0x7FF) + offset, right = s32((s[1] >> 12) & 0x7FF) + offset + 1;
    left = std::max(left, 0);
    right = std::min(right, 640);
    s32 l = s32(std::floor(compress_x(float(left)) + shift * kLogicalCentre)),
        r = s32(std::ceil(compress_x(float(right)) + shift * kLogicalCentre));
    if ((attached & 1) && left == 0) l = 0;
    if ((attached & 2) && right == 640) r = 640;
    const u32 lf = u32(std::clamp(l - offset, 0, 0x7FF)), rt = u32(std::clamp(r - 1 - offset, 0, 0x7FF));
    s[0] = (s[0] & ~(0x7FFu << 12)) | (lf << 12);
    s[1] = (s[1] & ~(0x7FFu << 12)) | (rt << 12);
    return true;
}

// Off-screen passes may use all 528 lines of the retail EFB: XD draws shadow textures in
// a 512x512 viewport. Aurora's logical framebuffer ends at line 480, which would cut off
// the bottom of the texture, including the empty border that stops a shadow from
// smearing across the ground when the texture is clamped. Such a pass is squeezed
// vertically into the 480 lines, and efb_copy() reads the squeezed rectangle back at the
// texture's full size.
void wide_fit_tall(float vp[6], u32 s[2])
{
    Wide& w = g.wide;
    if (!w.have_vp) return;
    const float height = -2.0f * w.vp[1], top = w.vp[4] - 342.0f - height / 2.0f, extent = top + height;
    if (top < -1.0f || extent < float(kEfbLines) + 1.0f || extent > 1024.0f) return;
    const float f = float(kEfbLines) / extent;
    vp[1] *= f;
    vp[4] = 342.0f + (vp[4] - 342.0f) * f;
    const u32 hy = (0u - ((g.bp[0x59] >> 10) & 0x3FF)) & 0x3FF;
    const s32 offset = s32(hy << 23) >> 22;
    const s32 first = std::max(s32(s[0] & 0x7FF) + offset, 0), end = s32(s[1] & 0x7FF) + offset + 1;
    // Round inwards, so a border the scissor protects stays empty.
    const s32 t = s32(std::ceil(float(first) * f)), b = s32(std::floor(float(end) * f));
    s[0] = (s[0] & ~0x7FFu) | u32(std::clamp(t - offset, 0, 0x7FF));
    s[1] = (s[1] & ~0x7FFu) | u32(std::clamp(b - 1 - offset, 0, 0x7FF));
    w.tall_extent = std::max(w.tall_extent, extent);
}

// XDR_WIDE_TRACE=N logs the classification of every draw in frame N.
u32 wide_trace_frame()
{
    static const u32 frame = [] {
        const char* v = std::getenv("XDR_WIDE_TRACE");
        return v ? u32(std::strtoul(v, nullptr, 10)) : ~0u;
    }();
    return frame;
}

void wide_trace(const char* kind, u32 fmt, const u8* vertices, u32 count, u32 vertex)
{
    const Wide& w = g.wide;
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (u32 v = 0; v < count; v++) {
        float clip[3];
        if (!wide_clip(vertices + v * vertex, fmt, clip) || std::abs(clip[2]) < 1e-6f) continue;
        for (int i = 0; i < 2; i++) {
            lo[i] = std::min(lo[i], clip[i] / clip[2]);
            hi[i] = std::max(hi[i], clip[i] / clip[2]);
        }
    }
    std::fprintf(stderr,
                 "[xd-wide] f%u %-10s %s p=[%g %g %g %g %g %g] vp=[%g %g c%g,%g] comps %d n %u tex %d ndc x[%.2f,%.2f] "
                 "y[%.2f,%.2f] sc x[%d,%d] #%llu\n",
                 g.frame, kind, w.proj[6] == GX_ORTHOGRAPHIC ? "ortho" : "persp", double(bits_f(w.proj[0])),
                 double(bits_f(w.proj[1])), double(bits_f(w.proj[2])), double(bits_f(w.proj[3])),
                 double(bits_f(w.proj[4])), double(bits_f(w.proj[5])), double(2 * w.vp[0]), double(-2 * w.vp[1]),
                 double(w.vp[3] - 342), double(w.vp[4] - 342), (g.vat[0][fmt] & 1) ? 3 : 2, count,
                 int(!wide_surface_candidate()), double(lo[0]), double(hi[0]), double(lo[1]), double(hi[1]),
                 int((g.bp[0x20] >> 12) & 0x7FF) - 342, int((g.bp[0x21] >> 12) & 0x7FF) - 342,
                 (unsigned long long)w.draws);
}

// XDR_WIDE_AUDIT=1 logs each kind of draw that was kept 4:3 although it reaches both
// sides or both ends of the original screen: a screen effect the full-surface rule
// missed shows as a 4:3 box.
// Orthographic lines or one quad running from the left to the right screen edge.
bool wide_full_width_band(const u8* vertices, u32 count, u32 vertex, u32 fmt, u32 primitive)
{
    if (primitive != GX_LINES && count != 4) return false;
    std::vector<xd::wide::Point> points(count);
    for (u32 v = 0; v < count; v++) {
        float clip[3];
        if (!wide_clip(vertices + v * vertex, fmt, clip) || std::abs(clip[2]) < 0.0001f) return false;
        points[v] = {clip[0] / clip[2], clip[1] / clip[2]};
    }
    return xd::wide::full_width_band(points);
}

// The normalized screen bounds of a single quad.
struct Bounds {
    float left = 2.0f, right = -2.0f, bottom = 2.0f, top = -2.0f;
};
bool wide_quad_bounds(const u8* vertices, u32 count, u32 vertex, u32 fmt, u32 primitive, Bounds& out)
{
    if (primitive != GX_QUADS || count != 4) return false;
    for (u32 v = 0; v < 4; v++) {
        float clip[3];
        if (!wide_clip(vertices + v * vertex, fmt, clip) || std::abs(clip[2]) < 0.0001f) return false;
        const float x = clip[0] / clip[2], y = clip[1] / clip[2];
        out.left = std::min(out.left, x), out.right = std::max(out.right, x);
        out.bottom = std::min(out.bottom, y), out.top = std::max(out.top, y);
    }
    return true;
}

// The Pokemon Storage backdrop is a pattern in mirrored halves, each from one screen edge to
// just past the centre and over half the screen high. No half covers the screen on its own,
// but together they do, so each keeps the full width.
bool wide_backdrop_half(const Bounds& q)
{
    const bool left = std::abs(q.left + 1.0f) < 0.01f && q.right > 0.02f && q.right < 0.12f;
    const bool right = std::abs(q.right - 1.0f) < 0.01f && q.left < -0.02f && q.left > -0.12f;
    return (left || right) && q.top - q.bottom > 1.1f;
}

// XD draws the picture of a TV in a room as a small 2D quad in the top left corner, and
// copies it to the TV's texture. The quad moves with the 4:3 screen, so the copy must too.
void wide_record_corner(const Bounds& q)
{
    if (std::abs(q.left + 1.0f) > 0.004f || std::abs(q.top - 1.0f) > 0.004f) return;
    if (q.right > 0.0f || q.bottom < 0.0f || g.wide.remapped.size() > 64) return;
    g.wide.remapped.push_back({0.0f, 0.0f, (q.right - q.left) * kLogicalCentre, (q.top - q.bottom) * 240.0f});
}

void wide_put_component(u8* p, float value, u32 type, u32 frac)
{
    if (type == 4) {
        const u32 bits = f_bits(value);
        for (int b = 0; b < 4; b++) p[b] = u8(bits >> (24 - 8 * b));
        return;
    }
    static constexpr s32 kLow[4] = {0, -128, 0, -32768}, kHigh[4] = {255, 127, 65535, 32767};
    const s32 raw = std::clamp(s32(std::lround(std::ldexp(value, int(frac)))), kLow[type], kHigh[type]);
    if (type >= 2) *p++ = u8(raw >> 8);
    *p = u8(raw);
}

// Battle-start effects stretch over the wide screen, except pictures of an object (the Poke
// Balls): those are redrawn narrower around their own centre, so they keep their shape. In a
// batch only the squares are such pictures; its other quads are the trails between them.
void wide_keep_shapes(const u8* vertices, u32 count, u32 vertex, u32 fmt, u32 primitive)
{
    Wide& w = g.wide;
    const u32 a = g.vat[0][fmt], type = (a >> 1) & 7, frac = (a >> 4) & 31;
    const bool single = count == 4 && (primitive == GX_QUADS || primitive == GX_TRIANGLESTRIP);
    if (!single && (primitive != GX_QUADS || count % 4 != 0)) return;
    if (((g.vcd_lo >> 9) & 3) != 1 || type != 4 || wide_surface_candidate()) return;  // direct float positions
    u32 offset = 0;
    for (int i = 0; i < 9; i++) offset += (g.vcd_lo >> i) & 1;
    std::vector<u8> out = {u8(primitive | fmt), u8(count >> 8), u8(count)};
    out.insert(out.end(), vertices, vertices + count * vertex);
    bool changed = false;
    for (u32 q = 0; q < count; q += 4) {
        float x[4], y[4], cx = 0.0f, cy = 0.0f, lo = 1e9f, hi = -1e9f;
        u8* at = out.data() + 3 + q * vertex + offset;
        for (u32 v = 0; v < 4; v++) {
            x[v] = wide_component(at + v * vertex, type, frac), y[v] = wide_component(at + v * vertex + 4, type, frac);
            cx += x[v] / 4.0f, cy += y[v] / 4.0f;
            lo = std::min(lo, x[v]), hi = std::max(hi, x[v]);
        }
        if (!(hi - lo < 480.0f)) continue;
        // A square: every corner equally far from the centre, and the two shorter distances
        // between any three corners equal.
        float far = 0.0f, near = 1e9f, side[3] = {};
        for (u32 v = 0; v < 4; v++) {
            const float d = std::hypot(x[v] - cx, y[v] - cy);
            far = std::max(far, d), near = std::min(near, d);
        }
        for (u32 v = 0; v < 3; v++) side[v] = std::hypot(x[v] - x[(v + 1) % 3], y[v] - y[(v + 1) % 3]);
        std::sort(side, side + 3);
        const bool square = far - near < 0.02f * far && side[1] - side[0] < 0.02f * side[1];
        if (!single && !square) continue;
        for (u32 v = 0; v < 4; v++) wide_put_component(at + v * vertex, cx + (x[v] - cx) * w.scale, type, frac);
        changed = true;
    }
    if (changed) w.extension = std::move(out);
}

// 2D that XD attaches to the 4:3 screen edge (the save screen's name and time panels, the
// main menu's button bar) would end in mid-air on a wide screen. Such a quad is redrawn as
// two: the panel up to a few pixels short of its edge, and a strip that repeats the column
// there up to the real edge. The last pixels are left out because their texels can be the
// panel's transparent border. Returns the attached edges (bit 0 left, bit 1 right).
int wide_extend_panel(const u8* vertices, u32 count, u32 vertex, u32 fmt, u32 primitive)
{
    Wide& w = g.wide;
    if (primitive != GX_QUADS || count != 4) return 0;
    struct Field {
        u32 offset, comps, type, frac;
    };
    const u32 a = g.vat[0][fmt];
    Field pos{0, (a & 1) ? 3u : 2u, (a >> 1) & 7, (a >> 4) & 31}, tex{0, 0, 0, 0};
    if (((g.vcd_lo >> 9) & 3) != 1 || (pos.type != 3 && pos.type != 4)) return 0;  // direct s16 or float
    for (int i = 0; i < 9; i++) pos.offset += (g.vcd_lo >> i) & 1;
    if (g.vcd_hi) {
        if (g.vcd_hi != 1) return 0;  // one direct texture coordinate, the vertex's last field
        tex = {0, ((a >> 21) & 1) ? 2u : 1u, (a >> 22) & 7, (a >> 25) & 31};
        if (tex.type > 4) return 0;
        tex.offset = vertex - tex.comps * component_size(tex.type);
    }
    xd::wide::Point points[4];
    for (u32 v = 0; v < 4; v++) {
        float clip[3];
        if (!wide_clip(vertices + v * vertex, fmt, clip) || std::abs(clip[2]) < 0.0001f) return 0;
        points[v] = {clip[0] / clip[2], clip[1] / clip[2]};
    }
    const int attached = xd::wide::attached_edges(points);
    if (!attached) return 0;
    const float middle = (std::min({points[0].x, points[1].x, points[2].x}) +
                          std::max({points[0].x, points[1].x, points[2].x})) / 2.0f;
    u32 across[4];  // the vertex at the same height on the panel's other side
    for (u32 v = 0; v < 4; v++) {
        across[v] = v;
        for (u32 o = 0; o < 4; o++)
            if ((points[o].x > middle) != (points[v].x > middle) && std::abs(points[o].y - points[v].y) < 0.003f)
                across[v] = o;
        if (across[v] == v) return 0;
    }
    const float width = 2.0f * std::abs(points[0].x - middle), target = 1.01f / w.scale;
    const float inset = -std::min(3.0f / kLogicalCentre / width, 0.25f);
    // Appends vertex `v` moved outward by the given multiples of the panel's width.
    const auto put = [&](std::vector<u8>& out, u32 v, float by_pos, float by_tex) {
        const u8 *from = vertices + v * vertex, *other = vertices + across[v] * vertex;
        const size_t at = out.size();
        out.insert(out.end(), from, from + vertex);
        const auto move = [&](const Field& f, float by) {
            const u32 size = f.comps ? component_size(f.type) : 0;
            for (u32 c = 0; c < f.comps && by != 0.0f; c++) {
                const u32 o = f.offset + c * size;
                const float p = wide_component(from + o, f.type, f.frac), q = wide_component(other + o, f.type, f.frac);
                if (p != q) wide_put_component(out.data() + at + o, p + (p - q) * by, f.type, f.frac);
            }
        };
        move(pos, by_pos);
        move(tex, by_tex);
    };
    const u8 header[3] = {u8(GX_QUADS | fmt), 0, 4};
    const auto side_of = [&](u32 v) { return points[v].x > middle ? 1 : 0; };
    float reach[2];  // how far each side's strip goes, in panel widths; 0 when not needed
    for (int side = 0; side < 2; side++) {
        const float edge = side ? middle + width / 2.0f : width / 2.0f - middle;
        reach[side] = (attached & (1 << side)) && edge < target ? (target - edge) / width : 0.0f;
    }
    w.extension.assign(header, header + 3);
    for (u32 v = 0; v < 4; v++) {
        const float by = reach[side_of(v)] > 0.0f ? inset : 0.0f;
        put(w.extension, v, by, by);
    }
    for (int side = 0; side < 2; side++) {
        if (reach[side] <= 0.0f) continue;
        w.extension.insert(w.extension.end(), header, header + 3);
        for (u32 v = 0; v < 4; v++) {
            const bool outer = side_of(v) == side;
            put(w.extension, outer ? v : across[v], outer ? reach[side] : inset, inset);
        }
    }
    return attached;
}

// The sides on which a 2D draw may pass the 4:3 edge: those of the panel it reaches the edge
// with, or of an attached panel drawn before it that it lies on (text on a sliding menu).
int wide_panel_sides(const u8* vertices, u32 count, u32 vertex, u32 fmt, u32 primitive)
{
    Wide& w = g.wide;
    const int attached = wide_extend_panel(vertices, count, vertex, fmt, primitive);
    if (!attached && w.panels.empty()) return 0;
    Bounds b;
    for (u32 v = 0; v < count; v++) {
        float clip[3];
        if (!wide_clip(vertices + v * vertex, fmt, clip) || std::abs(clip[2]) < 0.0001f) return attached;
        const float x = clip[0] / clip[2], y = clip[1] / clip[2];
        b.left = std::min(b.left, x), b.right = std::max(b.right, x);
        b.bottom = std::min(b.bottom, y), b.top = std::max(b.top, y);
    }
    if (attached) {
        if (w.panels.size() < 64) w.panels.push_back({attached, b.left, b.right, b.bottom, b.top});
        return attached;
    }
    int sides = 0;
    const float middle = (b.bottom + b.top) / 2.0f;
    for (const auto& p : w.panels) {
        if (middle < p.bottom || middle > p.top) continue;
        if ((p.sides & 1) && b.left < -1.0f && b.right <= p.right + 0.01f) sides |= 1;
        if ((p.sides & 2) && b.right > 1.0f && b.left >= p.left - 0.01f) sides |= 2;
    }
    return sides;
}

void wide_audit(const char* kind, u32 fmt, const u8* vertices, u32 count, u32 vertex, u32 primitive)
{
    static const bool on = std::getenv("XDR_WIDE_AUDIT") != nullptr;
    if (!on) return;
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (u32 v = 0; v < count; v++) {
        float clip[3];
        if (!wide_clip(vertices + v * vertex, fmt, clip) || std::abs(clip[2]) < 1e-6f) continue;
        for (int i = 0; i < 2; i++) {
            lo[i] = std::min(lo[i], clip[i] / clip[2]);
            hi[i] = std::max(hi[i], clip[i] / clip[2]);
        }
    }
    if (lo[0] > -0.95f && hi[0] < 0.95f) return;
    if (hi[0] < -0.95f || lo[0] > 0.95f || hi[1] < -1.0f || lo[1] > 1.0f) return;
    static std::unordered_map<std::string, u32> seen;
    char key[256];
    const u32 order = g.bp[0x28];
    std::snprintf(key, sizeof(key), "%s prim %02x n %u surface %d tex0 %08x blend %06x x[%.1f,%.1f] y[%.1f,%.1f]", kind,
                  primitive, count, int(wide_surface_candidate()),
                  (order >> 6) & 1 ? (g.tex[order & 7].image3 & 0xFFFFFF) << 5 : 0u, g.bp[0x41] & 0xFFFFFFu, double(lo[0]),
                  double(hi[0]), double(lo[1]), double(hi[1]));
    if (seen.size() < 20000 && seen[key]++ == 0) std::fprintf(stderr, "[xd-audit] f%u %s\n", g.frame, key);
}

// Classifies one draw and makes Aurora's projection, viewport and scissor match.
// Width in logical units that an orthographic projection maps to NDC [-1, 1].
float raw_width_ortho(const u32 p[7])
{
    const float x = bits_f(p[0]);
    return x != 0.0f ? 2.0f / std::abs(x) : 0.0f;
}

// XDR_WIDE_ORTHO=0 leaves screen-space orthographic 2D stretched (for comparison).
bool wide_ortho_ui()
{
    static const bool on = [] {
        const char* v = std::getenv("XDR_WIDE_ORTHO");
        return !v || std::strcmp(v, "0") != 0;
    }();
    return on;
}

// Grows a partial viewport to the framebuffer pixels that Aurora copies for it. Copy
// rectangles are whole logical units rounded out to whole pixels; at window sizes where
// the viewport's own edges fall between pixels, the copy would take in an undrawn edge.
void wide_snap_viewport(float vp[6])
{
    const Wide& w = g.wide;
    const float width = 2.0f * vp[0], height = -2.0f * vp[1];
    if (!w.have_vp || width <= 0.0f || height <= 0.0f || (width >= 600.0f && height >= 440.0f)) return;
    const auto snap = [](float lo, float hi, float pixels, float& half, float& centre) {
        const float first = std::floor(std::floor(lo + kEdge) * pixels) / pixels;
        const float last = std::ceil(std::ceil(hi - kEdge) * pixels) / pixels;
        half = (last - first) / 2.0f;
        centre = 342.0f + (first + last) / 2.0f;
    };
    const float cx = vp[3] - 342.0f, cy = vp[4] - 342.0f;
    float half_y = 0.0f;
    snap(cx - vp[0], cx + vp[0], w.pixels_x, vp[0], vp[3]);
    snap(cy - height / 2.0f, cy + height / 2.0f, w.pixels_y, half_y, vp[4]);
    vp[1] = -half_y;
}

// Squeezes a partial viewport toward the centre and records it for wide_copy_source().
void wide_compress_viewport(float (&vp)[6])
{
    Wide& w = g.wide;
    const float width = 2.0f * w.vp[0], height = -2.0f * w.vp[1];
    vp[0] *= w.scale;
    vp[3] = 342.0f + compress_x(vp[3] - 342.0f);
    w.vp_remaps++;
    w.remapped.push_back({w.vp[3] - 342.0f - w.vp[0], w.vp[4] - 342.0f - height / 2.0f, width, height});
}

void wide_prepare(u32 fmt, const u8* vertices, u32 count, u32 vertex, u32 primitive)
{
    const bool quads = primitive == GX_QUADS;
    const char* kind = "unchanged";
    int attached = 0;
    g.wide.extension.clear();
    Wide& w = g.wide;
    w.draws++;
    u32 proj[7];
    float vp[6];
    std::memcpy(proj, w.proj, sizeof(proj));
    std::memcpy(vp, w.vp, sizeof(vp));
    u32 scissor[2] = {(0x20u << 24) | g.bp[0x20], (0x21u << 24) | g.bp[0x21]};
    if (w.scale < 1.0f && w.have_proj) {
        if (proj[6] == GX_ORTHOGRAPHIC) {
            // XD's screen-space 2D (title logo, warnings, company logos, copyright) is
            // orthographic over the logical 640-wide screen in a full-width viewport.
            // It stays 4:3 in the centre like the sprite UI. Full-surface quads (fades,
            // copy passes, backdrops) keep covering the screen, partial viewports are
            // remapped like the perspective ones, and other extents are unchanged.
            const float width = raw_width_ortho(proj);
            const float vp_width = 2.0f * vp[0], vp_centre = vp[3] - 342.0f;
            const bool full_width = !w.have_vp || (vp_width >= 600.0f && std::abs(vp_centre - kLogicalCentre) < 16.0f);
            if (wide_ortho_ui() && full_width && width > 600.0f && width < 700.0f) {
                const bool effect = std::abs(bits_f(proj[4]) - XDR_EFFECT_DEPTH_SCALE) < 1e-7f;
                const bool movie = std::abs(bits_f(proj[4]) - XDR_MOVIE_DEPTH_SCALE) < 1e-7f;
                if (effect) wide_keep_shapes(vertices, count, vertex, fmt, primitive);
                if (effect ||
                    (!movie && (wide_fullscreen_quad(vertices, count, vertex, fmt, quads) ||
                                wide_full_width_band(vertices, count, vertex, fmt, primitive)))) {
                    w.full_ortho++;
                    kind = effect ? "effect" : "full-ortho";
                } else {
                    Bounds quad;
                    if (!movie && wide_quad_bounds(vertices, count, vertex, fmt, primitive, quad)) wide_record_corner(quad);
                    proj[0] = f_bits(bits_f(proj[0]) * w.scale);
                    proj[1] = f_bits(bits_f(proj[1]) * w.scale);
                    w.ortho_ui++;
                    if (std::abs(bits_f(proj[4]) - XDR_FLARE_DEPTH_SCALE) < 1e-7f) {
                        kind = "flare";
                    } else if (movie) {
                        kind = "movie";
                        if (wide_compress_scissor(scissor)) w.scissor_remaps++;
                    } else {
                        kind = "ortho-ui";
                        attached = wide_panel_sides(vertices, count, vertex, fmt, primitive);
                        if (wide_compress_scissor(scissor, attached)) w.scissor_remaps++;
                    }
                }
            } else if (!full_width) {
                // The backdrop of a shadow texture shares its viewport with the models, and
                // the copy clears only what the remapped viewport covers. Left where it was,
                // the backdrop stays in the framebuffer beside it and shows in the scene.
                wide_compress_viewport(vp);
                kind = "ortho-vp";
                if (wide_compress_scissor(scissor)) w.scissor_remaps++;
            } else {
                w.ortho++;
                kind = "ortho";
            }
        } else {
            float raw[6];
            for (int i = 0; i < 6; i++) raw[i] = bits_f(proj[i]);
            const int comps = (g.vat[0][fmt] & 1) ? 3 : 2;
            // The host's battle display hook shifts the sprite camera to move a panel outwards.
            const float shift = xd::wide::perspective_ui_shift(std::span<const float, 6>(raw, 6), comps);
            const bool ui = shift != 0.0f || xd::wide::perspective_ui_projection(std::span<const float, 6>(raw, 6), comps);
            const float vp_width = 2.0f * vp[0], vp_centre = vp[3] - 342.0f;
            const bool full_width = !w.have_vp || (vp_width >= 600.0f && std::abs(vp_centre - kLogicalCentre) < 16.0f);
            bool keep43 = false;
            Bounds quad;
            if (wide_surface_candidate() && wide_fullscreen_quad(vertices, count, vertex, fmt, quads)) {
                (ui ? w.full_ui : w.full_world)++;
                kind = ui ? "full-ui" : "full-world";
            } else if (full_width && ui && shift == 0.0f &&
                       wide_quad_bounds(vertices, count, vertex, fmt, primitive, quad) && wide_backdrop_half(quad)) {
                w.full_ui++;
                kind = "full-half";
            } else if (full_width) {
                proj[0] = f_bits(raw[0] * w.scale);
                proj[1] = f_bits(raw[1] * w.scale);
                if (ui) {
                    w.ui++;
                    keep43 = true;
                    kind = shift != 0.0f ? "ui-edge" : "ui";
                    if (shift == 0.0f) attached = wide_panel_sides(vertices, count, vertex, fmt, primitive);
                    else attached = 3;  // a full-width scissor reaches both screen edges
                } else {
                    w.world++;
                    kind = "world";
                    if (!w.logged_first) {
                        w.logged_first = true;
                        std::fprintf(stderr,
                                     "[xd-wide] frame %u: first widened perspective (aspect %.3f) to %.3f, x scale "
                                     "%.4f\n",
                                     g.frame, double(raw[2] / raw[0]), double(raw[2] / (raw[0] * w.scale)),
                                     double(w.scale));
                    }
                }
            } else {
                wide_compress_viewport(vp);
                keep43 = true;
                kind = ui ? "ui-vp" : "viewport";
            }
            if (keep43 && wide_compress_scissor(scissor, attached, -shift * w.scale)) w.scissor_remaps++;
        }
    }
    if (std::strcmp(kind, "ui") == 0 || std::strcmp(kind, "ortho-ui") == 0)
        wide_audit(kind, fmt, vertices, count, vertex, primitive);
    wide_fit_tall(vp, scissor);
    wide_snap_viewport(vp);
    if (g.frame == wide_trace_frame()) wide_trace(kind, fmt, vertices, count, vertex);
    if (std::memcmp(proj, w.sent_proj, sizeof(proj)) != 0) wide_emit_projection(proj);
    if (w.have_vp && std::memcmp(vp, w.sent_vp, sizeof(vp)) != 0) wide_emit_viewport(vp);
    wide_emit_scissor(scissor);
}

// An EFB copy of a viewport that was drawn remapped copies the remapped rectangle.
void wide_copy_source(s32& left, s32 top, s32& width, s32 height)
{
    Wide& w = g.wide;
    for (const auto& r : w.remapped) {
        if (std::abs(r.left - float(left)) <= 2 && std::abs(r.top - float(top)) <= 2 &&
            std::abs(r.width - float(width)) <= 2 && std::abs(r.height - float(height)) <= 2) {
            const s32 l = s32(std::floor(compress_x(float(left)) + kEdge));
            const s32 r2 = s32(std::ceil(compress_x(float(left + width)) - kEdge));
            left = l;
            width = std::max(1, r2 - l);
            w.copy_remaps++;
            break;
        }
    }
    w.remapped.clear();
}

// ---- Commands -----------------------------------------------------------------------

void load_bp(u32 value)
{
    const u32 reg = value >> 24;
    if (reg == 0xFE) {
        g.bp_mask = value & 0xFFFFFF;
        put8(GX_LOAD_BP_REG), put32(value);
        return;
    }
    const u32 merged = (g.bp[reg] & ~g.bp_mask) | (value & g.bp_mask & 0xFFFFFF);
    g.bp_mask = 0xFFFFFF;
    g.bp[reg] = merged;
    const u32 full = (reg << 24) | merged;
    if (reg >= 0x80 && reg <= 0xBF) {
        const u32 idx = reg - 0x80, kind = (idx & 0x1F) / 4, map = (idx & 3) + (idx >= 0x20 ? 4 : 0);
        Texture& t = g.tex[map];
        switch (kind) {
        case 0: t.mode0 = merged; break;
        case 1: t.mode1 = merged; break;
        case 2: t.image0 = merged; break;
        case 5: t.image3 = merged; break;
        case 6: t.tlut = merged; break;
        default: break;
        }
        t.dirty = true;
        if (kind == 6) return;  // TMEM palette offsets are resolved by the bridge
        put8(GX_LOAD_BP_REG), put32(full);
        return;
    }
    switch (reg) {
    case 0x65: {  // palette load into TMEM
        // Bits 10-20 count 32-byte TMEM lines of 16 entries (GXTlutSize: 0x10 is
        // a 256-entry C8 palette), not entries minus one.
        const u32 tmem = merged & 0x3FF;
        const u32 lines = std::min((merged >> 10) & 0x7FFu, 0x400u);
        g.tlut_at[tmem] = {(g.bp[0x64] & 0x1FFFFF) << 5, u16(lines * 16)};
        for (auto& t : g.tex) t.dirty = true;
        return;
    }
    case 0x52:
        efb_copy(full);
        return;
    case 0x4F:
    case 0x50:
        static const bool debug_clear = std::getenv("XDR_DEBUG_CLEAR") != nullptr;
        if (debug_clear) {  // diagnostic: clear to opaque red
            put8(GX_LOAD_BP_REG), put32(reg == 0x4F ? 0x4F00FFFFu : 0x50000000u);
            return;
        }
        put8(GX_LOAD_BP_REG), put32(full);
        return;
    case 0x59: {
        // Retail stores the scissor box offset as (offset + 342) / 2 and the
        // hardware subtracts twice that from the scissor box; Aurora adds twice
        // the signed field. Negate it, or every scissor lands 684 pixels away.
        const u32 hx = (0u - (merged & 0x3FF)) & 0x3FF;
        const u32 hy = (0u - ((merged >> 10) & 0x3FF)) & 0x3FF;
        put8(GX_LOAD_BP_REG), put32(0xFEFFFFFFu);
        put8(GX_LOAD_BP_REG), put32((reg << 24) | (merged & ~0xFFFFFu) | hx | (hy << 10));
        return;
    }
    case 0x20:
    case 0x21:
        // Aurora may hold a remapped scissor: write the guest's value whole.
        put8(GX_LOAD_BP_REG), put32(0xFEFFFFFFu);
        g.wide.sent_scissor[reg - 0x20] = full;
        put8(GX_LOAD_BP_REG), put32(full);
        return;
    default:
        put8(GX_LOAD_BP_REG), put32(full);
        return;
    }
}

void draw(const u8* bytes, u32 size)
{
    const u32 fmt = bytes[0] & 7;
    u32 count = be16(bytes + 1);
    const Layout& l = layout(fmt);
    const std::vector<Attribute>& attributes = l.attributes;
    const u32 vertex = l.vertex;
    if (3 + count * vertex != size) {
        std::fprintf(stderr, "[xdr] draw size mismatch (%u vs %u); skipped\n", size, 3 + count * vertex);
        return;
    }
    auto index = [&](const Attribute& at, u32 v, u32 k) {
        const u8* p = bytes + 3 + v * vertex + at.offset + k * at.index_size;
        return at.index_size == 1 ? u32(*p) : u32(be16(p));
    };
    // The vertex loader skips a vertex whose position index is all ones (0xFF or
    // 0xFFFF); the primitive is built from the remaining vertices.
    static std::vector<u8> kept;
    kept.clear();
    if (!attributes.empty() && attributes[0].array == 0) {
        const Attribute& pos = attributes[0];
        const u32 skip = pos.index_size == 1 ? 0xFFu : 0xFFFFu;
        u32 skipped = 0;
        for (u32 v = 0; v < count; v++) skipped += index(pos, v, 0) == skip;
        if (skipped) {
            kept.assign(bytes, bytes + 3);
            for (u32 v = 0; v < count; v++)
                if (index(pos, v, 0) != skip)
                    kept.insert(kept.end(), bytes + 3 + v * vertex, bytes + 3 + (v + 1) * vertex);
            const u32 left = count - skipped;
            kept[1] = u8(left >> 8);
            kept[2] = u8(left);
            g.skipped_vertices += skipped;
            if (left == 0) return;
            bytes = kept.data();
            size = u32(kept.size());
            count = left;
        }
    }
    for (const Attribute& at : attributes) {
        const u32 max = max_index(bytes + 3, count, vertex, at);
        ensure_array(at.array, max * std::max(1u, g.array_stride[at.array]) + at.element);
    }
    static const u32 skip_vat = [] {
        const char* v = std::getenv("XDR_SKIP_VAT");
        return v ? u32(std::atoi(v)) : ~0u;
    }();
    if (skip_vat == fmt) return;
    emit_textures();
    wide_prepare(fmt, bytes + 3, count, vertex, bytes[0] & 0xF8);
    if (g.wide.extension.empty()) g.out.insert(g.out.end(), bytes, bytes + size);
    else g.out.insert(g.out.end(), g.wide.extension.begin(), g.wide.extension.end());
    flush();
    g.stats.draws++;
}

// XDR_TRACE=N logs every command of frame N.
u32 trace_frame()
{
    static u32 frame = [] {
        const char* v = std::getenv("XDR_TRACE");
        return v ? u32(std::strtoul(v, nullptr, 10)) : ~0u;
    }();
    return frame;
}

void trace(const u8* bytes, u32 size)
{
    if (g.frame != trace_frame()) return;
    std::fprintf(stderr, "[xdr] f%u:", g.frame);
    for (u32 i = 0; i < size && i < 40; i++) std::fprintf(stderr, " %02x", bytes[i]);
    std::fprintf(stderr, size > 40 ? " ... (%u bytes)\n" : "\n", size);
}

void command(const u8* bytes, u32 size)
{
    g.stats.commands++;
    trace(bytes, size);
    const u8 op = bytes[0];
    if (op >= 0x80 && op < 0xC0) return draw(bytes, size);
    switch (op) {
    case 0x08: {
        const u8 reg = bytes[1];
        const u32 value = be32(bytes + 2);
        switch (reg & 0xF0) {
        case 0x50: if (g.vcd_lo != value) g.vcd_lo = value, invalidate_layouts(); break;
        case 0x60: if (g.vcd_hi != value) g.vcd_hi = value, invalidate_layouts(); break;
        case 0x70: if (g.vat[0][reg & 7] != value) g.vat[0][reg & 7] = value, invalidate_layouts(reg & 7); break;
        case 0x80: if (g.vat[1][reg & 7] != value) g.vat[1][reg & 7] = value, invalidate_layouts(reg & 7); break;
        case 0x90: if (g.vat[2][reg & 7] != value) g.vat[2][reg & 7] = value, invalidate_layouts(reg & 7); break;
        case 0xA0:
            g.array_base[reg & 15] = value;
            g.emitted_size[reg & 15] = 0;
            return;  // replaced by GX_AURORA_LOAD_ARRAYBASE at the next use
        case 0xB0: g.array_stride[reg & 15] = value & 0xFF; break;
        case 0x30: if (reg == 0x30) g.wide.pos_mtx = value & 0x3F; break;  // MATINDEX_A
        default: break;
        }
        g.out.insert(g.out.end(), bytes, bytes + size);
        return;
    }
    case 0x10: {
        wide_xf(bytes, size);
        // Retail GX encodes the viewport with a 342 pixel origin and a 2^24 Z
        // scale; Aurora decodes it with 340 and 2^24-1, which puts the far plane
        // past 1.0 and makes WebGPU reject every draw. Re-encode it in Aurora's
        // convention so the decoded rectangle and depth range match retail.
        const u32 addr = be16(bytes + 3), count = be16(bytes + 1) + 1;
        if (addr <= 0x101A && addr + count >= 0x1020 && size >= 5 + count * 4) {
            static std::vector<u8> patched;
            patched.assign(bytes, bytes + size);
            u8* vp = patched.data() + 5 + (0x101A - addr) * 4;
            auto get = [&](int i) { u32 v = be32(vp + i * 4); float f; std::memcpy(&f, &v, 4); return f; };
            auto set = [&](int i, float f) {
                u32 v; std::memcpy(&v, &f, 4);
                vp[i * 4] = u8(v >> 24); vp[i * 4 + 1] = u8(v >> 16);
                vp[i * 4 + 2] = u8(v >> 8); vp[i * 4 + 3] = u8(v);
            };
            constexpr float kRetail = 16777216.0f, kAurora = 16777215.0f;
            const float sz = get(2), oz = get(5);
            float zfar = std::clamp(oz / kRetail, 0.0f, 1.0f);
            float znear = std::clamp((oz - sz) / kRetail, 0.0f, 1.0f);
            set(2, (zfar - znear) * kAurora);
            set(5, zfar * kAurora);
            set(3, get(3) - 2.0f);
            set(4, get(4) - 2.0f);
            g.out.insert(g.out.end(), patched.begin(), patched.end());
            return;
        }
        g.out.insert(g.out.end(), bytes, bytes + size);
        return;
    }
    case 0x48:
        g.out.insert(g.out.end(), bytes, bytes + size);
        return;
    case 0x20: case 0x28: case 0x30: case 0x38: {  // indexed XF loads from arrays 12-15
        const u32 array = 12 + (op - 0x20) / 8;
        const u32 index = be16(bytes + 1), words = (be16(bytes + 3) >> 12) + 1;
        ensure_array(array, index * std::max(1u, g.array_stride[array]) + words * 4);
        if (array == 12) wide_xf_indexed(bytes);
        g.out.insert(g.out.end(), bytes, bytes + size);
        return;
    }
    case 0x61:
        load_bp(be32(bytes + 1));
        return;
    default:
        return;  // NOP, CALL_DL (expanded by the port), metrics
    }
}

void log_callback(AuroraLogLevel level, const char* module, const char* message, unsigned int)
{
    static const char* kLevel[] = {"debug", "info", "warning", "error", "fatal"};
    std::fprintf(stderr, "[aurora %s] %s: %s\n", kLevel[std::min<int>(level, 4)], module, message);
    if (level == LOG_FATAL) std::abort();
}

// Dolphin-style keyboard defaults for port 1; controllers use Aurora's
// gamepad defaults. Players can rebind both through Aurora's profiles.
void default_keyboard_bindings()
{
    using aurora::binding::Binding;
    using aurora::binding::PhysicalInput;
    const auto& c = aurora::pad::controls();
    std::vector<Binding> list;
    auto key = [&](SDL_Scancode code, aurora::binding::ControlId target, float scale = 1.f) {
        Binding b;
        b.input = PhysicalInput{.control = PhysicalInput::Key{code}};
        b.target = target;
        b.scale = scale;
        list.push_back(std::move(b));
    };
    key(SDL_SCANCODE_X, c.a);
    key(SDL_SCANCODE_Z, c.b);
    key(SDL_SCANCODE_C, c.x);
    key(SDL_SCANCODE_S, c.y);
    key(SDL_SCANCODE_D, c.z);
    key(SDL_SCANCODE_RETURN, c.start);
    key(SDL_SCANCODE_Q, c.l);
    key(SDL_SCANCODE_Q, c.triggerL);
    key(SDL_SCANCODE_W, c.r);
    key(SDL_SCANCODE_W, c.triggerR);
    key(SDL_SCANCODE_T, c.up);
    key(SDL_SCANCODE_G, c.down);
    key(SDL_SCANCODE_F, c.left);
    key(SDL_SCANCODE_H, c.right);
    key(SDL_SCANCODE_UP, c.leftY);
    key(SDL_SCANCODE_DOWN, c.leftY, -1.f);
    key(SDL_SCANCODE_LEFT, c.leftX, -1.f);
    key(SDL_SCANCODE_RIGHT, c.leftX);
    key(SDL_SCANCODE_I, c.rightY);
    key(SDL_SCANCODE_K, c.rightY, -1.f);
    key(SDL_SCANCODE_J, c.rightX, -1.f);
    key(SDL_SCANCODE_L, c.rightX);
    aurora::pad::set_default_keyboard_bindings(0, std::move(list));
}

} // namespace

namespace {

// A window larger than the desktop (1920x1080 on a scaled display, say) would open with
// its title bar off the screen: shrink it to fit and centre it.
void fit_window(SDL_Window* window)
{
    SDL_Rect area;
    int w = 0, h = 0, x = 0, y = 0, top = 0, left = 0, bottom = 0, right = 0;
    if (!window || !SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window), &area)) return;
    SDL_GetWindowSize(window, &w, &h);
    SDL_GetWindowBordersSize(window, &top, &left, &bottom, &right);
    const int room_w = area.w - left - right, room_h = area.h - top - bottom;
    if (w <= 0 || h <= 0 || room_w <= 0 || room_h <= 0 || (w <= room_w && h <= room_h)) return;
    const double f = std::min(double(room_w) / w, double(room_h) / h);
    w = int(w * f), h = int(h * f);
    x = area.x + left + (room_w - w) / 2, y = area.y + top + (room_h - h) / 2;
    SDL_SetWindowSize(window, w, h);
    SDL_SetWindowPosition(window, x, y);
    std::fprintf(stderr, "[xdr] window fitted to the desktop: %dx%d\n", w, h);
}

} // namespace

XDR_EXPORT int xdr_init(const XdrConfig* config)
{
    if (!config || config->api_version != XDR_API_VERSION) return 1;
    g.memory = config->memory;
    g.memory_size = config->memory_size;
    AuroraConfig cfg{};
    cfg.appName = config->app_name ? config->app_name : "Pokemon XD";
    cfg.userPath = config->user_path;
    // Shader caches stay in the profile. XD_CACHE_DIR shares one set between test profiles.
    const char* cache = std::getenv("XD_CACHE_DIR");
    cfg.cachePath = cache && *cache ? cache : config->user_path;
    cfg.desiredBackend = BACKEND_AUTO;
    cfg.vsync = config->vsync != 0;
    cfg.startFullscreen = config->fullscreen != 0;
    cfg.allowCpuAdapter = true;
    cfg.windowWidth = config->window_width ? config->window_width : 1280;
    cfg.windowHeight = config->window_height ? config->window_height : 960;
    cfg.msaa = config->msaa ? config->msaa : 1;
    cfg.maxTextureAnisotropy = uint16_t(config->anisotropy ? config->anisotropy : 16);
    cfg.logCallback = log_callback;
    cfg.logLevel = LOG_INFO;
    cfg.gxProcessingMode = GX_PROCESSING_INLINE;
    cfg.mem1Size = 0;
    cfg.mem2Size = 0;
    if (config->headless) {
        cfg.surface.type = AURORA_SURFACE_HEADLESS;
        cfg.surface.width = config->window_width ? config->window_width : 640;
        cfg.surface.height = config->window_height ? config->window_height : 480;
    }
    const AuroraInfo info = aurora_initialize(0, nullptr, &cfg);
    if (!config->headless && !config->fullscreen) fit_window(info.window);
    if (config->internal_scale > 0) VISetFrameBufferScale(config->internal_scale);
    // Widescreen (preview): the content framebuffer takes the window aspect and
    // logical 640x480 viewports scale to it. Off keeps the 4:3 image pillarboxed.
    AuroraSetViewportPolicy(config->widescreen ? AURORA_VIEWPORT_STRETCH : AURORA_VIEWPORT_FIT);
    g.widescreen = config->widescreen != 0;
    g.async_shaders = config->async_shaders != 0;
    g.volume = float(std::min(config->volume, 100u)) / 100.0f;
    g.audio_enabled = !config->headless;
    if (const char* audio = std::getenv("XD_AUDIO")) g.audio_enabled = std::strcmp(audio, "0") != 0;
    PADInit();
    default_keyboard_bindings();
    g.readback = AuroraReadbackCreateStream();
    g.in_frame = aurora_begin_frame();
    AuroraSetDrawsBlocking(!g.async_shaders);
    return 0;
}

XDR_EXPORT void xdr_command(const uint8_t* bytes, uint32_t size) { command(bytes, size); }

XDR_EXPORT int xdr_poll(void)
{
    const AuroraEvent* event = aurora_update();
    while (event && event->type != AURORA_NONE) {
        if (event->type == AURORA_EXIT) g.quit = true;
        ++event;
    }
    return g.quit ? 0 : 1;
}

XDR_EXPORT void xdr_pad(XdrPad out[4])
{
    PADStatus status[PAD_CHANMAX]{};
    PADRead(status);
    for (int i = 0; i < 4; i++) {
        const PADStatus& s = status[i];
        out[i] = {s.button, s.stickX, s.stickY, s.substickX, s.substickY,
                  s.triggerLeft, s.triggerRight, s.analogA, s.analogB, s.err};
    }
}

XDR_EXPORT int32_t xdr_thp_decode(const uint8_t* frame, uint8_t* y, uint8_t* u, uint8_t* v)
{
    return THPVideoDecode(frame, y, u, v, nullptr);
}

// The DSP's 32 kHz stereo output. Playback is kept about 100 ms behind the game:
// when the device falls behind (or the game runs fast) old audio is dropped
// instead of letting latency grow.
XDR_EXPORT void xdr_audio(const int16_t* lr, uint32_t frames)
{
    if (!g.audio_enabled) return;
    if (!g.audio) {
        // Headphones may be plugged in later: keep trying, and report the first failure.
        const u64 now = SDL_GetTicks();
        if (now < g.audio_retry_at) return;
        const bool first = g.audio_retry_at == 0;
        g.audio_retry_at = now + 2000;
        if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            if (first) std::fprintf(stderr, "[xdr] audio: %s\n", SDL_GetError());
            return;
        }
        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 32000};
        g.audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!g.audio) {
            if (first) std::fprintf(stderr, "[xdr] audio: no output device (%s)\n", SDL_GetError());
            return;
        }
        SDL_SetAudioStreamGain(g.audio, g.volume);
        SDL_ResumeAudioStreamDevice(g.audio);
    }
    constexpr int kMaxQueued = 32000 * 4 / 5;  // 200 ms of stereo s16
    if (SDL_GetAudioStreamQueued(g.audio) > kMaxQueued) SDL_ClearAudioStream(g.audio);
    SDL_PutAudioStreamData(g.audio, lr, int(frames * 4));
}

XDR_EXPORT void xdr_capture(const char* path)
{
    g.capture_path = path ? path : "";
    g.capture_issued = false;
}

XDR_EXPORT float xdr_wide_scale(void) { return g.wide.scale; }

XDR_EXPORT void xdr_stats(XdrStats* out)
{
    if (out) *out = g.stats;
    if (const AuroraStats* a = aurora_get_stats())
        std::fprintf(stderr,
                     "[xdr] aurora: %u pipelines queued, %u created, %u draw calls (%u merged), last frame %u B "
                     "vertices, %u B uniforms, %u B storage, %u B texture uploads; %llu skipped vertices\n",
                     a->queuedPipelines, a->createdPipelines, a->drawCallCount, a->mergedDrawCallCount, a->lastVertSize,
                     a->lastUniformSize, a->lastStorageSize, a->lastTextureUploadSize,
                     (unsigned long long)g.skipped_vertices);
}

XDR_EXPORT void xdr_shutdown(void)
{
    flush();
    if (g.audio) SDL_DestroyAudioStream(g.audio);
    g.audio = nullptr;
    if (g.in_frame) aurora_end_frame();
    g.in_frame = false;
    AuroraReadbackDestroyStream(g.readback);
    g.readback = 0;
    aurora_shutdown();
}
