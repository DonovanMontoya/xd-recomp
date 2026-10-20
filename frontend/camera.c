/* Retail USA GXXE01 camera layout, verified against the matching symbol map.
 * Modify camera data before the original native routines run; never patch code.
 */
#define _POSIX_C_SOURCE 200809L /* setenv */
#include "moderngekko/mod_abi.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int option(const char*,int,int,int);
static unsigned char* guest(CPUState* cpu, uint32_t address, uint32_t size) {
    if ((address & 0xFE000000u) != 0x80000000u) return NULL;
    uint32_t offset=address & 0x01FFFFFFu;
    if (!cpu->ram || offset>cpu->ram_size || size>cpu->ram_size-offset) return NULL;
    return cpu->ram+offset;
}
static uint32_t read32(CPUState* cpu,uint32_t address) {
    unsigned char* p=guest(cpu,address,4);
    return p?((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]:0;
}
static float read_float(CPUState* cpu,uint32_t address) {
    uint32_t bits=read32(cpu,address);float result;memcpy(&result,&bits,4);return result;
}
static void write_float(CPUState* cpu,uint32_t address,float value) {
    unsigned char* p=guest(cpu,address,4);uint32_t bits;memcpy(&bits,&value,4);
    if(p){p[0]=bits>>24;p[1]=bits>>16;p[2]=bits>>8;p[3]=bits;}
}
static void widen(CPUState* cpu,uint32_t camera) {
    if(!guest(cpu,camera,0x124))return;
    uint32_t object=read32(cpu,camera+8);
    unsigned char* type=guest(cpu,object+0x50,1);
    if(!type || *type!=1)return;
    // Perspective portraits and other small viewports retain their original FOV.
    float left=read_float(cpu,object+0x0c),right=read_float(cpu,object+0x10);
    float top=read_float(cpu,object+0x14),bottom=read_float(cpu,object+0x18);
    if(fabsf(left)>1 || fabsf(top)>1 || right-left<600 || bottom-top<400)return;
    float aspect=read_float(cpu,object+0x44);
    // Only widen the two original full-screen camera aspects. Already widened
    // values are left alone, including on later frames and after state loads.
    if(fabsf(aspect-1.18f)>.001f && fabsf(aspect-4.0f/3.0f)>.001f)return;
    write_float(cpu,object+0x44,aspect*(4.0f/3.0f));
    unsigned char* dirty=guest(cpu,camera+2,1);if(dirty)*dirty=1;
    static int reported=0;
    if(!reported++){fprintf(stderr,"[xd-wide] native full-screen camera widened; original vertical FOV preserved\n");}
}
static void before_camera_update(CPUState* cpu){widen(cpu,read32(cpu,0x804EAEE0u));}
static void before_perspective(CPUState* cpu){widen(cpu,cpu->gpr[3]);}
static void after_menu_viewport(CPUState* cpu) {
    // GScameraSetViewport is a leaf routine and preserves r3. Its original
    // disassembly confirms the return PC identifies the two menu-model callers.
    uint32_t pc=cpu->pc;
    if(!((pc>=0x80113AE0u && pc<0x80113D54u) ||
         (pc>=0x801141F0u && pc<0x80114420u)))return;
    uint32_t camera=cpu->gpr[3];
    if(!guest(cpu,camera,0x124))return;
    uint32_t object=read32(cpu,camera+8);
    if(!guest(cpu,object,0x54))return;
    float left=read_float(cpu,object+0x0c),right=read_float(cpu,object+0x10);
    if(!isfinite(left) || !isfinite(right) || right<=left)return;
    // Apply the same centered 4:3 safe area as the flat UI. Adjusting the
    // viewport, rather than the model's aspect, preserves camera fitting.
    const char* wide=getenv("XD_WIDESCREEN");float scale=option("UiScale",100,80,120)/100.0f;
    float xscale=scale*(wide && strcmp(wide,"1")==0?.75f:1.0f);
    float shift=0;
    if(option("UiEdges",0,0,1) && wide && strcmp(wide,"1")==0) {
        float center=(left+right)*.5f;if(center<240)shift=-38.4f;else if(center>400)shift=38.4f;
    }
    write_float(cpu,object+0x0c,320+(left-320)*xscale+shift);
    write_float(cpu,object+0x10,320+(right-320)*xscale+shift);
    for(int offset=0x14;offset<=0x18;offset+=4)write_float(cpu,object+offset,240+(read_float(cpu,object+offset)-240)*scale);
    if(*guest(cpu,camera+0x123,1)&4) {
        unsigned char* clip=guest(cpu,object+0x1c,8);
        for(int i=0;i<8;i+=2) {
            unsigned original=((unsigned)clip[i]<<8)|clip[i+1];
            float center=i<4?320:240;
            unsigned adjusted=(unsigned)lroundf(fmaxf(0,center+((float)original-center)*(i<4?xscale:scale)+(i<4?shift:0)));
            clip[i]=adjusted>>8;clip[i+1]=adjusted;
        }
    }
}
/* XD's own debug menu selects 60 Hz with lockRate=0. Keep real elapsed-time
 * accounting and the VI clock intact; this changes presentation cadence only.
 * lockCount must also be cleared after loading a state captured at 30 Hz.
 */
static void request_60fps(CPUState* cpu) { cpu->gpr[3]=0; }
static void before_retrace_60fps(CPUState* cpu) {
    const uint32_t video=0x804E6BA8u;
    unsigned char* state=guest(cpu,video,0xa8);
    if(!state || state[0x59]!=60 || state[0x8d]!=1)return;
    memset(state+0x88,0,5); // lockRate (s32), lockCount (u8); retain lockActive.
}
/* Optional enhancements use arguments/data, never modify guest instructions. */
static int option(const char* name,int fallback,int lo,int hi) {
    char key[80];snprintf(key,sizeof(key),"XD_%s",name);const char* raw=getenv(key);
    if(!raw)return fallback;char* end;long v=strtol(raw,&end,10);
    return *end?fallback:v<lo?lo:v>hi?hi:(int)v;
}
static void report(unsigned bit,const char* name){static unsigned reported;if(!(reported&bit)){reported|=bit;fprintf(stderr,"[xd-active] %s\n",name);}}
static int battle_speed,text_speed,skip_logos,music=100,effects=100,cries=100;
static int reduce_flash,reduce_shake,high_contrast,free_camera,sensitivity=100;
static float camera_distance=1.0f;
static int in_battle,free_active;
static uint32_t free_work,free_scene;static unsigned char free_type,free_position[24];
static int battle_active(CPUState* c){unsigned char* enabled=guest(c,0x804EB696u,1);return in_battle || (enabled && *enabled==1);}
static float battle_factor(void){return battle_speed==1?1.5f:battle_speed==2?2.0f:1.0f;}
static void battle_begin(CPUState* c){(void)c;in_battle=1;report(1,"battle clock");}
static void battle_end(CPUState* c){if(c->lr>=0x801EEFC4u && c->lr<0x801EF584u)in_battle=0;}
static void battle_model_delta(CPUState* c){if(battle_active(c)){c->fpr[1]*=battle_factor();report(4096,"battle visual delta scaled");}}
static void battle_wait(CPUState* c){c->gpr[3]=(uint32_t)ceilf(c->gpr[3]/battle_factor());}
static float original_render_time(CPUState* c) {
    if(read32(c,0x804EBCBCu))return 0;
    unsigned char* state=guest(c,0x804E6BA8u,0xa8);if(!state)return 0;
    return state[0x8d]==1?read_float(c,0x804E6C20u):(float)(read32(c,0x804E6C30u)+1u);
}
static void patched_render_time(CPUState* c){
    c->fpr[1]=original_render_time(c);
    if(battle_active(c) && c->lr>=0x801D3E6Cu && c->lr<0x801D3FECu)c->fpr[1]*=battle_factor();
    c->pc=c->lr;
}
static void patched_text_time(CPUState* c){
    unsigned char* paused=guest(c,0x804EA6D0u,1);
    c->gpr[3]=paused && *paused?0:(uint32_t)(.5f+original_render_time(c));
    if(text_speed==1 && c->lr>=0x801092B0u && c->lr<0x80109F30u)c->gpr[3]*=3;
    c->pc=c->lr;
}
static void patched_seconds(CPUState* c){
    unsigned char* paused=guest(c,0x804EA6D0u,1);unsigned char* rate=guest(c,0x804E6C01u,1);
    c->fpr[1]=paused && *paused?0:rate && *rate?original_render_time(c)/(*rate):0;
    if(c->lr>=0x80086B00u && c->lr<0x80087C00u)c->fpr[1]*=30;
    c->pc=c->lr;
}
static void message_settings(CPUState* c){
    uint32_t system=read32(c,0x804E8348u);unsigned char* mw=guest(c,system,0x28);if(!mw)return;
    unsigned count=((unsigned)mw[0]<<8)|mw[1];if(count>128)return;
    uint32_t tasks=read32(c,system+0x1c);if(!guest(c,tasks,count*0x6c))return;
    for(unsigned i=0;i<count;i++) {
        unsigned char* task=guest(c,tasks+i*0x6c,0x6c);if(!task || !task[0])continue;
        if(text_speed==2){task[0x44]=1;report(2,"instant dialogue task");}
        if(high_contrast){task[0x24]=task[0x25]=task[0x26]=255;report(512,"high contrast dialogue task");}
    }
}
static void logo_wait(CPUState* c){c->fpr[1]=0;report(4,"quick logo waits");}
static void logo_movie(CPUState* c){
    uint32_t id=c->gpr[3];if(id!=0x7D9u && id!=0x7DAu)return;
    uint32_t list=read32(c,0x804EB75Cu),count=read32(c,0x804EB758u);
    if(count>16)return;
    for(uint32_t i=0;i<count;i++) {
        uint32_t m=list+i*0x20;unsigned char* p=guest(c,m,0x20);
        // State 9 means decoder/audio resources are fully initialized. State 10
        // is the movie player's own stop path, which performs normal cleanup.
        if(p && read32(c,m)==9 && read32(c,m+8)==id) {
            p[0]=p[1]=p[2]=0;p[3]=10;report(8,"startup movie skipped with normal stop path");
        }
    }
}
static unsigned char cry_ids[65536];
static uint32_t playing_sound,cry_voice[64],cry_table;static unsigned cry_cursor;
static void sound_begin(CPUState* c){
    playing_sound=c->gpr[4];
    uint32_t base=read32(c,0x804EA638u),count=read32(c,read32(c,0x804EA634u));
    if(base!=cry_table && count>0 && count<=2048 && guest(c,base,count*292)) {
        memset(cry_ids,0,sizeof(cry_ids));
        for(uint32_t i=0;i<count;i++) {
            unsigned char* p=guest(c,base+i*292+12,2);
            if(p)cry_ids[((unsigned)p[0]<<8)|p[1]]=1;
        }
        cry_table=base;
    }
}
static void sequence_volume(CPUState* c){report(16,"music volume");c->gpr[3]=c->gpr[3]*music/100;}
static void stream_volume(CPUState* c){c->gpr[3]=c->gpr[3]*music/100;}
static void effect_volume(CPUState* c){
    if(c->gpr[4]!=7)return;
    if(c->lr>=0x801864C0u && c->lr<0x80186560u) {
        for(unsigned i=0;i<64;i++)if(cry_voice[i]==c->gpr[3])cry_voice[i]=~0u;
        if(playing_sound<sizeof(cry_ids) && cry_ids[playing_sound])cry_voice[cry_cursor++%64]=c->gpr[3];
    }
    int is_cry=0;
    for(unsigned i=0;i<64;i++)if(cry_voice[i]==c->gpr[3])is_cry=1;
    int volume=is_cry?cries:effects;
    c->gpr[5]=c->gpr[5]*volume/100;report(is_cry?32:64,is_cry?"cry volume":"effects volume");
}
static void shake(CPUState* c){c->gpr[4]=0;report(128,"camera shake disabled");}
/* Paired hooks restore source values, so repeated renders never compound changes.
 * The functions between each pair do not call themselves recursively. */
static uint32_t color_address;static unsigned char color_saved[4];
static void filter_color(CPUState* c){
    unsigned char* p=guest(c,c->gpr[4],4);color_address=0;
    if(!p || p[0]+p[1]+p[2]<600)return;
    report(256,"bright filter reduced");color_address=c->gpr[4];memcpy(color_saved,p,4);
    for(int i=0;i<3;i++)p[i]=(unsigned)p[i]*128/255;
}
static void filter_restore(CPUState* c){unsigned char* p=guest(c,color_address,4);if(p)memcpy(p,color_saved,4);color_address=0;}
static void camera_scene(CPUState* c){if(c->gpr[3]!=free_scene){free_scene=c->gpr[3];free_work=0;}}
static void camera_start(CPUState* c){
    uint32_t w=read32(c,0x804E84B0u);unsigned char* p=guest(c,w,0x1c4);
    free_active=0;
    if(!p || p[1] || battle_active(c) || !free_camera || (p[0]!=0 && p[0]!=1 && p[0]!=2 && p[0]!=5 && p[0]!=7))return;
    free_type=p[0];p[0]=6;free_active=1;report(1024,"field free camera");
    if(free_work==w)memcpy(p+4,free_position,24);free_work=w;
}
static void camera_finish(CPUState* c){
    unsigned char* p=guest(c,free_work,0x1c4);
    if(free_active && p){memcpy(free_position,p+4,24);p[0]=free_type;}
    free_active=0;
}
static void block_player(CPUState* c){uint32_t w=read32(c,0x804E84B0u);unsigned char* p=guest(c,w,1);
    if(free_camera && !battle_active(c) && p && guest(c,w,2) && !p[1] && (*p<=2 || *p==5 || *p==7))c->gpr[3]=1;}
static void camera_stick(CPUState* c){
    if(c->pc>=0x80199248u && c->pc<0x80199BE4u) {
        int value=(int8_t)c->gpr[3];value=value*sensitivity/100;
        c->gpr[3]=(uint8_t)(value<-127?-127:value>127?127:value);
    }
}
static uint32_t eye_source;static unsigned char eye_saved[12];
static void distance_start(CPUState* c){
    eye_source=0;
    if(free_active || battle_active(c) || c->lr<0x80198100u || c->lr>=0x80198CCCu)return;
    uint32_t w=read32(c,0x804E84B0u);unsigned char* wp=guest(c,w,0x1c4);
    unsigned char* p=guest(c,c->gpr[4],12);
    if(!wp || !p || (wp[0]!=0 && wp[0]!=1 && wp[0]!=2 && wp[0]!=5 && wp[0]!=7))return;
    report(2048,"field camera distance");eye_source=c->gpr[4];memcpy(eye_saved,p,12);
    for(int i=0;i<3;i++) {
        float t=read_float(c,w+0x1c+i*4)+read_float(c,w+0x28+i*4);
        float e=read_float(c,eye_source+i*4);
        if(isfinite(t) && isfinite(e))write_float(c,eye_source+i*4,t+(e-t)*camera_distance);
    }
}
static void distance_finish(CPUState* c){unsigned char* p=guest(c,eye_source,12);if(p)memcpy(p,eye_saved,12);eye_source=0;}
static const ModernGekkoModHook camera_hooks[]={
    RECOMP_HOOK(0x800EB51Cu,before_camera_update),
    RECOMP_HOOK(0x800EC6DCu,before_perspective),
    RECOMP_HOOK_RETURN(0x800EC8E0u,after_menu_viewport)
};
static ModernGekkoModHook hooks[80];
static ModernGekkoModPatch patches[16];
static ModernGekkoModDesc descriptor={
    .abi_version=MODERNGEKKO_MOD_ABI_VERSION,
    .cpu_abi_version=MODERNGEKKO_CPU_ABI_VERSION,
    .cpu_state_size=sizeof(CPUState),
    .game_id="GXXE01",.id="xd.widescreen",.version="0.3.0",
    .display_name="XD enhancements",.hooks=hooks,.patches=patches
};
#include "gameplay.c"
#include "camera_ranges.h"

/* Select from the actual descriptor, including Companion battle tracking.
 * Return hooks need both the entry and the caller/return PC observable. */
static void camera_interpret(void){
    for(size_t i=0;i<sizeof(camera_ranges)/sizeof(camera_ranges[0]);i++){
        uint32_t address=camera_ranges[i].address;int enabled=0;
        for(unsigned j=0;j<descriptor.num_hooks;j++)enabled|=hooks[j].address==address;
        for(unsigned j=0;j<descriptor.num_patches;j++)enabled|=patches[j].address==address;
        if(enabled)interpret(camera_ranges[i].ranges);
    }
    if(*interpreted){
        const char* existing=getenv("STATICRECOMP_FALLBACK_RANGES");
        size_t n=(existing?strlen(existing):0)+strlen(interpreted)+2;
        char* ranges=malloc(n);
        if(!ranges){fprintf(stderr,"[xd-enhancements] cannot allocate observation ranges\n");abort();}
        snprintf(ranges,n,"%s%s%s",existing?existing:"",existing && *existing?",":"",interpreted);
#ifdef _WIN32
        int error=_putenv_s("STATICRECOMP_FALLBACK_RANGES",ranges);
#else
        int error=setenv("STATICRECOMP_FALLBACK_RANGES",ranges,1);
#endif
        if(error){free(ranges);abort();}
        free(ranges);
    }
}
MODERNGEKKO_MOD_EXPORT const ModernGekkoModDesc* moderngekko_get_mod(void){
    descriptor.num_hooks=0;descriptor.num_patches=0;interpreted[0]=0;
    const char* wide=getenv("XD_WIDESCREEN");
    const char* fps=getenv("XD_60FPS");
    if(wide && strcmp(wide,"1")==0) {
        memcpy(hooks,camera_hooks,sizeof(camera_hooks));descriptor.num_hooks=3;
    }
    if((!wide || strcmp(wide,"1")!=0) && (option("UiScale",100,80,120)!=100 || option("UiEdges",0,0,1)))
        hooks[descriptor.num_hooks++]=(ModernGekkoModHook)RECOMP_HOOK_RETURN(0x800EC8E0u,after_menu_viewport);
    if(fps && strcmp(fps,"1")==0) {
        hooks[descriptor.num_hooks++]=(ModernGekkoModHook)RECOMP_HOOK(0x802AEBD4u,request_60fps);
        hooks[descriptor.num_hooks++]=(ModernGekkoModHook)RECOMP_HOOK(0x802AF798u,before_retrace_60fps);
        fprintf(stderr,"[xd-fps] 60 Hz preview: original VI clock and elapsed-time accounting retained\n");
    }
    battle_speed=option("BattleSpeed",0,0,2);text_speed=option("TextSpeed",0,0,2);
    skip_logos=option("SkipLogos",0,0,1);music=option("Music",100,0,100);
    effects=option("Effects",100,0,100);cries=option("Cries",100,0,100);
    reduce_flash=option("ReduceFlashes",0,0,1);reduce_shake=option("ReduceShake",0,0,1);
    high_contrast=option("HighContrast",0,0,1);free_camera=option("FreeCamera",0,0,1);
    camera_distance=option("CameraDistance",100,75,150)/100.0f;sensitivity=option("CameraSensitivity",100,25,200);
    in_battle=free_active=0;free_work=0;free_scene=~0u;playing_sound=~0u;cry_table=0;memset(cry_voice,255,sizeof(cry_voice));
#define ADD(a,f) hooks[descriptor.num_hooks++]=(ModernGekkoModHook)RECOMP_HOOK(a,f)
#define PATCH(a,f) patches[descriptor.num_patches++]=(ModernGekkoModPatch)RECOMP_PATCH(a,f)
#define RET(a,f) hooks[descriptor.num_hooks++]=(ModernGekkoModHook)RECOMP_HOOK_RETURN(a,f)
    if(battle_speed || free_camera || camera_distance!=1) {ADD(0x801EEFC4u,battle_begin);ADD(0x801A594Cu,battle_end);}
    if(battle_speed) {
        ADD(0x802B70D0u,battle_model_delta);
        ADD(0x801EF5C8u,battle_wait);PATCH(0x802AE808u,patched_render_time);
    }
    if(text_speed==1)PATCH(0x8000E8CCu,patched_text_time);
    if(text_speed==2 || high_contrast)ADD(0x801088ACu,message_settings);
    if(skip_logos){ADD(0x80087A6Cu,logo_wait);PATCH(0x8000E910u,patched_seconds);ADD(0x801E3D1Cu,logo_movie);}
    if(music!=100){ADD(0x80168830u,sequence_volume);ADD(0x80183C8Cu,stream_volume);}
    if(effects!=100 || cries!=100){
        ADD(0x801864C0u,sound_begin);
        ADD(0x80168958u,effect_volume);
    }
    if(reduce_shake)ADD(0x801DE050u,shake);
    if(reduce_flash){ADD(0x80188958u,filter_color);RET(0x80188958u,filter_restore);}
    if(free_camera){ADD(0x80198100u,camera_start);RET(0x80198100u,camera_finish);RET(0x8029F284u,block_player);RET(0x80125AE4u,camera_scene);}
    if(free_camera || sensitivity!=100){RET(0x80104040u,camera_stick);RET(0x8010409Cu,camera_stick);}
    if(camera_distance!=1){ADD(0x800EC798u,distance_start);RET(0x80198100u,distance_finish);}
#undef ADD
#undef RET
#undef PATCH
    gameplay_hooks();
    camera_interpret();
    fprintf(stderr,"[xd-enhancements] hooks=%u text=%d battle=%d free-camera=%d\n",descriptor.num_hooks,text_speed,battle_speed,free_camera);
    return &descriptor;
}
