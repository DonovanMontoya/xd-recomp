// Disc-free checks for the native port's retail data types (port/include/port/guest.hpp).
#include "port/guest.hpp"

#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace {

// A retail-style disc record: identical size and offsets to the MWCC layout.
struct Record {
    xd::be<xd::u32> magic;
    xd::be<xd::u16> count;
    xd::be<xd::u16> flags;
    xd::be<float> scale;
    xd::ptr32<Record> next;
    xd::ptr32<void> data;
};
static_assert(sizeof(Record) == 0x14, "retail record size");
static_assert(offsetof(Record, next) == 0x0c && offsetof(Record, data) == 0x10, "retail record offsets");

void scalars()
{
    const unsigned char bytes[] = {0x12, 0x34, 0x56, 0x78, 0x00, 0x02, 0x80, 0x01, 0x3f, 0xc0, 0x00, 0x00};
    Record record{};
    std::memcpy(&record, bytes, sizeof(bytes));
    assert(record.magic == 0x12345678u);
    assert(record.count == 2);
    assert(record.flags == 0x8001);
    assert(record.scale == 1.5f);

    record.count += 3;
    record.flags |= 0x0010;
    assert(record.count == 5 && record.flags == 0x8011);
    unsigned char out[sizeof(bytes)];
    std::memcpy(out, &record, sizeof(out));
    assert(out[4] == 0x00 && out[5] == 0x05);
    assert(out[6] == 0x80 && out[7] == 0x11);
    assert(xd::byteswap<double>(xd::byteswap<double>(-2.25)) == -2.25);
}

void pointers()
{
    assert(xd::arena_init(1u << 20));
    auto* first = reinterpret_cast<Record*>(xd_port_arena_base + 0x100);
    auto* second = reinterpret_cast<Record*>(xd_port_arena_base + 0x200);
    first->next = second;
    first->data = nullptr;
    assert(first->next.get() == second);
    assert(!first->data);
    // Stored as the retail big-endian guest address.
    unsigned char raw[4];
    std::memcpy(raw, &first->next, 4);
    assert(raw[0] == 0x80 && raw[1] == 0x00 && raw[2] == 0x02 && raw[3] == 0x00);
    // Retail relocation arithmetic: offset + load base.
    first->next.address = 0x40;
    first->next.address += xd::to_guest(xd_port_arena_base + 0x1c0);
    assert(first->next.get() == second);
    assert(xd::from_guest(xd::kGuestBase) == xd_port_arena_base);
}

} // namespace

int main()
{
    scalars();
    pointers();
    std::puts("port guest types: ok");
    return 0;
}
