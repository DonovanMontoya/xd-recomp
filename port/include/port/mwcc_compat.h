/*
 * Forced include for host (PC) builds of xd-decomp sources.
 *
 * The decompilation targets Metrowerks CodeWarrior for the Gekko CPU. This
 * header maps the compiler intrinsics it uses to portable equivalents so the
 * same sources can be parsed and compiled by GCC/Clang. It must not change
 * game semantics: anything that cannot be expressed portably is left
 * undefined so the census reports it instead of silently compiling.
 *
 * Intrinsics are redirected through macros to xd_port_* functions because
 * several decomp headers declare them as ordinary functions (for example
 * `f64 __frsqrte(f64);`). The macros turn those into redeclarations of the
 * inline definitions below.
 */
#ifndef XD_PORT_MWCC_COMPAT_H
#define XD_PORT_MWCC_COMPAT_H

/* No includes: the decomp ships its own libc headers, and system headers
   would collide with them. Use compiler builtin types and functions only. */
typedef __UINT32_TYPE__ xd_port_u32;
typedef __INTPTR_TYPE__ xd_port_intptr;
typedef __UINTPTR_TYPE__ xd_port_uintptr;

#define XD_PORT 1
/* The guest model (scripts/port_guest.py) compiles unmodified retail-layout
   code for 32-bit big-endian PowerPC and lowers it with xdlower; host-layout
   edits guarded by TARGET_PC must not apply there. */
#ifndef XD_GUEST_MODEL
#define TARGET_PC 1
#endif

#ifdef XD_GUEST_MODEL
/* Host services for guest-model dialect patches (port/src). Each becomes the
   host function xdg_<name> taking guest addresses. */
#ifdef __cplusplus
extern "C" {
#endif
/* Reports `what` and stops: a guest path the port cannot reach. */
void __xd_guest_trap(const char* what);
#ifdef __cplusplus
}
#endif
#endif

#ifdef __cplusplus
/* C++17 removed `register` as a storage class; MWCC-era code uses it often. */
#define register
#endif

#if !defined(_MSC_VER)
/* Section/alignment placement has no meaning on the host. */
#define __declspec(x)
#endif

static inline int xd_port_cntlzw(xd_port_u32 x) { return x ? __builtin_clz(x) : 32; }
static inline double xd_port_fabs(double x) { return __builtin_fabs(x); }
static inline float xd_port_fabsf(float x) { return __builtin_fabsf(x); }
static inline int xd_port_abs(int x) { return x < 0 ? -x : x; }
/* Gekko estimates have ~12-bit precision; exact values are a superset. */
static inline double xd_port_frsqrte(double x) { return 1.0 / __builtin_sqrt(x); }
static inline float xd_port_fres(float x) { return 1.0f / x; }

/* There is no Gekko cache or store queue to order on the host. */
static inline void xd_port_sync(void) {}

/* dcbz zeroes one aligned 32-byte cache block; that side effect is real. */
static inline void xd_port_dcbz(void* base, xd_port_intptr offset)
{
    xd_port_uintptr block = ((xd_port_uintptr)base + (xd_port_uintptr)offset) & ~(xd_port_uintptr)31;
    __builtin_memset((void*)block, 0, 32);
}

/* rlwimi: rotate `rs` left by `sh`, insert into `ra` under mask MB..ME. */
static inline xd_port_u32 xd_port_rlwimi(xd_port_u32 ra, xd_port_u32 rs, int sh, int mb, int me)
{
    xd_port_u32 rot = sh ? (rs << sh) | (rs >> (32 - sh)) : rs;
    xd_port_u32 begin = 0xFFFFFFFFu >> mb;
    xd_port_u32 end = 0xFFFFFFFFu << (31 - me);
    xd_port_u32 mask = mb <= me ? (begin & end) : (begin | end);
    return (rot & mask) | (ra & ~mask);
}

#define __cntlzw(x) xd_port_cntlzw(x)
#define __fabs(x) xd_port_fabs(x)
#define __fabsf(x) xd_port_fabsf(x)
#define __abs(x) xd_port_abs(x)
#define __frsqrte(x) xd_port_frsqrte(x)
#define __fres(x) xd_port_fres(x)
#define __sync() xd_port_sync()
#define __dcbz(base, offset) xd_port_dcbz((void*)(base), (xd_port_intptr)(offset))
/* fmadds/fmsubs: one fused multiply-add rounded to single precision. */
#define __fmadds(a, c, b) __builtin_fmaf((a), (c), (b))
#define __fmsubs(a, c, b) __builtin_fmaf((a), (c), -(b))
#define __fmadd(a, c, b) __builtin_fma((a), (c), (b))
#define __fmsub(a, c, b) __builtin_fma((a), (c), -(b))
/* MWCC's __alloca allocates from the caller's stack frame. */
#define __alloca(n) __builtin_alloca(n)
#define __rlwimi(ra, rs, sh, mb, me) xd_port_rlwimi((ra), (rs), (sh), (mb), (me))
/* Some units redeclare the intrinsic as `void* __memcpy(void*, const void*,
   unsigned long);`, so it maps to a function, not a function-like macro. */
static inline void* xd_port_memcpy(void* d, const void* s, unsigned long n) { return __builtin_memcpy(d, s, n); }
#define __memcpy xd_port_memcpy

#endif
