// Host side of the xdlower self-test: checks lowered guest code against the
// retail PowerPC data model. Run with: python3 scripts/port_guest.py selftest
#include "port/guest_runtime.h"
#include "xd_hooks.h"  // generated from tests/guest/hooks_selftest.txt

#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
extern uint32_t xdg_g_record;
extern uint32_t xdg_g_table;
uint32_t XD_GUEST_ABI xdg_guest_record_size(void);
int XD_GUEST_ABI xdg_guest_call_op(int, int, int);
int XD_GUEST_ABI xdg_guest_sum_pointers(void);
int XD_GUEST_ABI xdg_guest_text_length(void);
int XD_GUEST_ABI xdg_guest_varargs(void);
int XD_GUEST_ABI xdg_guest_byval(void);
int XD_GUEST_ABI xdg_guest_stack(void);
uint32_t XD_GUEST_ABI xdg_guest_pointer_roundtrip(void);
void XD_GUEST_ABI xdg_guest_set_bits(uint32_t, uint32_t);
extern uint32_t xdg_g_volatile;
uint32_t XD_GUEST_ABI xdg_guest_hardware(void);
void XD_GUEST_ABI xdg_guest_set_fixed(uint32_t);
int XD_GUEST_ABI xdg_guest_alloca(int);
int XD_GUEST_ABI xdg_guest_kr(void);
int XD_GUEST_ABI xdg_guest_inline(void);
int XD_GUEST_ABI xdg_guest_ctor_order(void);
void XD_GUEST_ABI xdg_guest_fifo_plain(void);
uint32_t XD_GUEST_ABI xdg_guest_dma_alignment(void);
int XD_GUEST_ABI xdg_guest_use_inlines(int);
uint32_t XD_GUEST_ABI xdg_guest_f2u8(float);
uint32_t XD_GUEST_ABI xdg_guest_f2u16(float);
int XD_GUEST_ABI xdg_guest_f2s16(float);
int XD_GUEST_ABI xdg_guest_f2s32(float);
uint32_t XD_GUEST_ABI xdg_guest_f2u32(float);
float XD_GUEST_ABI xdg_guest_muladd(float, float, float);
int XD_GUEST_ABI xdg_guest_sdiv(int, int);
int XD_GUEST_ABI xdg_guest_srem(int, int);
uint32_t XD_GUEST_ABI xdg_guest_udiv(uint32_t, uint32_t);
uint32_t XD_GUEST_ABI xdg_guest_urem(uint32_t, uint32_t);
long long XD_GUEST_ABI xdg_guest_sdiv64(long long, long long);

// Hook manifest (lower_cases3.c).
extern uint32_t xdg_hook_counter;
int XD_GUEST_ABI XDH_sel_wrap_ORIG(int);
int XD_GUEST_ABI XDH_sel_static_ORIG(int);
extern uint32_t XDH_sel_export;
int XD_GUEST_ABI xdg_hook_intra(int);
int XD_GUEST_ABI xdg_hook_via_pointer(int);
uint32_t XD_GUEST_ABI xdg_hook_address(void);
int XD_GUEST_ABI xdg_hook_cross(int);
int XD_GUEST_ABI xdg_hook_static_caller(int);
int XD_GUEST_ABI xdg_hook_redirect_outer(int);
int XD_GUEST_ABI xdg_hook_source_direct(void);
int XD_GUEST_ABI xdg_hook_read_hidden(void);
}

static int wrap_hits, static_hits, redirect_hits;
extern "C" int XD_GUEST_ABI XDH_sel_wrap(int x)
{
    wrap_hits++;
    return XDH_sel_wrap_ORIG(x) + 1;
}
extern "C" int XD_GUEST_ABI XDH_sel_static(int x)
{
    static_hits++;
    return XDH_sel_static_ORIG(x) * 10;
}
extern "C" int XD_GUEST_ABI XDH_sel_redirect(void)
{
    redirect_hits++;
    return 1000;
}

struct Access {
    uint32_t address, value;
    int bytes;
    bool write;
};
static std::vector<Access> accesses;

static uint32_t mmio_read(uint32_t address, int bytes)
{
    accesses.push_back({address, 0, bytes, false});
    return address == 0xCC003014u ? 0x100u : 0u;
}

static void mmio_write(uint32_t address, uint32_t value, int bytes)
{
    accesses.push_back({address, value, bytes, true});
}

static int failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

int main()
{
    // 16 MiB arena; static data in the top 4 MiB, guest stack just below it.
    const uint32_t arena = 16u << 20, base = 0x80000000u;
    if (xd_guest_start(arena, base + arena - (4u << 20), 4u << 20, base + arena - (4u << 20)) != 0) {
        std::fprintf(stderr, "guest runtime failed to start\n");
        return 1;
    }
    // MEM1's uncached mirror aliases the cached view, in both directions.
    xd_guest_write32(0xC0001000u, 0x12345678u);
    CHECK(xd_guest_read32(0x80001000u) == 0x12345678u);
    xd_guest_write32(0x80001004u, 0x9abcdef0u);
    CHECK(xd_guest_read32(0xC0001004u) == 0x9abcdef0u);
    xd_guest_run_ctors();
    xd_mmio_set_handlers(mmio_read, mmio_write);

    // Static data keeps the PowerPC layout and byte order.
    const uint8_t expected[32] = {
        0x11, 0, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,   // a, pad, b, c
        0x3f, 0xc0, 0, 0, 0, 0, 0, 0,                   // f = 1.5f, pad
        0x40, 0x02, 0, 0, 0, 0, 0, 0,                   // d = 2.25
        0, 0, 0, 0,                                     // self (checked below)
        0xb1, 0, 0, 0,                                  // high:3 = 5, low:5 = 17, MSB first
    };
    CHECK(xdg_guest_record_size() == 32);
    const uint8_t* record = xd_guest_host(xdg_g_record);
    CHECK(std::memcmp(record, expected, 24) == 0);
    CHECK(xd_guest_read32(xdg_g_record + 24) == xdg_g_record);
    CHECK(std::memcmp(record + 28, expected + 28, 4) == 0);

    CHECK(xdg_guest_call_op(0, 3, 4) == 7);
    CHECK(xdg_guest_call_op(1, 3, 4) == 12);
    CHECK(xdg_guest_sum_pointers() == 6);
    CHECK(xdg_guest_text_length() == 5);
    CHECK(xdg_guest_varargs() == 36);
    CHECK(xdg_guest_byval() == 106001);
    CHECK(xdg_guest_stack() == 60069);
    CHECK(xdg_guest_pointer_roundtrip() == xdg_g_table + 8);

    xdg_guest_set_bits(2, 9);
    CHECK(record[28] == ((2u << 5) | 9u));

    // Hardware registers: volatile and non-volatile accesses reach the handlers
    // in program order with their width; other volatile data stays in memory.
    CHECK(xdg_guest_hardware() == 0x101u);
    CHECK(accesses.size() == 4);
    if (accesses.size() == 4) {
        CHECK(accesses[0].write && accesses[0].address == 0xCC00100Au && accesses[0].value == 0x1234 &&
              accesses[0].bytes == 2);
        CHECK(accesses[1].write && accesses[1].address == 0xCC008000u && accesses[1].value == 0x61 &&
              accesses[1].bytes == 1);
        CHECK(accesses[2].write && accesses[2].address == 0xCC008000u && accesses[2].value == 0x45000002u &&
              accesses[2].bytes == 4);
        CHECK(!accesses[3].write && accesses[3].address == 0xCC003014u && accesses[3].bytes == 4);
    }
    accesses.clear();
    xdg_guest_fifo_plain();
    CHECK(accesses.size() == 4);
    if (accesses.size() == 4) {
        const uint32_t values[4] = {1, 2, 0x11223344u, 5};
        const int widths[4] = {2, 2, 4, 1};
        for (int i = 0; i < 4; i++)
            CHECK(accesses[i].write && accesses[i].address == 0xCC008000u && accesses[i].value == values[i] &&
                  accesses[i].bytes == widths[i]);
    }
    const uint8_t volatile_bytes[4] = {0xA1, 0xB2, 0xC3, 0xD4};
    CHECK(std::memcmp(xd_guest_host(xdg_g_volatile), volatile_bytes, 4) == 0);

    xdg_guest_set_fixed(0xDEADBEEFu);
    CHECK(xd_guest_read32(0x80000034u) == 0xDEADBEEFu);

    CHECK(xdg_guest_alloca(10) == 55);

    // Narrow float conversions keep the low bits of a signed word conversion.
    CHECK(xdg_guest_f2u8(200.9f) == 200);
    CHECK(xdg_guest_f2u8(-1.0f) == 255);
    CHECK(xdg_guest_f2u8(300.0f) == 44);
    CHECK(xdg_guest_f2u16(-2.0f) == 65534);
    CHECK(xdg_guest_f2s16(40000.0f) == -25536);
    CHECK(xdg_guest_f2s32(-7.9f) == -7);
    CHECK(xdg_guest_f2u32(4000000000.0f) == 4000000000u);
#if defined(__aarch64__)
    // Out of range as on the console (x86-64 hosts differ here).
    CHECK(xdg_guest_f2s32(3e9f) == INT32_MAX);
    CHECK(xdg_guest_f2s32(__builtin_nanf("")) == INT32_MIN);
    CHECK(xdg_guest_f2u8(3e9f) == 255);
    CHECK(xdg_guest_f2u32(-1.0f) == 0);
    CHECK(xdg_guest_f2u32(5e9f) == 0xFFFFFFFFu);
    CHECK(xdg_guest_f2u32(__builtin_nanf("")) == 0xFFFFFFFFu);
#endif
    // (1 + 2^-12)^2 - (1 + 2^-11) is 0 with two roundings and 2^-24 when fused.
    CHECK(xdg_guest_muladd(1.000244140625f, 1.000244140625f, -1.00048828125f) == 0.0f);

    // Integer division follows divw/divwu instead of trapping.
    CHECK(xdg_guest_sdiv(-7, 2) == -3);
    CHECK(xdg_guest_srem(-7, 2) == -1);
    CHECK(xdg_guest_sdiv(7, 0) == 0);
    CHECK(xdg_guest_sdiv(-7, 0) == -1);
    CHECK(xdg_guest_srem(7, 0) == 7);
    CHECK(xdg_guest_srem(-7, 0) == -7);
    CHECK(xdg_guest_sdiv(INT32_MIN, -1) == -1);
    CHECK(xdg_guest_srem(INT32_MIN, -1) == INT32_MAX);  // INT32_MIN - (-1 * -1), wrapping
    CHECK(xdg_guest_udiv(0xFFFFFFFFu, 2) == 0x7FFFFFFFu);
    CHECK(xdg_guest_udiv(7, 0) == 0);
    CHECK(xdg_guest_urem(7, 0) == 7);
    CHECK(xdg_guest_urem(0xFFFFFFFFu, 10) == 5);
    CHECK(xdg_guest_sdiv64(-9, 2) == -4);
    CHECK(xdg_guest_kr() == 120608);  // 12 * 10000 + 6 * 100 + 8
    CHECK(xdg_guest_inline() == 1012);
    CHECK(xdg_guest_use_inlines(2) == 10);
    CHECK(xdg_guest_ctor_order() == 12);  // .ctors entries ran once, in order
    CHECK(xdg_guest_dma_alignment() == 0);  // static objects of 32+ bytes are 32-byte aligned

    // Hooks: intra-unit, function-pointer and cross-unit uses of a wrapped function
    // reach the host wrapper, and the original still runs once per call.
    CHECK(xdg_hook_intra(2) == 22);  // (2 * 10 + 1) + 1
    CHECK(xdg_hook_via_pointer(3) == 31);
    CHECK(xdg_hook_address() == xd_fn_token(reinterpret_cast<void*>(&XDH_sel_wrap)));
    CHECK(xdg_hook_cross(4) == 43);
    CHECK(wrap_hits == 3);
    CHECK(xd_guest_read32(xdg_hook_counter) == 3);
    // A static wrap: (1 + 5) * 10, then the caller's * 2; the original ran once.
    CHECK(xdg_hook_static_caller(1) == 120);
    CHECK(static_hits == 1);
    CHECK(xd_guest_read32(xdg_hook_counter) == 103);
    // A redirect inside a caller that -O2 inlined: only that call is redirected.
    CHECK(xdg_hook_redirect_outer(1) == 3003);
    CHECK(xdg_hook_source_direct() == 7);
    CHECK(redirect_hits == 1);
    // An exported static: the host reads and writes it through its address holder.
    CHECK(xd_guest_read32(XDH_sel_export) == 42);
    xd_guest_write32(XDH_sel_export, 43);
    CHECK(xdg_hook_read_hidden() == 43);

    uint32_t sp = xd_guest_sp;
    CHECK(sp == ((base + arena - (4u << 20)) & ~15u));  // every call restored the stack

    if (failures) return 1;
    std::printf("guest lowering self-test: ok\n");
    return 0;
}
