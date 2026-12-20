/*
 * Host runtime for guest code lowered by port/tools/xdlower.
 *
 * Lowered modules see guest memory through xd_port_arena_base: a guest
 * address A lives at host address base + (A - 0x80000000), wrapping in 32 bits.
 * The runtime reserves the whole 4 GiB window, so every 32-bit guest address
 * maps inside the reservation; only the arena is committed, and an access
 * anywhere else faults instead of touching host memory.
 *
 * Functions in this header use C linkage because xdlower emits calls to them.
 * This runtime defines xd_port_arena_base itself: never link it together with
 * port/src/guest.cpp, which belongs to the superseded host-layout model.
 */
#ifndef XD_PORT_GUEST_RUNTIME_H
#define XD_PORT_GUEST_RUNTIME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern unsigned char* xd_port_arena_base;
extern uint32_t xd_port_arena_size;

/* Guest stack pointer of the current host thread (grows down). */
extern __thread uint32_t xd_guest_sp;

/* Called by lowered code. */
uint32_t xd_fn_token(void* host_function);
void* xd_fn_host(uint32_t token);
uint32_t xd_guest_static_alloc(uint32_t size, uint32_t align);
void xd_guest_register_module(void (*phase1)(void), void (*phase2)(void));
void xd_guest_register_ctor(uint32_t priority, void (*ctor)(void));

/*
 * Reserves the 4 GiB guest window, commits `arena_size` bytes at guest address
 * 0x80000000, and places static data at [static_base, static_base +
 * static_size) and this thread's guest stack below stack_top. Then runs every
 * registered module's phase 1 (addresses), phase 2 (contents and relocations)
 * and the guest static constructors by priority. Returns 0 on success.
 */
int xd_guest_start(uint32_t arena_size, uint32_t static_base, uint32_t static_size, uint32_t stack_top);

/* Gives another host thread its own guest stack below stack_top. */
void xd_guest_thread_stack(uint32_t stack_top);

static inline unsigned char* xd_guest_host(uint32_t address)
{
    return xd_port_arena_base + (uint32_t)(address - 0x80000000u);
}

static inline uint32_t xd_guest_read32(uint32_t address)
{
    const unsigned char* p = xd_guest_host(address);
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static inline void xd_guest_write32(uint32_t address, uint32_t value)
{
    unsigned char* p = xd_guest_host(address);
    p[0] = (unsigned char)(value >> 24);
    p[1] = (unsigned char)(value >> 16);
    p[2] = (unsigned char)(value >> 8);
    p[3] = (unsigned char)value;
}

#ifdef __cplusplus
}
#endif

#endif
