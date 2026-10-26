#include "cpu/cpu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

void func_80001000(CPUState*);
void func_80002000(CPUState*);

unsigned char xd_direct_gate[2];
static u32 exceptions;
const u32* xd_direct_exceptions=&exceptions;
u32 xd_direct_sync_mask=0x10u;

enum {A=0x80001000u,B=0x80002000u,K=0x8000100Cu,END=0xDEAD0000u};

static CPUState start(s64 budget) {
  CPUState cpu;
  memset(&cpu,0,sizeof(cpu));
  cpu.pc=A;cpu.lr=END;cpu.cycle_budget=budget;
  return cpu;
}

static void dispatch(CPUState* cpu) {
  (cpu->pc>=B?func_80002000:func_80001000)(cpu);
}

/* Chassis-style execution: dispatch until the outer return, flushing each
   dispatch's charge like the runtime does. Returns dispatches and charge. */
static unsigned run(CPUState* cpu,s64* charge) {
  unsigned dispatches=0;*charge=0;
  while(cpu->pc!=END) {
    cpu->downcount=0;cpu->cycle_budget=1000;
    dispatch(cpu);
    *charge-=cpu->downcount;++dispatches;
  }
  cpu->downcount=0;cpu->cycle_budget=0;
  return dispatches;
}

int main(void) {
  /* Closed gates keep the original return-to-dispatcher form. */
  CPUState cpu=start(1000);
  dispatch(&cpu);
  assert(cpu.pc==B && cpu.gpr[3]==1 && cpu.lr==K);

  /* Open gates call through and resume at the continuation. */
  memset(xd_direct_gate,1,sizeof(xd_direct_gate));
  cpu=start(1000);dispatch(&cpu);
  assert(cpu.pc==END && cpu.gpr[3]==111 && cpu.lr==END);

  /* A closed caller gate stops at the continuation after the call. */
  xd_direct_gate[0]=0;
  cpu=start(1000);dispatch(&cpu);
  assert(cpu.pc==K && cpu.gpr[3]==11);
  xd_direct_gate[0]=1;

  /* A pending synchronous exception, an exhausted slice or loop budget
     returns to the dispatcher before the call. */
  exceptions=0x10u;
  cpu=start(1000);dispatch(&cpu);
  assert(cpu.pc==B && cpu.gpr[3]==1);
  exceptions=0x20u;
  cpu=start(1000);dispatch(&cpu);
  assert(cpu.pc==END && cpu.gpr[3]==111);
  exceptions=0;
  cpu=start(1);dispatch(&cpu);
  assert(cpu.pc==B && cpu.gpr[3]==1);
  cpu=start(1000);cpu.downcount=-300;dispatch(&cpu);
  assert(cpu.pc==B && cpu.gpr[3]==1);

  /* Direct and dispatcher execution reach identical state and total charge. */
  s64 direct_charge,chassis_charge;
  CPUState direct=start(1000),chassis=start(1000);
  assert(run(&direct,&direct_charge)==1);
  memset(xd_direct_gate,0,sizeof(xd_direct_gate));
  assert(run(&chassis,&chassis_charge)==3);
  assert(direct_charge==chassis_charge);
  assert(memcmp(&direct,&chassis,sizeof(direct))==0);
  puts("Direct calls: closed gates, resume, caller gate, exceptions, slice, budget and dispatcher equivalence passed.");
  return 0;
}
