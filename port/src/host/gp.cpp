// Graphics hardware front end. The decomp's own GX library runs as guest
// code, and XD writes the write-gather pipe directly and redirects it into
// per-layer memory FIFOs, so the port emulates the hardware the SDK talks to
// instead of replacing the GX API:
//
//   PI   write-gather pipe (0xCC008000): 32-byte bursts into guest memory at
//        the PI FIFO write pointer, wrapping between base and top (bit 26).
//   CP   GP FIFO registers, read enable, CPU/GP link and breakpoint. The GP
//        consumes the FIFO synchronously whenever its write pointer moves.
//   GP   command front end: BP/CP/XF loads, indexed loads, draws (sized from
//        VCD/VAT), and display-list calls from guest memory.
//   PE   draw-sync tokens and draw done, raised as OS interrupts 18/19.
//
// Decoded commands go to gp_sink (rendering backend); the headless build only
// counts them.
#include "host.hpp"

#include <cstdio>
#include <cstdlib>
#include <set>
#include <vector>

using namespace xdh;

namespace xdh {
void debug_backtrace(const char* what);
}

namespace {

// ---- registers ----------------------------------------------------------------

constexpr u32 kPhysMask = 0x3FFFFFFFu;

struct Pi {
    u32 base = 0, top = 0, wptr = 0;  // physical
    bool wrap = false;
    u8 gather[32];
    u32 fill = 0;
} pi;

struct Cp {
    u16 status = 0;  // reg 0
    u16 enable = 0;  // reg 1
    u16 regs[64] = {};
    u32 base = 0, top = 0, rptr = 0, wptr = 0, bp = 0;
    u32 hi = 0, lo = 0;
    bool bp_hit = false;
} cp;

struct Pe {
    u16 isr = 0;  // reg 5: token/finish enable (bits 0/1) and flags (bits 2/3)
    u16 token = 0;
    u16 regs[64] = {};
} pe;

// CP state the command stream loads (vertex formats).
u32 cp_vcd_lo = 0, cp_vcd_hi = 0;
u32 cp_vat[3][8] = {};

GpStats stats;

// XD_GP_TRACE=<n>: log the first n FIFO register events (development).
long trace_budget()
{
    static long budget = [] {
        const char* v = std::getenv("XD_GP_TRACE");
        return v ? std::atol(v) : 0L;
    }();
    return budget;
}
#define GP_TRACE(...)                                                     \
    do {                                                                  \
        if (trace_budget() > 0 && g_trace_count < trace_budget()) {       \
            g_trace_count++;                                              \
            log("GP trace: " __VA_ARGS__);                                \
        }                                                                 \
    } while (0)
long g_trace_count = 0;

u32 cp_u32(int lo_index) { return u32(cp.regs[lo_index]) | (u32(cp.regs[lo_index + 1]) << 16); }

// ---- GP command processing ---------------------------------------------------------

u32 component_size(u32 format)
{
    switch (format) {
    case 0: case 1: return 1;
    case 2: case 3: return 2;
    case 4: return 4;
    default: return 0;
    }
}

u32 color_size(u32 type)
{
    static const u32 kSize[8] = {2, 3, 4, 2, 3, 4, 0, 0};
    return kSize[type & 7];
}

u32 indexed_size(u32 desc) { return desc == 2 ? 1 : desc == 3 ? 2 : 0; }

u32 vertex_size(u32 vat)
{
    u32 a = cp_vat[0][vat], b = cp_vat[1][vat], c = cp_vat[2][vat];
    u32 lo = cp_vcd_lo, hi = cp_vcd_hi;
    u32 size = 0;
    for (int i = 0; i < 9; i++) size += (lo >> i) & 1;  // position/texture matrix indices
    // Position.
    u32 d = (lo >> 9) & 3;
    if (d == 1)
        size += (((a >> 0) & 1) ? 3 : 2) * component_size((a >> 1) & 7);
    else
        size += indexed_size(d);
    // Normal (N or NBT, optionally three indices).
    d = (lo >> 11) & 3;
    bool nbt = (a >> 9) & 1;
    if (d == 1)
        size += (nbt ? 9 : 3) * component_size((a >> 10) & 7);
    else if (d >= 2)
        size += indexed_size(d) * ((nbt && ((a >> 31) & 1)) ? 3 : 1);
    // Colors.
    for (int i = 0; i < 2; i++) {
        d = (lo >> (13 + 2 * i)) & 3;
        u32 type = (a >> (14 + 4 * i)) & 7;
        size += d == 1 ? color_size(type) : indexed_size(d);
    }
    // Texture coordinates: (elements bit, format) per coordinate.
    const u32 elem[8] = {(a >> 21) & 1, (b >> 0) & 1, (b >> 9) & 1, (b >> 18) & 1,
                         (b >> 27) & 1, (c >> 5) & 1, (c >> 14) & 1, (c >> 23) & 1};
    const u32 fmt[8] = {(a >> 22) & 7, (b >> 1) & 7, (b >> 10) & 7, (b >> 19) & 7,
                        (b >> 28) & 7, (c >> 6) & 7, (c >> 15) & 7, (c >> 24) & 7};
    for (int i = 0; i < 8; i++) {
        d = (hi >> (2 * i)) & 3;
        size += d == 1 ? (elem[i] ? 2 : 1) * component_size(fmt[i]) : indexed_size(d);
    }
    return size;
}

void load_cp(u8 reg, u32 value)
{
    switch (reg & 0xF0) {
    case 0x50: cp_vcd_lo = value; break;
    case 0x60: cp_vcd_hi = value; break;
    case 0x70: cp_vat[0][reg & 7] = value; break;
    case 0x80: cp_vat[1][reg & 7] = value; break;
    case 0x90: cp_vat[2][reg & 7] = value; break;
    default: break;
    }
}

void raise_pe_finish()
{
    pe.isr |= 1u << 3;
    if (pe.isr & (1u << 1)) os_raise_interrupt(19);
}

void raise_pe_token(u16 token)
{
    GP_TRACE("token %04x", token);
    pe.token = token;
    pe.isr |= 1u << 2;
    if (pe.isr & (1u << 0)) os_raise_interrupt(18);
}

void load_bp(u32 value)
{
    u32 reg = value >> 24;
    stats.bp_writes++;
    switch (reg) {
    case 0x45:
        if (value & 2) raise_pe_finish();
        break;
    case 0x47:
        pe.token = u16(value);
        break;
    case 0x48:
        raise_pe_token(u16(value));
        break;
    case 0x52:
        stats.efb_copies++;
        if (value & (1u << 14)) stats.xfb_copies++;
        break;
    default:
        break;
    }
}

class Reader {
public:
    virtual ~Reader() = default;
    virtual u32 available() const = 0;
    virtual u8 peek(u32 offset) const = 0;
    virtual void advance(u32 bytes) = 0;
    virtual u32 position() const = 0;
    // The next `size` bytes when they are contiguous in guest memory, else nullptr.
    virtual const u8* span(u32 size) const = 0;
    u32 peek32(u32 off) const
    {
        return (u32(peek(off)) << 24) | (u32(peek(off + 1)) << 16) | (u32(peek(off + 2)) << 8) | peek(off + 3);
    }
    u16 peek16(u32 off) const { return u16((peek(off) << 8) | peek(off + 1)); }
};

// A linear guest-memory buffer (display lists).
class LinearReader final : public Reader {
public:
    LinearReader(u32 address, u32 size) : at(address), end(address + size) {}
    u32 available() const override { return end - at; }
    u8 peek(u32 offset) const override { return rd8(at + offset); }
    void advance(u32 bytes) override { at += bytes; }
    u32 position() const override { return at; }
    const u8* span(u32) const override { return host(at); }

private:
    u32 at, end;
};

// The GP FIFO ring between the CP read and write pointers.
class FifoReader final : public Reader {
public:
    u32 available() const override
    {
        if (cp.wptr >= cp.rptr) return cp.wptr - cp.rptr;
        return (end() - cp.rptr) + (cp.wptr - cp.base);
    }
    u8 peek(u32 offset) const override
    {
        u32 a = cp.rptr + offset;
        if (a >= end()) a = cp.base + (a - end());
        return rd8(0x80000000u | a);
    }
    void advance(u32 bytes) override
    {
        cp.rptr += bytes;
        if (cp.rptr >= end()) cp.rptr = cp.base + (cp.rptr - end());
    }
    u32 position() const override { return cp.rptr; }
    const u8* span(u32 size) const override
    {
        return cp.rptr + size <= end() ? host(0x80000000u | cp.rptr) : nullptr;
    }
    static u32 end() { return (cp.top + 31) & ~31u; }
};

// Recent commands, for diagnosing command-stream desyncs.
struct HistoryEntry {
    u32 at, size, vcd_lo, vcd_hi;
    u8 op, dl;
};
HistoryEntry g_history[32];
u32 g_history_next = 0;

void dump_history(const Reader& r)
{
    for (u32 i = 0; i < 32; i++) {
        const HistoryEntry& h = g_history[(g_history_next + i) % 32];
        if (!h.size) continue;
        std::fprintf(stderr, "[xd]   %s %08x op %02x size %u vcd %08x/%08x vat0 %08x %08x %08x:", h.dl ? "DL  " : "FIFO",
                     h.at, h.op, h.size, h.vcd_lo, h.vcd_hi, cp_vat[0][h.op & 7], cp_vat[1][h.op & 7],
                     cp_vat[2][h.op & 7]);
        for (u32 k = 0; k < h.size + 8 && k < 72; k++) std::fprintf(stderr, " %02x", rd8(0x80000000u | (h.at + k)));
        std::fputc('\n', stderr);
    }
    std::fprintf(stderr, "[xd]   now at %08x:", r.position());
    for (u32 k = 0; k < 48 && k < r.available(); k++) std::fprintf(stderr, " %02x", r.peek(k));
    std::fputc('\n', stderr);
}

// Returns the size of the command at the reader, or 0 when it is incomplete.
u32 command_size(const Reader& r)
{
    u32 avail = r.available();
    if (avail < 1) return 0;
    u8 op = r.peek(0);
    u32 size;
    switch (op) {
    case 0x00: case 0x44: case 0x48: size = 1; break;
    case 0x08: size = 6; break;
    case 0x10:
        if (avail < 5) return 0;
        size = 5 + (((r.peek32(1) >> 16) & 0xF) + 1) * 4;
        break;
    case 0x20: case 0x28: case 0x30: case 0x38: size = 5; break;
    case 0x40: size = 9; break;
    case 0x61: size = 5; break;
    default:
        if (op >= 0x80 && op < 0xC0) {
            if (avail < 3) return 0;
            size = 3 + u32(r.peek16(1)) * vertex_size(op & 7);
        } else {
            stats.unknown_opcodes++;
            static std::set<u32> seen;
            if (seen.insert(op).second) {
                log("GP: unknown opcode 0x%02x (skipped); recent commands:", op);
                if (seen.size() <= 2) dump_history(r);
            }
            size = 1;
        }
        break;
    }
    return size <= avail ? size : 0;
}

void run_commands(Reader& r, bool in_display_list);

void execute(const Reader& r, u32 size, bool in_display_list)
{
    u8 op = r.peek(0);
    stats.commands++;
    if (op != 0x00 && op != 0x40 && render_active()) {
        if (const u8* direct = r.span(size)) {
            render_command(direct, size);
        } else {  // wraps around the end of the FIFO ring
            static std::vector<u8> bytes;
            bytes.resize(size);
            for (u32 i = 0; i < size; i++) bytes[i] = r.peek(i);
            render_command(bytes.data(), size);
        }
    }
    switch (op) {
    case 0x08:
        load_cp(r.peek(1), r.peek32(2));
        break;
    case 0x10:
        stats.xf_loads++;
        break;
    case 0x40:
        if (in_display_list) {
            log("GP: nested display-list call ignored");
            break;
        }
        {
            u32 address = 0x80000000u | (r.peek32(1) & kPhysMask);
            u32 bytes = r.peek32(5);
            stats.display_lists++;
            LinearReader dl(address, bytes);
            run_commands(dl, true);
        }
        break;
    case 0x61:
        load_bp(r.peek32(1));
        break;
    default:
        if (op >= 0x80 && op < 0xC0) {
            stats.draws++;
            stats.vertices += r.peek16(1);
        }
        break;
    }
}

void run_commands(Reader& r, bool in_display_list)
{
    for (;;) {
        u32 size = command_size(r);
        if (!size) return;
        g_history[g_history_next++ % 32] = {r.position(), size, cp_vcd_lo, cp_vcd_hi, r.peek(0),
                                            u8(in_display_list)};
        execute(r, size, in_display_list);
        r.advance(size);
    }
}

bool gp_reading = false;

void gp_run()
{
    if (gp_reading) return;
    if (!(cp.enable & 1)) return;
    gp_reading = true;
    ProfileScope prof(kProfGp);
    FifoReader r;
    for (;;) {
        if ((cp.enable & (1u << 5)) && cp.rptr == cp.bp) {
            if (!cp.bp_hit) {
                GP_TRACE("breakpoint at %08x", cp.bp);
                cp.bp_hit = true;
                cp.status |= 1u << 4;
                if (cp.enable & (1u << 1)) os_raise_interrupt(17);
            }
            break;
        }
        u32 size = command_size(r);
        if (!size) break;
        g_history[g_history_next++ % 32] = {r.position(), size, cp_vcd_lo, cp_vcd_hi, r.peek(0), 0};
        execute(r, size, false);
        r.advance(size);
    }
    gp_reading = false;
}

// ---- PI write-gather pipe -------------------------------------------------------------

void pi_burst()
{
    std::memcpy(host(0x80000000u | pi.wptr), pi.gather, 32);
    pi.wptr += 32;
    stats.bursts++;
    if (pi.wptr >= pi.top) {
        pi.wptr = pi.base;
        pi.wrap = true;
    }
    pi.fill = 0;
    if (cp.enable & (1u << 4)) {  // CPU FIFO linked to the GP FIFO
        cp.wptr = pi.wptr;
        gp_run();
    }
}

void pipe_write(u32 value, int bytes)
{
    for (int i = bytes - 1; i >= 0; i--) {
        pi.gather[pi.fill++] = u8(value >> (8 * i));
        if (pi.fill == 32) pi_burst();
    }
}

// ---- register files ----------------------------------------------------------------------

u32 cp_read(u32 index)
{
    switch (index) {
    case 0: return cp.status | 0x0C | (cp.enable & 1 ? 0 : 0x04);  // read and command idle
    case 1: return cp.enable;
    case 24: case 25: {
        FifoReader r;
        u32 count = r.available();
        return index == 24 ? (count & 0xFFFF) : (count >> 16);
    }
    case 26: return cp.wptr & 0xFFFF;
    case 27: return cp.wptr >> 16;
    case 28: return cp.rptr & 0xFFFF;
    case 29: return cp.rptr >> 16;
    default: return index < 64 ? cp.regs[index] : 0;
    }
}

void cp_write(u32 index, u16 value)
{
    if (index < 64) cp.regs[index] = value;
    switch (index) {
    case 1: {
        u16 old = cp.enable;
        GP_TRACE("CP enable %04x -> %04x base %08x top %08x rptr %08x wptr %08x bp %08x", old, value, cp.base, cp.top,
                 cp.rptr, cp.wptr, cp.bp);
        cp.enable = value;
        if (!(value & (1u << 5))) {
            cp.bp_hit = false;
            cp.status &= ~(1u << 4);
        }
        if ((value & 1) && (!(old & 1) || (old & (1u << 5)) != (value & (1u << 5)))) gp_run();
        break;
    }
    case 2:  // clear watermark interrupts
        cp.status &= ~(value & 3);
        break;
    case 16: case 17: cp.base = cp_u32(16) & kPhysMask; break;
    case 18: case 19: cp.top = cp_u32(18) & kPhysMask; break;
    case 20: case 21: cp.hi = cp_u32(20); break;
    case 22: case 23: cp.lo = cp_u32(22); break;
    case 26: case 27: cp.wptr = cp_u32(26) & kPhysMask; break;
    case 28: case 29: cp.rptr = cp_u32(28) & kPhysMask; break;
    case 30: case 31: cp.bp = cp_u32(30) & kPhysMask; break;
    default: break;
    }
}

u32 pe_read(u32 index)
{
    switch (index) {
    case 5: return pe.isr;
    case 7: return pe.token;
    default: return index < 64 ? pe.regs[index] : 0;
    }
}

void pe_write(u32 index, u16 value)
{
    if (index < 64) pe.regs[index] = value;
    if (index == 5) {
        u16 flags = pe.isr & 0x0C & ~(value & 0x0C);  // writing 1 clears a flag
        pe.isr = u16((value & 0x03) | flags);
    }
}

u32 pi_read(u32 index)
{
    switch (index) {
    case 3: return pi.base;
    case 4: return pi.top;
    case 5: return pi.wptr | (pi.wrap ? (1u << 26) : 0);
    default: return 0;
    }
}

void pi_write(u32 index, u32 value)
{
    if (index == 3 && trace_budget() > 0 && g_trace_count < trace_budget() && std::getenv("XD_GP_BT"))
        debug_backtrace("GXSetCPUFifo");
    GP_TRACE("PI reg%u = %08x (wptr %08x)", index, value, pi.wptr);
    switch (index) {
    case 3: pi.base = value & kPhysMask; break;
    case 4: pi.top = value & kPhysMask; break;
    case 5:
        pi.wptr = value & 0x03FFFFE0u;
        pi.wrap = (value >> 26) & 1;
        break;
    default: break;
    }
}

void unknown(const char* what, u32 address, u32 value, int bytes)
{
    static std::set<u32> seen;
    if (seen.insert(address).second) log("unhandled hardware %s %d bytes at 0x%08x (0x%x)", what, bytes, address, value);
}

u32 mmio_read(u32 address, int bytes)
{
    u32 block = address & 0xFFFFF000u, off = address & 0xFFF;
    switch (block) {
    case 0xCC000000u:
        if (bytes == 2) return cp_read(off >> 1);
        if (bytes == 4) return (cp_read(off >> 1) << 16) | cp_read((off >> 1) + 1);
        break;
    case 0xCC001000u:
        if (bytes == 2) return pe_read(off >> 1);
        break;
    case 0xCC003000u:
        if (bytes == 4) return pi_read(off >> 2);
        break;
    default:
        break;
    }
    unknown("read", address, 0, bytes);
    return 0;
}

void mmio_write(u32 address, u32 value, int bytes)
{
    if ((address & ~0x1Fu) == 0xCC008000u) {
        pipe_write(value, bytes);
        return;
    }
    u32 block = address & 0xFFFFF000u, off = address & 0xFFF;
    switch (block) {
    case 0xCC000000u:
        if (bytes == 2) return cp_write(off >> 1, u16(value));
        if (bytes == 4) {
            cp_write(off >> 1, u16(value >> 16));
            cp_write((off >> 1) + 1, u16(value));
            return;
        }
        break;
    case 0xCC001000u:
        if (bytes == 2) return pe_write(off >> 1, u16(value));
        break;
    case 0xCC003000u:
        if (bytes == 4) return pi_write(off >> 2, value);
        break;
    default:
        break;
    }
    unknown("write", address, value, bytes);
}

} // namespace

namespace xdh {

void gx_init_host() { xd_mmio_set_handlers(mmio_read, mmio_write); }
const GpStats& gp_stats() { return stats; }

void gp_debug_dump()
{
    std::fprintf(stderr,
                 "[xd] GP: PI base %08x top %08x wptr %08x wrap %d fill %u | CP enable %04x status %04x base %08x "
                 "top %08x rptr %08x wptr %08x bp %08x | PE isr %04x token %04x | interrupts %d\n",
                 pi.base, pi.top, pi.wptr, int(pi.wrap), pi.fill, cp.enable, cp.status, cp.base, cp.top, cp.rptr,
                 cp.wptr, cp.bp, pe.isr, pe.token, int(interrupts_enabled()));
    auto dump = [](const char* what, u32 at, u32 n) {
        std::fprintf(stderr, "[xd] %s %08x:", what, at);
        for (u32 i = 0; i < n; i++) std::fprintf(stderr, "%s%02x", i % 32 ? " " : "\n    ", rd8(0x80000000u | (at + i)));
        std::fputc('\n', stderr);
    };
    // Fifo objects (and anything else) that name the CPU FIFO base.
    for (u32 at = 0x80003100u; at < 0x81800000u; at += 4)
        if (rd32(at) == (0x80000000u | pi.base))
            std::fprintf(stderr, "[xd] reference to CPU FIFO base at %08x (next words %08x %08x %08x)\n", at,
                         rd32(at + 4), rd32(at + 8), rd32(at + 12));
    if (const char* v = std::getenv("XD_DUMP_LAYERS")) {
        for (u32 node = u32(std::strtoul(v, nullptr, 16)), n = 0; node && n < 12; node = rd32(node), n++)
            std::fprintf(stderr, "[xd] layer %08x next %08x flags %08x name '%s' id %d buf0 %08x buf1 %08x\n", node,
                         rd32(node), rd32(node + 4), guest_string(node + 8, 32).c_str(), s32(rd32(node + 0x28)),
                         rd32(node + 0x1818), rd32(node + 0x18d4));
    }
    dump("GP FIFO base", cp.base, 64);
    dump("CPU FIFO base", pi.base, (pi.wptr - pi.base) < 0x240 ? pi.wptr - pi.base + 32 : 0x240);
}

} // namespace xdh

// The write-gather pipe and its PPC special registers (HID2, WPAR).
XDG u32 xdg_PPCMfhid2() { return 0; }
XDG void xdg_PPCMthid2(u32) {}
XDG u32 xdg_PPCMfwpar() { return 0x0C008000u; }
XDG void xdg_PPCMtwpar(u32) { pi.fill = 0; }  // resets the gather buffer
