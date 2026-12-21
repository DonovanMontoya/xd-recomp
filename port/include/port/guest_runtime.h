/*
 * Host runtime for guest code lowered by port/tools/xdlower.
 *
 * Lowered modules see guest memory through xd_port_arena_base: a guest
 * address A lives at host address base + (A - 0x80000000), wrapping in 32 bits.
 * The runtime reserves the whole 4 GiB window, so every 32-bit guest address
 * maps inside the reservation; only the arena and the locked-cache scratchpad
 * are committed, and an access anywhere else faults instead of touching host
 * memory.
 *
 * Functions in this header use C linkage because xdlower emits calls to them.
 * This runtime defines xd_port_arena_base itself: never link it together with
 * port/src/guest.cpp, which belongs to the superseded host-layout model.
 */
#ifndef XD_PORT_GUEST_RUNTIME_H
#define XD_PORT_GUEST_RUNTIME_H

#include <stdint.h>

/* Calling convention of lowered guest functions. On Windows x86-64 xdlower gives
   them the System V convention (see guestCallingConvention in xdlower), so host
   code that defines, declares or calls guest functions must use it too. */
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
#define XD_GUEST_ABI __attribute__((sysv_abi))
#else
#define XD_GUEST_ABI
#endif

#ifdef __cplusplus
extern "C" {
#endif

extern unsigned char* xd_port_arena_base;
extern uint32_t xd_port_arena_size;

/* Guest stack pointer of the current host fiber (grows down). */
extern __thread uint32_t xd_guest_sp;

/* Called by lowered code. */
uint32_t xd_fn_token(void* host_function);
void* xd_fn_host(uint32_t token);
uint32_t xd_guest_static_alloc(uint32_t size, uint32_t align);
/* XD_STATIC_GUARD debugging: finds a static object whose red zone was written.
   Returns 1 with its address, size and the first written offset. */
int xd_guest_check_guards(uint32_t* object, uint32_t* size, uint32_t* offset);
void xd_guest_register_module(void (*phase1)(void), void (*phase2)(void));
void xd_guest_register_ctor(uint32_t priority, void (XD_GUEST_ABI *ctor)(void));  /* a guest function */
uint8_t xd_volatile_load8(uint32_t address);
uint16_t xd_volatile_load16(uint32_t address);
uint32_t xd_volatile_load32(uint32_t address);
uint64_t xd_volatile_load64(uint32_t address);
void xd_volatile_store8(uint32_t address, uint8_t value);
void xd_volatile_store16(uint32_t address, uint16_t value);
void xd_volatile_store32(uint32_t address, uint32_t value);
void xd_volatile_store64(uint32_t address, uint64_t value);

/* Guest addresses of the retail memory map. */
#define XD_MEM1_BASE 0x80000000u
#define XD_MEM1_SIZE 0x01800000u
#define XD_SCRATCH_BASE 0xE0000000u
#define XD_SCRATCH_SIZE 0x4000u

/*
 * Reserves the 4 GiB guest window, commits `arena_size` bytes at 0x80000000
 * (XD_MEM1_SIZE for the game; tools may ask for more) and the scratchpad,
 * places static data at [static_base, static_base + static_size) and this
 * fiber's guest stack below stack_top, then runs every registered module's
 * phase 1 (addresses), the link fixups, and phase 2 (contents and
 * relocations). Constructors run separately. Returns 0 on success.
 */
int xd_guest_start(uint32_t arena_size, uint32_t static_base, uint32_t static_size, uint32_t stack_top);

/* First guest address after allocated static data. */
uint32_t xd_guest_static_end(void);

/* Runs the guest static constructors in priority order. */
void xd_guest_run_ctors(void);

/*
 * Assigns linker-script symbols between the two init phases. The game build
 * generates it from the decomp's ldscript; the runtime has an empty default.
 */
void xd_link_fixups(void);

/* Gives the current fiber its own guest stack below stack_top. */
void xd_guest_thread_stack(uint32_t stack_top);

/* Hardware register access from guest volatile loads/stores (0xCC000000...). */
typedef uint32_t (*xd_mmio_read_fn)(uint32_t address, int bytes);
typedef void (*xd_mmio_write_fn)(uint32_t address, uint32_t value, int bytes);
void xd_mmio_set_handlers(xd_mmio_read_fn read, xd_mmio_write_fn write);

/* Reports a fatal guest error with the current guest stack pointer and aborts. */
void xd_guest_fatal(const char* what, uint64_t value);

/* Called by lowered code before 64-bit integer division; stops by name on a zero
 * divisor or INT64_MIN / -1, whose MWCC runtime result is not modelled. */
void xd_guest_div64_check(int64_t a, int64_t b, int32_t is_signed);

static inline unsigned char* xd_guest_host(uint32_t address)
{
    return xd_port_arena_base + (uint32_t)(address - 0x80000000u);
}

static inline uint32_t xd_guest_read32(uint32_t address)
{
    const unsigned char* p = xd_guest_host(address);
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static inline uint16_t xd_guest_read16(uint32_t address)
{
    const unsigned char* p = xd_guest_host(address);
    return (uint16_t)(((uint32_t)p[0] << 8) | p[1]);
}

static inline uint8_t xd_guest_read8(uint32_t address)
{
    return *xd_guest_host(address);
}

static inline void xd_guest_write32(uint32_t address, uint32_t value)
{
    unsigned char* p = xd_guest_host(address);
    p[0] = (unsigned char)(value >> 24);
    p[1] = (unsigned char)(value >> 16);
    p[2] = (unsigned char)(value >> 8);
    p[3] = (unsigned char)value;
}

static inline void xd_guest_write16(uint32_t address, uint16_t value)
{
    unsigned char* p = xd_guest_host(address);
    p[0] = (unsigned char)(value >> 8);
    p[1] = (unsigned char)value;
}

static inline void xd_guest_write8(uint32_t address, uint8_t value)
{
    *xd_guest_host(address) = value;
}

#ifdef __cplusplus
}
#endif

#endif
