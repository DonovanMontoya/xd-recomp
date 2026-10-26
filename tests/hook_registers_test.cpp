#include "moderngekko/mod_loader.hpp"
#include <cassert>
#include <algorithm>
#include <iostream>
static int starts,entries,returns;
static void start(CPUState*){++starts;}
static void entry(CPUState*){++entries;}
static void returning(CPUState*){++returns;}
static void replacement(CPUState* c){moderngekko_mod_return_u32(c,77);}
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
 // First unhooked dispatch still fires runtime_start. A filter collision must
 // not invent a hook; return addresses need not occur in the static filter.
 ModernGekkoModHook h[]={RECOMP_HOOK(0x80004000,entry),RECOMP_HOOK_RETURN(0x80004000,returning)};
 ModernGekkoModPatch patches[]={RECOMP_PATCH(0x80007000,replacement)};
 ModernGekkoModCallback callbacks[]={RECOMP_CALLBACK("*","runtime_start",start)};
 ModernGekkoModDesc d{};d.abi_version=MODERNGEKKO_MOD_ABI_VERSION;d.cpu_abi_version=MODERNGEKKO_CPU_ABI_VERSION;d.cpu_state_size=sizeof(CPUState);
 std::copy_n("GXXE01",7,d.game_id);d.id="other.mod";d.version="1.0.0";d.display_name="test";d.hooks=h;d.num_hooks=2;d.callbacks=callbacks;d.num_callbacks=1;
 d.patches=patches;d.num_patches=1;
 moderngekko::ModSource src{};src.kind=moderngekko::ModSource::Kind::AttachedDescriptor;src.descriptor=&d;
 moderngekko::ModManager manager;assert(manager.Load({src},"GXXE01"));
 CPUState c{};c.gpr[1]=0x80800000;c.lr=0x80005004;
 assert(!manager.Dispatch(&c,0x80006004) && starts==1);
 assert(!manager.Dispatch(&c,0x80008000) && starts==1 && entries==0);
 assert(!manager.HandlesAddress(0x80008000));
 assert(!manager.HandlesRange(0x80004000,0x80004000));
 assert(!manager.HandlesRange(0x80004001,0x80005000));
 assert(manager.HandlesRange(0x80003fff,0x80004001));
 assert(!manager.HandlesRange(0x80003fff,0x80004000));
 assert(manager.HandlesRange(0x80007000,0x80007001));
 assert(manager.HandlesAddress(0x80007000));
 assert(manager.Dispatch(&c,0x80007000) && c.gpr[3]==77 && c.pc==c.lr);
 assert(!manager.Dispatch(&c,0x80004000) && entries==1);
 assert(manager.HandlesAddress(c.lr));
 assert(manager.HandlesRange(c.lr,c.lr+1));
 c.gpr[1]-=16;assert(!manager.Dispatch(&c,c.lr) && returns==0);
 c.gpr[1]+=16;assert(!manager.Dispatch(&c,c.lr) && returns==1);
 assert(!manager.HandlesAddress(c.lr));
 assert(!manager.HandlesRange(c.lr,c.lr+1));
 // Nested returns retain the upstream last-in/first-out dispatch rule.
 c.lr=0x80006004;assert(!manager.Dispatch(&c,0x80004000) && entries==2);
 c.gpr[1]-=16;c.lr=0x80006008;
 assert(!manager.Dispatch(&c,0x80004000) && entries==3);
 assert(manager.HandlesAddress(0x80006004));
 assert(!manager.Dispatch(&c,0x80006004) && returns==1);
 assert(!manager.Dispatch(&c,0x80006008) && returns==2);
 c.gpr[1]+=16;assert(!manager.Dispatch(&c,0x80006004) && returns==3);
 manager.Unload();assert(!manager.HandlesAddress(0x80004000));
 assert(!manager.HandlesRange(0,0xffffffffu));
 d.num_hooks=0;assert(manager.Load({src},"GXXE01"));
 assert(!manager.Dispatch(&c,0x80004000) && starts==2 && entries==3);
 std::cout<<"Real mod dispatcher: XD argument, callee-saved, and return updates persist; stack, small-data, control registers and other mods retain upstream behavior.\n";
}
