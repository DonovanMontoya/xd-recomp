#include "../frontend/direct_calls.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cstdio>
#include <vector>

int main() {
  unsigned char gate[4]={1,1,1,1};
  const std::uint32_t zero=0,pending=0x10;
  const std::uint32_t* exceptions=&zero;
  std::uint32_t mask=0;
  XdDirectCalls calls{XD_DIRECT_CALLS_ABI,4,gate,&exceptions,&mask};
  const std::vector<std::uint32_t> starts{0x80001000,0x80002000,0x80003000,0x80004000};
  xd::direct::Gates gates;

  // Mismatched descriptors stay detached; attaching closes stale gates.
  XdDirectCalls wrong=calls;wrong.abi=0;
  assert(!gates.attach(&wrong,starts) && !gates.attached());
  assert(!gates.attach(&calls,{0x80001000}));
  assert(!gates.attach(nullptr,starts));
  assert(gates.attach(&calls,starts));
  for(auto g:gate)assert(g==0);

  // Gates open only for eligible, verified chunks and publish the exception word.
  std::vector<bool> verified{true,true,false,true};
  auto eligible=[](std::uint32_t i){return i!=1;};
  auto is_verified=[&](std::uint32_t i){return static_cast<bool>(verified[i]);};
  gates.refresh(&pending,0x10,eligible,is_verified);
  assert(exceptions==&pending && mask==0x10);
  assert(gate[0]==1 && gate[1]==0 && gate[2]==0 && gate[3]==1);

  // Verification changes track eligibility; refresh is idle until invalidated.
  gates.set_verified(2,true);assert(gate[2]==1);
  gates.set_verified(1,true);assert(gate[1]==0);
  gates.set_verified(3,false);assert(gate[3]==0);
  gates.set_verified(99,true);
  verified={true,true,true,true};
  gates.refresh(&zero,0,[](std::uint32_t){return true;},is_verified);
  assert(gate[1]==0 && gate[3]==0 && exceptions==&pending);

  // Blocking finds the containing chunk, including boundaries.
  gates.block(0x80002FFC);assert(gate[1]==0);
  gates.block(0x80003000);assert(gate[2]==0);
  gates.block(0x80000FFF);gates.block(0xFFFFFFFF);assert(gate[0]==1 && gate[3]==0);
  gates.set_verified(2,true);assert(gate[2]==0);

  // Invalidation closes everything and lets a full recompute reopen gates.
  gates.invalidate();
  for(auto g:gate)assert(g==0);
  gates.refresh(&zero,0,[](std::uint32_t){return true;},is_verified);
  for(auto g:gate)assert(g==1);
  assert(exceptions==&zero && mask==0);

  gates.detach();
  for(auto g:gate)assert(g==0);
  assert(!gates.attached());
  gates.set_verified(0,true);gates.block(0x80001000);gates.invalidate();
  assert(gate[0]==0);
  std::puts("Direct-call gates: attach checks, eligibility, verification, blocking, invalidation and detach passed.");
}
