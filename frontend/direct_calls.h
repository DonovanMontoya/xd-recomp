/* Direct cross-chunk calls shared by the XD module glue and runtime.
 *
 * Generated code may call another chunk directly only while that chunk's gate
 * byte is set, and may resume at the call's continuation only while the
 * caller's gate is still set. A zero gate always takes the original
 * return-to-dispatcher path, so a module loaded by a runtime without this
 * integration behaves exactly as before. */
#ifndef XD_DIRECT_CALLS_H
#define XD_DIRECT_CALLS_H

#include <stdint.h>

#define XD_DIRECT_CALLS_ABI 1u
#define XD_DIRECT_CALLS_SYMBOL "xd_direct_calls"

typedef struct XdDirectCalls {
  uint32_t abi;
  uint32_t count;              /* chunk count, matching the module descriptor */
  unsigned char* gate;         /* one byte per descriptor chunk */
  const uint32_t** exceptions; /* runtime's pending-exception word */
  uint32_t* sync_mask;         /* exceptions that must reach the dispatcher */
} XdDirectCalls;

typedef const XdDirectCalls* (*XdDirectCallsFn)(void);

#endif
