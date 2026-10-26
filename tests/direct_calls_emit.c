#include "backend/emitter.h"

/* Two chunks: A saves lr, calls B with bl, resumes and returns; B returns. */
int main(int argc,char** argv) {
  if(argc!=2)return 2;
  FILE* out=fopen(argv[1],"w");
  if(!out)return 1;
  static const u32 starts[]={0x80001000u,0x80002000u};
  const u32 a[]={0x7C0802A6u,0x38600001u,0x48000FF9u,0x38630064u,0x7C0803A6u,0x4E800020u};
  const u32 b[]={0x3863000Au,0x4E800020u};
  PPCInst first[6],second[2];
  for(unsigned i=0;i<6;++i)first[i]=ppc_decode(a[i],starts[0]+4u*i);
  for(unsigned i=0;i<2;++i)second[i]=ppc_decode(b[i],starts[1]+4u*i);
  emit_header(out);
  emit_footer(out);
  emit_set_chunk_table(starts,2);
  int ok=emit_function(out,first,6,starts[0])&&emit_function(out,second,2,starts[1]);
  emit_set_chunk_table(NULL,0);
  return fclose(out)!=0||!ok;
}
