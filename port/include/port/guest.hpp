/*
 * Retail data representation for the native port.
 *
 * The game was built for a 32-bit big-endian CPU, and its disc and save
 * formats embed that layout. Structs read from disc or card keep their exact
 * retail size and offsets on the host by using these field types:
 *
 *   be<T>      a big-endian scalar; converts to and from T on access.
 *   ptr32<T>   a big-endian 32-bit guest address that resolves into the
 *              guest arena; assignment from a host pointer requires that the
 *              pointee lives in the arena.
 *
 * The guest arena is one contiguous host allocation holding the game's heaps,
 * so 32-bit relocation arithmetic in the original code keeps working. Guest
 * addresses start at 0x80000000, matching retail values in data and logs.
 *
 * Decomp headers use these through the BE()/GPTR() spellings from the
 * port's guest_types.h patch, which become plain types under MWCC.
 *
 * No system headers: decomp include paths shadow parts of the C library.
 */
#ifndef XD_PORT_GUEST_HPP
#define XD_PORT_GUEST_HPP

#ifndef __cplusplus
#error "port/guest.hpp is C++ only"
#endif

extern "C" {
extern unsigned char* xd_port_arena_base;
extern __UINT32_TYPE__ xd_port_arena_size;
/* Reports an address outside the arena and terminates. */
[[noreturn]] void xd_port_guest_fault(const char* what, __UINT64_TYPE__ value);
}

namespace xd {

typedef __UINT8_TYPE__ u8;
typedef __UINT16_TYPE__ u16;
typedef __UINT32_TYPE__ u32;
typedef __UINT64_TYPE__ u64;

constexpr u32 kGuestBase = 0x80000000u;

/* Allocates the arena once; defined in port/src/guest.cpp. */
bool arena_init(u32 size);

template <class T>
inline T byteswap(T value)
{
    static_assert(sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8,
                  "byteswap needs a 1, 2, 4 or 8 byte scalar");
    if constexpr (sizeof(T) == 1) {
        return value;
    } else if constexpr (sizeof(T) == 2) {
        u16 bits;
        __builtin_memcpy(&bits, &value, 2);
        bits = __builtin_bswap16(bits);
        __builtin_memcpy(&value, &bits, 2);
        return value;
    } else if constexpr (sizeof(T) == 4) {
        u32 bits;
        __builtin_memcpy(&bits, &value, 4);
        bits = __builtin_bswap32(bits);
        __builtin_memcpy(&value, &bits, 4);
        return value;
    } else {
        u64 bits;
        __builtin_memcpy(&bits, &value, 8);
        bits = __builtin_bswap64(bits);
        __builtin_memcpy(&value, &bits, 8);
        return value;
    }
}

#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
template <class T> inline T to_big(T value) { return value; }
#else
template <class T> inline T to_big(T value) { return byteswap(value); }
#endif

/* A scalar stored big-endian. Same size and alignment as T. */
template <class T>
struct be {
    T stored;

    T get() const { return to_big(stored); }
    void set(T value) { stored = to_big(value); }

    operator T() const { return get(); }
    be& operator=(T value) { set(value); return *this; }

    be& operator+=(T v) { set(get() + v); return *this; }
    be& operator-=(T v) { set(get() - v); return *this; }
    be& operator*=(T v) { set(get() * v); return *this; }
    be& operator/=(T v) { set(get() / v); return *this; }
    be& operator|=(T v) { set(get() | v); return *this; }
    be& operator&=(T v) { set(get() & v); return *this; }
    be& operator^=(T v) { set(get() ^ v); return *this; }
    be& operator<<=(int v) { set(get() << v); return *this; }
    be& operator>>=(int v) { set(get() >> v); return *this; }
    be& operator++() { set(get() + 1); return *this; }
    be& operator--() { set(get() - 1); return *this; }
    T operator++(int) { T old = get(); set(old + 1); return old; }
    T operator--(int) { T old = get(); set(old - 1); return old; }
};

inline bool in_arena(const void* host)
{
    const unsigned char* p = static_cast<const unsigned char*>(host);
    return p >= xd_port_arena_base && p < xd_port_arena_base + xd_port_arena_size;
}

/* Host pointer -> guest address. Null maps to 0. */
inline u32 to_guest(const void* host)
{
    if (!host) return 0;
    if (!in_arena(host)) xd_port_guest_fault("host pointer outside guest arena", (u64)(__UINTPTR_TYPE__)host);
    return kGuestBase + (u32)(static_cast<const unsigned char*>(host) - xd_port_arena_base);
}

/* Guest address -> host pointer. 0 maps to null. */
inline void* from_guest(u32 address)
{
    if (!address) return nullptr;
    u32 offset = address - kGuestBase;
    if (address < kGuestBase || offset >= xd_port_arena_size) xd_port_guest_fault("guest address outside arena", address);
    return xd_port_arena_base + offset;
}

/* A big-endian 32-bit guest pointer. Same size and alignment as u32. */
template <class T>
struct ptr32 {
    be<u32> address;

    T* get() const { return static_cast<T*>(from_guest(address.get())); }
    void set(T* host) { address.set(to_guest(host)); }

    operator T*() const { return get(); }
    ptr32& operator=(T* host) { set(host); return *this; }
    T* operator->() const { return get(); }
    T& operator*() const { return *get(); }
    T& operator[](__PTRDIFF_TYPE__ i) const { return get()[i]; }
    explicit operator bool() const { return address.get() != 0; }
};

/* void has no operator* or operator[]. */
template <>
struct ptr32<void> {
    be<u32> address;
    void* get() const { return from_guest(address.get()); }
    void set(void* host) { address.set(to_guest(host)); }
    operator void*() const { return get(); }
    ptr32& operator=(void* host) { set(host); return *this; }
    explicit operator bool() const { return address.get() != 0; }
};

static_assert(sizeof(be<u32>) == 4 && alignof(be<u32>) == 4, "be<u32> keeps retail layout");
static_assert(sizeof(be<u16>) == 2 && sizeof(be<double>) == 8, "be<T> keeps retail layout");
static_assert(sizeof(ptr32<int>) == 4 && alignof(ptr32<int>) == 4, "ptr32 keeps retail layout");

} // namespace xd

#endif
