#pragma once
#include <array>
#include <cstdint>
#include <algorithm>
#include <vector>

namespace xd {
// A negative result is exact. Collisions take the original map lookup path.
// Dynamic return addresses are checked separately by the dispatcher.
class HookAddressFilter {
  std::array<std::uint64_t,64> bits{};
public:
  void clear(){bits.fill(0);}
  void add(std::uint32_t address) {
    const auto slot=(address>>2)&4095u;
    bits[slot>>6]|=std::uint64_t{1}<<(slot&63u);
  }
  bool possible(std::uint32_t address) const {
    const auto slot=(address>>2)&4095u;
    return (bits[slot>>6]&(std::uint64_t{1}<<(slot&63u)))!=0;
  }
};

// Immutable between load/unload: range queries avoid walking unordered maps.
class HookRangeIndex {
  std::vector<std::uint32_t> addresses;
public:
  void clear(){addresses.clear();}
  void add(std::uint32_t address){addresses.push_back(address);}
  void finalize(){
    std::sort(addresses.begin(),addresses.end());
    addresses.erase(std::unique(addresses.begin(),addresses.end()),addresses.end());
  }
  bool overlaps(std::uint32_t start,std::uint32_t end) const {
    if(start>=end)return false;
    const auto next=std::lower_bound(addresses.begin(),addresses.end(),start);
    return next!=addresses.end() && *next<end;
  }
};
}
