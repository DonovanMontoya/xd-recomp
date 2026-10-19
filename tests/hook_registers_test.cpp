#include "moderngekko/mod_loader.hpp"
#include <cassert>
#include <algorithm>
#include <iostream>
static void alter(CPUState* c){c->gpr[3]=42;c->fpr[1]=1.5;c->pc=9;c->gpr[1]=11;c->gpr[2]=10;c->gpr[13]=14;c->gpr[30]=12;c->cr=13;}
int main(){
 for(bool enabled:{false,true}){
  ModernGekkoModHook hooks[]={RECOMP_HOOK(0x80004000,alter),RECOMP_HOOK_RETURN(0x80004000,alter)};
  ModernGekkoModDesc d{};d.abi_version=MODERNGEKKO_MOD_ABI_VERSION;d.cpu_abi_version=MODERNGEKKO_CPU_ABI_VERSION;d.cpu_state_size=sizeof(CPUState);
  std::copy_n("GXXE01",7,d.game_id);d.id=enabled?"xd.widescreen":"other.mod";d.version="0.3.0";d.display_name="test";d.hooks=hooks;d.num_hooks=2;
  moderngekko::ModSource src{};src.kind=moderngekko::ModSource::Kind::AttachedDescriptor;src.descriptor=&d;
  moderngekko::ModManager manager;assert(manager.Load({src},"GXXE01"));
  CPUState c{};c.pc=0x80004000;c.lr=0x80005000;c.gpr[1]=0x80800000;c.gpr[3]=7;c.fpr[1]=2.0;
  assert(!manager.Dispatch(&c,c.pc));assert(c.gpr[3]==(enabled?42u:7u));assert(c.fpr[1]==(enabled?1.5:2.0));
  assert(c.pc==0x80004000 && c.gpr[1]==0x80800000 && c.gpr[2]==0 && c.gpr[13]==0 && c.gpr[30]==(enabled?12u:0u) && c.cr==0);
  c.pc=c.lr;c.gpr[3]=8;c.fpr[1]=3.0;assert(!manager.Dispatch(&c,c.pc));
  assert(c.gpr[3]==(enabled?42u:8u) && c.fpr[1]==(enabled?1.5:3.0));assert(c.pc==c.lr && c.gpr[1]==0x80800000);
 }
 std::cout<<"Real mod dispatcher: XD argument, callee-saved, and return updates persist; stack, small-data, control registers and other mods retain upstream behavior.\n";
}
