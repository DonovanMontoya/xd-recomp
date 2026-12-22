/* Guest code for the xdlower self-test (scripts/port_guest.py selftest).
 * Compiled like decomp code for powerpc-unknown-eabi, lowered, and checked by
 * tests/guest/lower_test.cpp on the host. No headers: decomp builds use their
 * own libc, so neither does this. */

struct Record {
    unsigned char a;
    unsigned short b;
    unsigned int c;
    float f;
    double d;
    void* self;
    unsigned int high : 3;
    unsigned int low : 5;
};

struct Record g_record = { 0x11, 0x2233, 0x44556677u, 1.5f, 2.25, &g_record, 5, 17 };
int g_table[4] = { 1, 2, 3, 4 };
int* g_pointers[2] = { &g_table[1], &g_table[3] };
const char* g_text = "guest";

static int add(int a, int b) { return a + b; }
static int mul(int a, int b) { return a * b; }
int (*g_ops[2])(int, int) = { add, mul };

unsigned int guest_record_size(void) { return sizeof(struct Record); }

int guest_call_op(int which, int a, int b) { return g_ops[which](a, b); }

int guest_sum_pointers(void) { return *g_pointers[0] + *g_pointers[1]; }

int guest_text_length(void)
{
    int n = 0;
    while (g_text[n]) n++;
    return n;
}

/* Alternating int and double arguments through the PowerPC va_list. */
static int sum_varargs(int count, ...)
{
    __builtin_va_list list;
    double total = 0;
    int i;
    __builtin_va_start(list, count);
    for (i = 0; i < count; i++) total += (i & 1) ? __builtin_va_arg(list, double) : __builtin_va_arg(list, int);
    __builtin_va_end(list);
    return (int)total;
}

int guest_varargs(void) { return sum_varargs(4, 10, 2.5, 20, 3.5); }

struct Big {
    int v[5];
};

/* A by-value aggregate is a copy: the callee's change must not reach the caller. */
static int __attribute__((noinline)) byval_sum(struct Big b)
{
    b.v[0] += 100;
    return b.v[0] + b.v[4];
}

int guest_byval(void)
{
    struct Big b = { { 1, 2, 3, 4, 5 } };
    int r = byval_sum(b);
    return r * 1000 + b.v[0];
}

/* Address-taken locals live on the guest stack; recursion keeps them apart. */
static int __attribute__((noinline)) fill(int* out, int n)
{
    int local[4];
    int i;
    if (n == 0) return 0;
    for (i = 0; i < 4; i++) local[i] = n * 10 + i;
    out[0] += local[3];
    return fill(out, n - 1) + local[0];
}

int guest_stack(void)
{
    int acc = 0;
    int r = fill(&acc, 3);
    return r * 1000 + acc;
}

/* Pointers survive a round trip through u32, as the decomp often does. */
unsigned int guest_pointer_roundtrip(void)
{
    unsigned int address = (unsigned int)&g_table[2];
    return *(int*)address == 3 ? address : 0;
}

/* Bitfield writes land in the retail bit positions. */
void guest_set_bits(unsigned int high, unsigned int low)
{
    g_record.high = high;
    g_record.low = low;
}

/* Volatile accesses go through the runtime; hardware registers (0xCC......)
 * reach the MMIO handlers even when the access is not volatile. */
volatile unsigned int g_volatile;

unsigned int guest_hardware(void)
{
    *(volatile unsigned short*)0xCC00100Au = 0x1234;
    *(volatile unsigned char*)0xCC008000u = 0x61;
    *(volatile unsigned int*)0xCC008000u = 0x45000002u;
    g_volatile = 0xA1B2C3D4u;
    return *(unsigned int*)0xCC003014u + (g_volatile == 0xA1B2C3D4u);
}

/* AT_ADDRESS globals resolve to their fixed address. */
extern unsigned int g_fixed __attribute__((section(".xd_fixed.0x80000034")));

void guest_set_fixed(unsigned int v) { g_fixed = v; }

/* Dynamic allocas are carved from the guest stack. */
int guest_alloca(int n)
{
    int* p = (int*)__builtin_alloca(n * sizeof(int));
    int i, total = 0;
    for (i = 0; i < n; i++) p[i] = i + 1;
    for (i = 0; i < n; i++) total += p[i];
    return total;
}

/* Float conversions keep the low bits of fctiwz for narrow types, and a multiply-add
 * rounds twice on every host. */
unsigned guest_f2u8(float x) { return (unsigned char)x; }
unsigned guest_f2u16(float x) { return (unsigned short)x; }
int guest_f2s16(float x) { return (short)x; }
int guest_f2s32(float x) { return (int)x; }
unsigned guest_f2u32(float x) { return (unsigned)x; }
float guest_muladd(float a, float b, float c) { return a * b + c; }

/* Integer division has PowerPC divw/divwu semantics: it never traps, a zero
 * divisor or 0x80000000 / -1 gives a defined quotient, and remainders are
 * a - (a / b) * b. GSmovie divides OSGetTick() by a silent movie's zero track
 * count, which trapped the host before this rule. */
int guest_sdiv(int a, int b) { return a / b; }
int guest_srem(int a, int b) { return a % b; }
unsigned guest_udiv(unsigned a, unsigned b) { return a / b; }
unsigned guest_urem(unsigned a, unsigned b) { return a % b; }
long long guest_sdiv64(long long a, long long b) { return a / b; }

/* Unprototyped calls are adapted to the definition in another unit
 * (lower_cases2.cpp) through the merged signature map: int and double
 * arguments, a narrow sign-extended parameter, and an unused one. */
int kr_mixed();
int kr_narrow();
int kr_unused();

int guest_kr(void) { return kr_mixed(3, 4.5) * 10000 + kr_narrow(-2) * 100 + kr_unused(7, 8); }

/* MWCC-style out-of-line inline copies: C99 `extern inline` with external
 * linkage is defined in both units and must link once (WeakODR); the C++
 * inline function defined only in the other unit must survive. */
extern inline int twice_hint(int x) { return 2 * x; }
int kept_inline(int x);

int guest_inline(void) { return twice_hint(5) * 100 + kept_inline(4); }

/* MWCC-style static initializer registration: a function pointer array in
 * .ctors (marked used by the guest model) runs its entries in order. */
static int g_ctor_order;
static void ctor_first(void) { g_ctor_order = g_ctor_order * 10 + 1; }
static void ctor_second(void) { g_ctor_order = g_ctor_order * 10 + 2; }
__attribute__((used, section(".ctors"))) static void (*const ctor_table[])(void) = {ctor_first, ctor_second, 0};

int guest_ctor_order(void) { return g_ctor_order; }

/* MWCC keeps every access to a constant hardware address, and the decomp
 * writes the GX FIFO through plain pointers, some held in locals: repeated
 * stores to the same register must all reach it, in order. */
void guest_fifo_plain(void)
{
    short* pipe = (short*)0xCC008000;
    *pipe = 1;
    *pipe = 2;
    *(unsigned int*)0xCC008000 = 0x11223344u;
    *(unsigned char*)0xCC008000 = 5;
}

/* DMA engines need 32-byte aligned buffers; retail placed static buffers so.
 * Objects of 32 bytes or more get that alignment; the odd-sized neighbours
 * make a 4-byte-aligned placement likely if the rule were missing. */
static char g_pad_a[3];
static unsigned int g_dma_buffer[8];
static char g_pad_b[5];
static unsigned int g_dma_buffer2[9];

unsigned int guest_dma_alignment(void)
{
    g_pad_a[0] = g_pad_b[0] = 1;
    return ((unsigned int)g_dma_buffer | (unsigned int)g_dma_buffer2) & 31u;
}
