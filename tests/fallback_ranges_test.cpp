#include "fallback_ranges.hpp"
#include <cassert>
#include <limits>
#include <random>

struct Range {std::uint32_t start,end;};
static bool linear(const std::vector<Range>& ranges,std::uint32_t address) {
  return std::any_of(ranges.begin(),ranges.end(),[&](auto r){return address>=r.start && address<r.end;});
}
static void check(std::vector<Range> original) {
  auto indexed=original;xd::fallback::normalize(indexed);
  const xd::fallback::PageFilter pages(indexed);
  for(std::size_t i=0;i<indexed.size();++i) {
    assert(indexed[i].start<indexed[i].end);
    if(i)assert(indexed[i-1].end<indexed[i].start);
  }
  auto probe=[&](std::uint32_t pc){
    const bool expected=linear(original,pc);
    assert(expected==xd::fallback::contains(indexed,pc));
    assert(expected==(pages.possible(pc) && xd::fallback::contains(indexed,pc)));
  };
  probe(0);probe(std::numeric_limits<std::uint32_t>::max());
  for(auto r:original)for(auto boundary:{r.start,r.end}) {
    probe(boundary);probe(boundary-1);probe(boundary+1);
  }
  std::mt19937 random(0x5844);
  for(int i=0;i<10000;++i)probe(random());
  for(std::uint32_t pc=0;pc<4096;++pc)probe(pc);
  for(std::uint32_t page=0;page<65536;page+=original.size()<10 ? 1 : 257) {
    probe(page<<16);probe((page<<16)|0xffffu);
  }
  auto again=indexed;xd::fallback::normalize(again);
  assert(again.size()==indexed.size());
  for(std::size_t i=0;i<again.size();++i)assert(again[i].start==indexed[i].start && again[i].end==indexed[i].end);
}
int main() {
  check({});check({{10,20}});
  check({{20,30},{10,20},{15,25},{10,20},{11,12},{100,100},{200,100}});
  check({{0,1},{1,0xffffffffu},{0x80000000u,0x80000101u}});
  check({{0x802af798u,0x802af8b0u},{0x800ec6dcu,0x800ec76cu},{0x800ec8e0u,0x800ec954u}});
  check({{0xfffeu,0x10001u},{0xffff0001u,0xffffffffu},{0x20000u,0x30000u}});
  // Hashed pages wrap every MiB; collisions must still use exact membership.
  check({{0xfffffu,0x100041u},{0x180000u,0x180001u},{0x40003fu,0x400041u}});
  check({{0x12345u,0x112344u}}); // All filter slots become candidates.
  std::mt19937 random(0x4743);
  for(int trial=0;trial<100;++trial) {
    std::vector<Range> ranges;
    for(int i=0;i<100;++i) {
      auto start=std::uint32_t(random()%4096);ranges.push_back({start,start+std::uint32_t(random()%200)});
      start=random();ranges.push_back({start,start|std::uint32_t(random()%4096)});
    }
    check(ranges);
  }
}
