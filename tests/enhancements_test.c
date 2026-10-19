#include "../frontend/camera.c"
#include <assert.h>
static void put32(CPUState* c,uint32_t a,uint32_t v){unsigned char* p=guest(c,a,4);assert(p);p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;}
int main(void){
 CPUState c={0};c.ram_size=24*1024*1024;c.ram=calloc(1,c.ram_size);assert(c.ram);
 battle_speed=2;in_battle=0;c.fpr[1]=2;battle_model_delta(&c);assert(c.fpr[1]==2);
 battle_begin(&c);battle_model_delta(&c);assert(c.fpr[1]==4);
 *guest(&c,0x804E6C35,1)=1;write_float(&c,0x804E6C20,2); // Real-delta mode.
 c.lr=0x801D3E80;patched_render_time(&c);assert(c.fpr[1]==4 && c.pc==c.lr);
 c.lr=0x80000004;patched_render_time(&c);assert(c.fpr[1]==2); // Menus retain normal time.
 c.gpr[3]=5;battle_wait(&c);assert(c.gpr[3]==3);c.lr=0x801EF500;battle_end(&c);
 c.gpr[5]=0x100;
 text_speed=1;c.lr=0x80109300;patched_text_time(&c);assert(c.gpr[3]==6);
 c.lr=0x80111111;patched_text_time(&c);assert(c.gpr[3]==2);
 put32(&c,0x804E8348u,0x80804000u);unsigned char* mw=guest(&c,0x80804000u,0x28);mw[1]=2;
 put32(&c,0x8080401cu,0x80804100u);unsigned char* task=guest(&c,0x80804100u,0x6c);task[0]=1;task[0x27]=127;
 text_speed=2;high_contrast=1;message_settings(&c);assert(task[0x44]==1 && task[0x24]==255 && task[0x27]==127 && c.gpr[5]==0x100);
 uint32_t rgba=0x80800000;c.gpr[4]=rgba;unsigned char* color=guest(&c,rgba,4);
 memset(color,255,4);filter_color(&c);assert(color[0]==128 && color[3]==255);filter_restore(&c);assert(color[0]==255);
 color[0]=color[1]=color[2]=0;filter_color(&c);assert(color[0]==0 && color[3]==255);
 music=30;c.gpr[3]=100;sequence_volume(&c);assert(c.gpr[3]==30);
 memset(cry_voice,255,sizeof(cry_voice));effects=50;cries=10;
 put32(&c,0x804EA638u,0x80802000u);put32(&c,0x804EA634u,0x80803000u);put32(&c,0x80803000u,2);
 unsigned char* voice=guest(&c,0x8080200Cu,2);voice[1]=15;c.gpr[4]=15;sound_begin(&c);assert(cry_ids[15]);
 c.lr=0x80186500;c.gpr[3]=123;c.gpr[4]=7;c.gpr[5]=100;effect_volume(&c);assert(c.gpr[5]==10);
 playing_sound=16;c.gpr[3]=124;c.gpr[5]=100;effect_volume(&c);assert(c.gpr[5]==50);
 c.gpr[4]=8;c.gpr[5]=100;effect_volume(&c);assert(c.gpr[5]==100); // Preserve pitch/pan.
 uint32_t work=0x80801000;put32(&c,0x804E84B0u,work);*guest(&c,work,1)=1;
 free_camera=1;in_battle=0;camera_start(&c);assert(*guest(&c,work,1)==6);
 write_float(&c,work+4,123);camera_finish(&c);assert(*guest(&c,work,1)==1);
 write_float(&c,work+4,20);camera_start(&c);assert(read_float(&c,work+4)==123);camera_finish(&c);
 *guest(&c,work,1)=4;camera_start(&c);assert(*guest(&c,work,1)==4 && !free_active);
 c.gpr[3]=0;block_player(&c);assert(c.gpr[3]==0); // Scripted cameras keep control.
 *guest(&c,work,1)=1;free_camera=0;camera_distance=1.5f;c.lr=0x80198200;c.gpr[4]=work+4;
 write_float(&c,work+4,10);write_float(&c,work+0x1c,2);
 distance_start(&c);assert(read_float(&c,work+4)==14);distance_finish(&c);assert(read_float(&c,work+4)==10);
 c.gpr[3]=0;distance_start(&c); // Invalid pointers are ignored.
 free(c.ram);puts("Gameplay clocks, text controls, audio channels, filter restoration, and field camera guards passed.");
}
