#include "hook_filter.hpp"
#include <cassert>
#include <random>
#include <vector>

int main() {
  xd::HookAddressFilter filter;
  assert(!filter.possible(0) && !filter.possible(0xffffffffu));
  filter.add(0x80004000u);
  assert(filter.possible(0x80004000u));
  assert(filter.possible(0x80008000u)); // Collision must use the original lookup.
  assert(!filter.possible(0x80004004u));
  filter.clear();assert(!filter.possible(0x80004000u));
  std::mt19937 random(0x5844);
  std::vector<std::uint32_t> addresses;
  for(int i=0;i<10000;++i) {
    addresses.push_back(random());filter.add(addresses.back());
    for(auto address:addresses)assert(filter.possible(address));
  }
  filter.clear();
  for(std::uint32_t address=0;address<16384;address++)assert(!filter.possible(address));
  xd::HookRangeIndex ranges;
  for(auto address:addresses)ranges.add(address);
  ranges.add(0);ranges.add(0xffffffffu);ranges.finalize();
  addresses.push_back(0);addresses.push_back(0xffffffffu);
  auto probe=[&](std::uint32_t start,std::uint32_t end){
    const bool reference=start<end && std::any_of(addresses.begin(),addresses.end(),
        [&](auto address){return address>=start && address<end;});
    assert(ranges.overlaps(start,end)==reference);
  };
  for(auto address:addresses){probe(address,address+1);probe(address-1,address);probe(address,address);}
  for(int i=0;i<10000;++i)probe(random(),random());
  ranges.clear();assert(!ranges.overlaps(0,0xffffffffu));
}
