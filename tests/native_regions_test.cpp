#include "native_regions.hpp"
#include <cassert>
#include <vector>

struct Range {std::uint32_t start,end;};
int main() {
  using xd::native_regions::available;
  std::vector<Range> forced{{40,50},{200,205}};
  auto hooks=[](auto start,auto end){return start<=80 && 80<end;};
  std::vector<std::uint32_t> visits;
  auto verify=[&](auto pc){visits.push_back(pc);return (pc/16+1)*16;};
  assert(available(0,40,forced,hooks,verify));
  assert((visits==std::vector<std::uint32_t>{0,16,32}));
  visits.clear();assert(!available(39,41,forced,hooks,verify) && visits.empty());
  assert(available(50,80,forced,hooks,verify));
  assert(!available(80,81,forced,hooks,verify));
  assert(!available(50,50,forced,hooks,verify));
  assert(!available(200,100,forced,hooks,verify));
  assert(!available(0,33,forced,hooks,[](auto pc){return pc==16 ? pc : pc+16;}));
  assert(!available(0xfffffff0u,0xffffffffu,forced,hooks,[](auto pc){return pc+16;}));
  assert(available(0,16,forced,hooks,[](auto){return 16u;}));
  assert(!available(0,17,forced,hooks,[](auto pc){return pc ? pc : 16u;}));
}
