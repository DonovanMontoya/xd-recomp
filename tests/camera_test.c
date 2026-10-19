#include "../frontend/camera.c"
#include <assert.h>
#include <stdlib.h>
static void write32(CPUState* c,uint32_t a,uint32_t v) {
    unsigned char* p=guest(c,a,4);assert(p);p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;
}
int main(void) {
    CPUState cpu={0};cpu.ram_size=24*1024*1024;cpu.ram=calloc(1,cpu.ram_size);assert(cpu.ram);
    uint32_t camera=0x80800000,object=0x80801000;
    write32(&cpu,camera+8,object);*guest(&cpu,object+0x50,1)=1;
    write_float(&cpu,object+0x10,640);write_float(&cpu,object+0x18,480);
    write_float(&cpu,object+0x40,35);write_float(&cpu,object+0x44,1.18f);
    cpu.gpr[3]=camera;before_perspective(&cpu);
    assert(fabsf(read_float(&cpu,object+0x44)-1.18f*4/3)<.00001f);
    assert(read_float(&cpu,object+0x40)==35);assert(*guest(&cpu,camera+2,1)==1);
    before_perspective(&cpu);assert(fabsf(read_float(&cpu,object+0x44)-1.18f*4/3)<.00001f);
    write_float(&cpu,object+0x44,1.18f);write_float(&cpu,object+0x10,200);
    before_perspective(&cpu);assert(read_float(&cpu,object+0x44)==1.18f);
    write_float(&cpu,object+0x10,640);*guest(&cpu,object+0x50,1)=3;
    before_perspective(&cpu);assert(read_float(&cpu,object+0x44)==1.18f);
    *guest(&cpu,object+0x50,1)=1;write32(&cpu,0x804EAEE0,camera);
    before_camera_update(&cpu);assert(fabsf(read_float(&cpu,object+0x44)-1.18f*4/3)<.00001f);
    // Menu previews use the same 4:3 safe area as the text, including scissor.
    cpu.gpr[3]=camera;cpu.pc=0x801142C0;
    write_float(&cpu,object+0x0c,32);write_float(&cpu,object+0x10,288);
    *guest(&cpu,camera+0x123,1)=4;
    unsigned char* clip=guest(&cpu,object+0x1c,4);clip[0]=0;clip[1]=32;clip[2]=1;clip[3]=32;
    setenv("XD_WIDESCREEN","1",1);
    after_menu_viewport(&cpu);
    assert(read_float(&cpu,object+0x0c)==104 && read_float(&cpu,object+0x10)==296);
    assert((((unsigned)clip[0]<<8)|clip[1])==104 && (((unsigned)clip[2]<<8)|clip[3])==296);
    cpu.pc=0x80000004;after_menu_viewport(&cpu);
    assert(read_float(&cpu,object+0x0c)==104 && read_float(&cpu,object+0x10)==296);
    cpu.gpr[3]=0;before_perspective(&cpu);
    uint32_t video=0x804E6BA8u;
    unsigned char* state=guest(&cpu,video,0xa8);
    state[0x59]=60;state[0x8d]=1;state[0x8c]=1;
    write32(&cpu,video+0x88,1);write_float(&cpu,video+0x78,1.75f);
    before_retrace_60fps(&cpu);
    assert(read32(&cpu,video+0x88)==0 && state[0x8c]==0 && state[0x8d]==1);
    assert(read_float(&cpu,video+0x78)==1.75f); // Real delta must not be changed.
    state[0x59]=50;write32(&cpu,video+0x88,1);before_retrace_60fps(&cpu);
    assert(read32(&cpu,video+0x88)==1); // Reject a different VI mode.
    cpu.gpr[3]=1;request_60fps(&cpu);assert(cpu.gpr[3]==0);
    setenv("XD_WIDESCREEN","0",1);setenv("XD_60FPS","1",1);
    assert(moderngekko_get_mod()->num_hooks==2);
    setenv("XD_WIDESCREEN","1",1);assert(moderngekko_get_mod()->num_hooks==5);
    setenv("XD_60FPS","0",1);assert(moderngekko_get_mod()->num_hooks==3);
    setenv("XD_WIDESCREEN","0",1);assert(moderngekko_get_mod()->num_hooks==0);
    free(cpu.ram);
}
