#pragma once
#include "fallback_ranges.hpp"

namespace xd::native_regions {
inline constexpr std::uint32_t query_address=0xfffffffcu;
inline constexpr std::uint8_t pending=0xfeu,handled=0xffu;

// Reject intercepted/forced regions and require verification of every covered
// chunk. A bad or non-progressing verifier fails closed, including wraparound.
template<class Range,class Intercepts,class Verify>
bool available(std::uint32_t start,std::uint32_t end,
               const std::vector<Range>& forced,Intercepts intercepts,Verify verify) {
  if(start>=end || fallback::overlaps(forced,start,end) || intercepts(start,end))
    return false;
  for(auto pc=start;pc<end;) {
    const auto next=verify(pc);
    if(next<=pc)return false;
    if(next>=end)return true;
    pc=next;
  }
  return false;
}
}
