#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <vector>

namespace xd::fallback {
// The runtime queries these immutable half-open ranges on every native dispatch.
// Preserve their exact union while removing duplicate and overlapping work.
template<class Range> void normalize(std::vector<Range>& ranges) {
  std::sort(ranges.begin(),ranges.end(),[](const auto& a,const auto& b){return a.start<b.start;});
  std::size_t count=0;
  for(const auto range:ranges) {
    if(range.start>=range.end)continue;
    if(count && range.start<=ranges[count-1].end)
      ranges[count-1].end=std::max(ranges[count-1].end,range.end);
    else ranges[count++]=range;
  }
  ranges.resize(count);
}

template<class Range> bool contains(const std::vector<Range>& ranges,std::uint32_t address) {
  const auto next=std::upper_bound(ranges.begin(),ranges.end(),address,
      [](std::uint32_t pc,const auto& range){return pc<range.start;});
  return next!=ranges.begin() && address<std::prev(next)->end;
}

template<class Range> bool overlaps(const std::vector<Range>& ranges,
                                   std::uint32_t start,std::uint32_t end) {
  if(start>=end)return false;
  const auto next=std::lower_bound(ranges.begin(),ranges.end(),start,
      [](const auto& range,std::uint32_t pc){return range.end<=pc;});
  return next!=ranges.end() && next->start<end;
}

// Hash 64-byte pages into 2 KiB. A negative result is exact; collisions and
// partial pages still use the original range test. Large ranges saturate the
// filter instead of allocating memory proportional to their address span.
class PageFilter {
  static constexpr std::uint32_t page_count=16384;
  std::array<std::uint64_t,page_count/64> pages{};
public:
  template<class Range> explicit PageFilter(const std::vector<Range>& ranges) {
    for(const auto& range:ranges) {
      if(range.start>=range.end)continue;
      const auto first=range.start>>6, last=(range.end-1u)>>6;
      if(last-first>=page_count-1) {
        pages.fill(~std::uint64_t{0});
        return;
      }
      for(auto page=first;page<=last;++page) {
        const auto slot=page&(page_count-1);
        pages[slot>>6]|=std::uint64_t{1}<<(slot&63u);
      }
    }
  }
  bool possible(std::uint32_t address) const {
    const auto page=(address>>6)&(page_count-1);
    return (pages[page>>6]&(std::uint64_t{1}<<(page&63u)))!=0;
  }
};
}
