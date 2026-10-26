#include "cpu/cpu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

void xd_clz_0(CPUState*);
void xd_clz_1(CPUState*);
void xd_clz_2(CPUState*);
void xd_clz_3(CPUState*);

static void check(u32 input) {
  void (*functions[])(CPUState*)={xd_clz_0,xd_clz_1,xd_clz_2,xd_clz_3};
  u32 count=0;
  while(count<32 && !(input&(0x80000000u>>count)))++count;
  for(unsigned mode=0;mode<4;++mode)for(unsigned so=0;so<2;++so) {
    CPUState actual,expected;
    memset(&actual,0xa5,sizeof(actual));
    actual.gpr[3]=input;actual.cr=0xa579bdf0u;actual.xer=so<<31;
    memcpy(&expected,&actual,sizeof(actual));
    expected.gpr[(mode&1)?3:4]=count;
    if(mode&2)expected.cr=(expected.cr&0x0fffffffu)|(((count?4u:2u)|so)<<28);
    functions[mode](&actual);
    assert(memcmp(&actual,&expected,sizeof(actual))==0);
  }
}
int main(void) {
  check(0);check(0xffffffffu);
  for(unsigned bit=0;bit<32;++bit) {
    u32 value=1u<<bit;check(value);check(value-1);check(value+1);
  }
  u32 random=0x5844434cu;
  for(unsigned i=0;i<20000;++i) {
    random^=random<<13;random^=random>>17;random^=random<<5;check(random);
  }
  puts("Emitted count-leading-zeros: zero, bit boundaries, random inputs, register aliasing and CR/XER preservation passed.");
}
