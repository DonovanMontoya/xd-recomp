// Host side of the xdlower self-test: checks lowered guest code against the
// retail PowerPC data model. Run with: python3 scripts/port_guest.py selftest
#include "port/guest_runtime.h"

#include <cstdio>
#include <cstring>

extern "C" {
extern uint32_t xdg_g_record;
extern uint32_t xdg_g_table;
uint32_t xdg_guest_record_size(void);
int xdg_guest_call_op(int, int, int);
int xdg_guest_sum_pointers(void);
int xdg_guest_text_length(void);
int xdg_guest_varargs(void);
int xdg_guest_byval(void);
int xdg_guest_stack(void);
uint32_t xdg_guest_pointer_roundtrip(void);
void xdg_guest_set_bits(uint32_t, uint32_t);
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

    uint32_t sp = xd_guest_sp;
    CHECK(sp == ((base + arena - (4u << 20)) & ~15u));  // every call restored the stack

    if (failures) return 1;
    std::printf("guest lowering self-test: ok\n");
    return 0;
}
