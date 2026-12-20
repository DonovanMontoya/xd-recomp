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
