#include "backend/emitter.h"

int main(int argc,char** argv) {
  if(argc!=2)return 2;
  FILE* out=fopen(argv[1],"w");
  if(!out)return 1;
  fputs("#include \"cpu/cpu.h\"\n",out);
  for(unsigned mode=0;mode<4;++mode) {
    PPCInst instruction={0};
    instruction.op=PPC_OP_CNTLZW;instruction.rS=3;
    instruction.rA=(mode&1)?3:4;instruction.rc=(mode&2)!=0;
    fprintf(out,"void xd_clz_%u(CPUState* ctx) {\n",mode);
    emit_instruction(out,&instruction);
    fputs("}\n",out);
  }
  return fclose(out)!=0;
}
