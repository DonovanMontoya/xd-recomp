#pragma once
#include "moderngekko/cpu_state.h"
// Opt-in for the pinned XD enhancement descriptor only. Argument registers and
// the callee-saved r14-r31 (caller locals at an instruction hook) may change.
// Stack, small-data bases, control flow and status registers stay under
// runtime ownership.
inline void xd_restore_hook(CPUState* state,const CPUState& saved,bool arguments) {
  if(!arguments){*state=saved;return;}
  CPUState changed=*state;*state=saved;
  {
    for(int i=3;i<=10;i++)state->gpr[i]=changed.gpr[i];
    for(int i=14;i<=31;i++)state->gpr[i]=changed.gpr[i];
    for(int i=1;i<=8;i++){state->fpr[i]=changed.fpr[i];state->ps1[i]=changed.ps1[i];}
  }
}
