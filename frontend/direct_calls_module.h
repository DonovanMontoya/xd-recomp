/* Module half of direct cross-chunk calls; included at the end of the module
 * glue after the descriptor tables. Gates start closed. */
#include "direct_calls.h"

#if defined(__has_include)
#if __has_include("generated_direct_chunks.inc")
#include "generated_direct_chunks.inc"
#define XD_HAVE_TRANSLATED_CHUNKS 1
#endif
#endif

unsigned char xd_direct_gate[MODULE_CHUNK_RANGE_COUNT];
static const u32 xd_direct_no_exceptions = 0;
const u32* xd_direct_exceptions = &xd_direct_no_exceptions;
u32 xd_direct_sync_mask = 0;

static XdDirectCalls xd_direct_desc = {
    XD_DIRECT_CALLS_ABI, MODULE_CHUNK_RANGE_COUNT, xd_direct_gate,
    &xd_direct_exceptions, &xd_direct_sync_mask,
};

/* Generated call sites name chunks by translation order. Publish the gates
 * only when that order is exactly the descriptor's chunk order. */
RECOMP_MODULE_EXPORT const XdDirectCalls* xd_direct_calls(void)
{
#if defined(XD_HAVE_TRANSLATED_CHUNKS)
    const u32 count = (u32)(sizeof(xd_translated_chunks) / sizeof(xd_translated_chunks[0]));
    if (count != MODULE_CHUNK_RANGE_COUNT)
        return 0;
    for (u32 i = 0; i < count; ++i) {
        if (xd_translated_chunks[i] != s_chunk_ranges[i].start)
            return 0;
    }
    return &xd_direct_desc;
#else
    return 0;
#endif
}
