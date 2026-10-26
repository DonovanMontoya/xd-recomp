#include "cpu/cpu.h"
#include "native_services.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned calls;
static bool intercept(CPUState* cpu,u32 address) {
  assert(address==0x800ab564u && cpu->pc==address);
  ++calls;cpu->gpr[3]=77;cpu->pc=cpu->lr;return true;
}
static bool observe(CPUState* cpu,u32 address) {
  assert(address==0x800ab564u && cpu->pc==address);
  ++calls;cpu->gpr[3]=77;return false;
}
static u64 read_external(CPUState* cpu,u32 address,u8 size) {
  assert(address==0x800000d4u && size==4);
  assert(cpu->pc==0x800ab568u && cpu->gpr[3]==0x80000000u);
  ++calls;return 0x81234567;
}
int main(void) {
  unsigned char ram[4096]={0};
  CPUState cpu={0},expected;
  cpu.ram=ram;cpu.ram_size=sizeof(ram);cpu.lr=0x81234567;cpu.downcount=-9;
  write_be32(ram+0xd4,0x80876543);
  for(unsigned i=0;i<1000;++i) {
    for(unsigned r=0;r<32;++r)cpu.gpr[r]=i*1234567u+r;
    cpu.cr=i*53;cpu.xer=i*0x81818181u;cpu.pc=0;
    expected=cpu;expected.gpr[3]=0x80876543;expected.pc=cpu.lr&~3u;expected.downcount-=3;
    assert(xd_native_service(&cpu,0x800ab564u));
    assert(!memcmp(&cpu,&expected,sizeof(cpu)));
  }
  expected=cpu;assert(!xd_native_service(&cpu,0x800ab568u));
  assert(!memcmp(&cpu,&expected,sizeof(cpu)) && calls==0);
  cpu.host_call=intercept;expected=cpu;expected.pc=cpu.lr;expected.gpr[3]=77;
  assert(xd_native_service(&cpu,0x800ab564u) && calls==1);
  assert(!memcmp(&cpu,&expected,sizeof(cpu)));
  cpu.host_call=observe;expected=cpu;expected.pc=cpu.lr&~3u;expected.gpr[3]=0x80876543;expected.downcount-=3;
  assert(xd_native_service(&cpu,0x800ab564u) && calls==2);
  assert(!memcmp(&cpu,&expected,sizeof(cpu)));
  cpu.ram=NULL;cpu.ram_size=0;cpu.host_call=NULL;cpu.external_read=read_external;
  expected=cpu;expected.pc=cpu.lr&~3u;expected.gpr[3]=0x81234567;expected.downcount-=3;
  assert(xd_native_service(&cpu,0x800ab564u) && calls==3);
  assert(!memcmp(&cpu,&expected,sizeof(cpu)));
  puts("Native context service: full-state preservation, interception, observation and external memory passed.");
}
