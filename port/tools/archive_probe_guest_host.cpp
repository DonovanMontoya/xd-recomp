// Host-side half of the guest-model archive probe: starts the guest runtime
// and calls the lowered archive_probe_guest (archive_probe_guest.cpp) with
// guest addresses. The resource is already in guest memory at 0x80000000.
#include "archive_probe.h"
#include "port/guest_runtime.h"

#include <cstring>

namespace {

// Guest memory map for the probe (offsets from 0x80000000).
constexpr uint32_t kGuest = 0x80000000u;
constexpr uint32_t kHeadroom = 32u << 20;  // result block, stack and static data

uint32_t result_block;

} // namespace

extern "C" XD_GUEST_ABI int xdg_archive_probe_guest(uint32_t src, uint32_t size, uint32_t out);

// Guest C library and SDK functions the parser calls. MSL's string.c uses
// MWCC lvalue casts that Clang rejects, so the probe supplies these over guest
// memory from the host. OSReport is variadic: its last argument is the guest
// address of the PowerPC-layout argument area.
extern "C" XD_GUEST_ABI void xdg_OSReport(uint32_t, uint32_t) {}

extern "C" XD_GUEST_ABI uint32_t xdg_memset(uint32_t dst, int value, uint32_t size)
{
    std::memset(xd_guest_host(dst), value, size);
    return dst;
}

extern "C" XD_GUEST_ABI uint32_t xdg_memcpy(uint32_t dst, uint32_t src, uint32_t size)
{
    std::memmove(xd_guest_host(dst), xd_guest_host(src), size);
    return dst;
}

extern "C" XD_GUEST_ABI int xdg_strcmp(uint32_t a, uint32_t b)
{
    const unsigned char* l = xd_guest_host(a);
    const unsigned char* r = xd_guest_host(b);
    while (*l && *l == *r) l++, r++;
    return int(*l) - int(*r);
}

extern "C" int archive_probe_init(unsigned int arena_size)
{
    uint32_t top = kGuest + arena_size;
    result_block = top;
    // Stack: 8 MiB below the static region; static data: the last 16 MiB.
    if (xd_guest_start(arena_size + kHeadroom, top + (16u << 20), 16u << 20, top + (16u << 20)) != 0) return 1;
    xd_guest_run_ctors();
    return 0;
}

extern "C" int archive_probe_parse(unsigned char* src, unsigned int size, ArchiveProbeResult* out)
{
    uint32_t guest_src = kGuest + uint32_t(src - xd_port_arena_base);
    std::memset(xd_guest_host(result_block), 0, 24 + 48);
    xdg_archive_probe_guest(guest_src, size, result_block);
    out->result = int(xd_guest_read32(result_block));
    out->data_size = xd_guest_read32(result_block + 4);
    out->relocations = xd_guest_read32(result_block + 8);
    out->relocations_in_data = xd_guest_read32(result_block + 12);
    out->publics = xd_guest_read32(result_block + 16);
    out->publics_resolved = xd_guest_read32(result_block + 20);
    std::memcpy(out->first_public, xd_guest_host(result_block + 24), sizeof(out->first_public));
    out->first_public[sizeof(out->first_public) - 1] = 0;
    return out->result;
}
