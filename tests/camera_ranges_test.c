#include "../frontend/camera.c"
#include <assert.h>

static void env(const char* key,const char* value){
#ifdef _WIN32
    assert(_putenv_s(key,value?value:"")==0);
#else
    assert(value?setenv(key,value,1)==0:unsetenv(key)==0);
#endif
}
static const char* keys[]={"XD_WIDESCREEN","XD_60FPS","XD_UiScale","XD_UiEdges",
 "XD_BattleSpeed","XD_TextSpeed","XD_SkipLogos","XD_Music","XD_Effects","XD_Cries",
 "XD_ReduceFlashes","XD_ReduceShake","XD_HighContrast","XD_FreeCamera",
 "XD_CameraDistance","XD_CameraSensitivity","XD_LIVE_DIR","XD_CatchRate",
 "XD_SnagRetry","XD_PurifySpeed","XD_HmForget","XD_ExpRate","XD_ExpShare",
 "XD_InfiniteItems","XD_KeepMoney","XD_NoSpotEncounters","XD_WalkThroughWalls"};
static const char* values[]={"1","1","80","1","2","1","1","30","30","30",
 "1","1","1","1","150","200","build/observation-test","3","1","3","1","3","1","1","1","1","1"};
#define COUNT (sizeof(keys)/sizeof(keys[0]))
static void check(void){
    const ModernGekkoModDesc* d=moderngekko_get_mod();
    const char* ranges=getenv("STATICRECOMP_FALLBACK_RANGES");
    assert(ranges && strncmp(ranges,"80003100-80003140",17)==0);
    for(size_t i=0;i<sizeof(camera_ranges)/sizeof(camera_ranges[0]);i++){
        int enabled=0;
        for(unsigned j=0;j<d->num_hooks;j++)enabled|=d->hooks[j].address==camera_ranges[i].address;
        for(unsigned j=0;j<d->num_patches;j++)enabled|=d->patches[j].address==camera_ranges[i].address;
        if(enabled)assert(strstr(ranges,camera_ranges[i].ranges));
    }
    assert(d->num_hooks<sizeof(hooks)/sizeof(hooks[0]));
    assert(d->num_patches<sizeof(patches)/sizeof(patches[0]));
    assert(strlen(interpreted)<sizeof(interpreted)-1);
    /* Camera-only selections must contain no unrelated feature ranges. */
    int gameplay=0;for(size_t k=16;k<COUNT;k++)gameplay|=getenv(keys[k])!=NULL;
    if(!gameplay){
        char expected[sizeof(interpreted)]="";
        for(size_t i=0;i<sizeof(camera_ranges)/sizeof(camera_ranges[0]);i++){
            int enabled=0;
            for(unsigned j=0;j<d->num_hooks;j++)enabled|=d->hooks[j].address==camera_ranges[i].address;
            for(unsigned j=0;j<d->num_patches;j++)enabled|=d->patches[j].address==camera_ranges[i].address;
            if(enabled){if(*expected)strcat(expected,",");strcat(expected,camera_ranges[i].ranges);}
        }
        assert(strcmp(expected,interpreted)==0);
    }
}
static void reset(void){
    for(size_t i=0;i<COUNT;i++)env(keys[i],NULL);
    env("STATICRECOMP_FALLBACK_RANGES","80003100-80003140");
}
int main(void){
    reset();check();assert(!*interpreted);
    assert(strcmp(getenv("STATICRECOMP_FALLBACK_RANGES"),"80003100-80003140")==0);
    for(size_t i=0;i<COUNT;i++)for(size_t j=i;j<COUNT;j++){
        reset();env(keys[i],values[i]);env(keys[j],values[j]);check();
    }
    reset();for(size_t i=0;i<COUNT;i++)env(keys[i],values[i]);check();
    reset();env("XD_TextSpeed","2");check(); // Instant text differs from fast text.
    assert(!strstr(interpreted,"8000E8CC-8000E910"));
    reset();check();assert(!*interpreted);
    /* User configuration must not be clipped by the former 4096-byte merge. */
    char large[6000];strcpy(large,"80003100-80003140");
    while(strlen(large)+18<sizeof(large))strcat(large,",80003100-80003140");
    env("STATICRECOMP_FALLBACK_RANGES",large);env("XD_WIDESCREEN","1");check();
    assert(strncmp(getenv("STATICRECOMP_FALLBACK_RANGES"),large,strlen(large))==0);
    puts("Camera observation: defaults, individual options, every pair, all options, and instant text passed.");
}
