// Guest arena storage for the native port. See port/include/port/guest.hpp.
#include "port/guest.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <malloc.h>
#endif

extern "C" {
unsigned char* xd_port_arena_base = nullptr;
__UINT32_TYPE__ xd_port_arena_size = 0;

[[noreturn]] void xd_port_guest_fault(const char* what, __UINT64_TYPE__ value)
{
    std::fprintf(stderr, "xd-port: %s: 0x%llx\n", what, (unsigned long long)value);
    std::fflush(stderr);
    std::abort();
}
}

namespace xd {

bool arena_init(u32 size)
{
    if (xd_port_arena_base) return xd_port_arena_size >= size;
    // 32-byte alignment matches the GameCube cache-line rules the game assumes.
#ifdef _WIN32
    void* memory = _aligned_malloc((size + 31u) & ~31u, 32);
#else
    void* memory = std::aligned_alloc(32, (size + 31u) & ~31u);
#endif
    if (!memory) return false;
    std::memset(memory, 0, size);
    xd_port_arena_base = static_cast<unsigned char*>(memory);
    xd_port_arena_size = size;
    return true;
}

} // namespace xd
