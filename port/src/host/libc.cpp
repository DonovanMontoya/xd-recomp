// C library and runtime pieces over guest memory, console output, and the
// guest data the replaced SDK and runtime libraries define.
#include "host.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace xdh;

XDG u32 xdg_memcpy(u32 dst, u32 src, u32 n)
{
    if (n) std::memmove(host(dst), host(src), n);
    return dst;
}
XDG u32 xdg_memmove(u32 dst, u32 src, u32 n)
{
    if (n) std::memmove(host(dst), host(src), n);
    return dst;
}
XDG u32 xdg_memset(u32 dst, u32 c, u32 n)
{
    if (n) std::memset(host(dst), int(c & 0xff), n);
    return dst;
}
XDG s32 xdg_memcmp(u32 a, u32 b, u32 n)
{
    for (u32 i = 0; i < n; i++) {
        u8 x = rd8(a + i), y = rd8(b + i);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}
XDG u32 xdg_memchr(u32 s, u32 c, u32 n)
{
    for (u32 i = 0; i < n; i++)
        if (rd8(s + i) == u8(c)) return s + i;
    return 0;
}
XDG u32 xdg___memrchr(u32 s, u32 c, u32 n)
{
    for (u32 i = n; i-- > 0;)
        if (rd8(s + i) == u8(c)) return s + i;
    return 0;
}
XDG u32 xdg_strlen(u32 s)
{
    u32 n = 0;
    while (rd8(s + n)) n++;
    return n;
}
XDG u32 xdg_strcpy(u32 dst, u32 src)
{
    u32 i = 0;
    for (;; i++) {
        u8 c = rd8(src + i);
        wr8(dst + i, c);
        if (!c) break;
    }
    return dst;
}
XDG u32 xdg_strncpy(u32 dst, u32 src, u32 n)
{
    u32 i = 0;
    for (; i < n; i++) {
        u8 c = rd8(src + i);
        wr8(dst + i, c);
        if (!c) break;
    }
    for (; i < n; i++) wr8(dst + i, 0);
    return dst;
}
XDG u32 xdg_strcat(u32 dst, u32 src)
{
    xdg_strcpy(dst + xdg_strlen(dst), src);
    return dst;
}
XDG s32 xdg_strcmp(u32 a, u32 b)
{
    for (u32 i = 0;; i++) {
        u8 x = rd8(a + i), y = rd8(b + i);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}
XDG s32 xdg_strncmp(u32 a, u32 b, u32 n)
{
    for (u32 i = 0; i < n; i++) {
        u8 x = rd8(a + i), y = rd8(b + i);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
    return 0;
}
XDG u32 xdg_strchr(u32 s, u32 c)
{
    for (u32 i = 0;; i++) {
        u8 x = rd8(s + i);
        if (x == u8(c)) return s + i;
        if (!x) return 0;
    }
}

// ---- math and conversions ---------------------------------------------------------------

XDG float xdg_fabsf(float x) { return std::fabs(x); }
XDG float xdg_fmaf(float a, float b, float c) { return std::fmaf(a, b, c); }
XDG float xdg___cvt_sll_flt(s64 v) { return float(v); }

// ---- runtime errors -----------------------------------------------------------------------

XDG void xdg___cxa_pure_virtual() { fatal("pure virtual function called"); }
XDG void xdg___msl_runtime_constraint_violation_s(u32 msg, u32, u32 err)
{
    fatal("MSL runtime constraint violation: %s (%d)", guest_string(msg).c_str(), s32(err));
}
// Some MSL units call these unprototyped; the link's host signatures adapt
// those calls to these prototypes.
XDG s32 xdg_raise(s32 sig) { fatal("raise(%d)", sig); }
XDG void xdg__ExitProcess()
{
    log("guest _ExitProcess");
    std::fflush(stdout);
    std::exit(0);
}
XDG s32 xdg_mbtowc(u32 pwc, u32 s, u32 n)
{
    if (!s) return 0;
    if (!n) return -1;
    u8 c = rd8(s);
    if (pwc) wr16(pwc, c);
    return c ? 1 : 0;
}

// ---- console -------------------------------------------------------------------------------

static void console_write(u32 buf, u32 n)
{
    std::fwrite(host(buf), 1, n, stdout);
    std::fflush(stdout);
}
XDG s32 xdg_InitializeUART(u32) { return 0; }
XDG s32 xdg_WriteUARTN(u32 buf, u32 n)
{
    console_write(buf, n);
    return 0;
}
XDG s32 xdg___TRK_write_console(u32, u32 buf, u32 count, u32)
{
    console_write(buf, rd32(count));
    return 0;
}
XDG s32 xdg___read_console(u32, u32, u32 count, u32)
{
    wr32(count, 0);
    return 2;  // __io_EOF
}
XDG s32 xdg___close_console(u32) { return 0; }

// ---- data defined by replaced libraries ------------------------------------------------------

extern "C" u32 xdg__dtors = 0;
extern "C" u32 xdg__current_locale = 0;
extern "C" u32 xdg___OSFpscrEnableBits = 0;

// Called by the generated xd_link_fixups between the two init phases.
extern "C" void xd_host_data_init()
{
    xdg__dtors = guest_alloc(8, 8);  // empty destructor table: a single null entry
    xdg__current_locale = guest_alloc(0x100, 8);
    xdg___OSFpscrEnableBits = guest_alloc(4, 4);
    wr32(xdg___OSFpscrEnableBits, 0xF8);
}
