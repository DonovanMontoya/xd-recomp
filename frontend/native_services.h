#pragma once
#include <stdint.h>

/* Retail USA OSGetCurrentContext. The caller supplies CPUState and the same
 * memory helper used by generated code. Keep host interception before the
 * original routine's register/memory effects and preserve its cycle charge. */
static inline int xd_native_service(CPUState* cpu,uint32_t address) {
  if(address!=0x800ab564u)return 0;
  cpu->pc=address;
  if(cpu->host_call && cpu->host_call(cpu,address))return 1;
  cpu->downcount-=3;
  cpu->gpr[3]=0x80000000u;
  cpu->pc=0x800ab568u;
  cpu->gpr[3]=mem_read32(cpu,0x800000d4u);
  cpu->pc=cpu->lr&~3u;
  return 1;
}
