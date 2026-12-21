// Second self-test unit (C++): definitions that lower_cases.c reaches through
// unprototyped calls and out-of-line inline copies.
extern "C" {

int kr_mixed(int a, double b) { return a + (int)(b * 2); }
int kr_narrow(signed char c) { return c * 2 + 10; }
int kr_unused(int, int b) { return b; }

inline int twice_hint(int x) { return 2 * x; }
// MWCC keeps out-of-line copies; patch 0004 marks those the decomp needs `used`.
__attribute__((used)) inline int kept_inline(int x) { return x * 3; }

int guest_use_inlines(int x) { return twice_hint(x) + kept_inline(x); }

// A cross-unit call of a function lower_cases3.c defines and the hook manifest wraps.
int hook_target(int x);
int hook_cross(int x) { return hook_target(x) + 2; }
}
