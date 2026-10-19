/* Retail USA GXXE01 gameplay options and cheats. Included by camera.c so the
 * module stays one translation unit. Addresses are from the matching symbol map;
 * hooks change arguments, return values, and save data, never instructions.
 */
static void store32(CPUState* c,uint32_t a,uint32_t v){unsigned char* p=guest(c,a,4);if(p){p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;}}
static unsigned read16(CPUState* c,uint32_t a){unsigned char* p=guest(c,a,2);return p?((unsigned)p[0]<<8)|p[1]:0;}
static void write16(CPUState* c,uint32_t a,unsigned v){unsigned char* p=guest(c,a,2);if(p){p[0]=v>>8;p[1]=v;}}
static unsigned read8(CPUState* c,uint32_t a){unsigned char* p=guest(c,a,1);return p?*p:0;}

static int catch_rate,snag_retry,purify_speed,hm_forget,exp_rate,exp_share;
static int infinite_items,keep_money,no_spot_encounters;

/* Conditional replacement. Every patched routine begins with stwu r1,-N(r1);
 * when the original should run, perform that prologue and continue after it. */
static void enter_or_return(CPUState* c,int skip){
    if(skip){c->pc=c->lr;return;}
    uint32_t op=read32(c,c->pc);
    if((op>>16)!=0x9421u){fprintf(stderr,"[xd-gameplay] unexpected prologue at %08X\n",c->pc);abort();}
    uint32_t sp=c->gpr[1]+(uint32_t)(int32_t)(int16_t)(op&0xFFFFu);
    store32(c,sp,c->gpr[1]);c->gpr[1]=sp;c->pc+=4;
}

/* Save data: Savedata* at now_savedata_ptr, Hero at +0x140, party at Hero+0x30
 * (0xC4 per Pokemon), DarkPokemon records at +0xE380 (0x48 each). */
static uint32_t save_base(CPUState* c){uint32_t s=read32(c,0x804EB6F8u);return guest(c,s,0x10000)?s:0;}
static uint32_t save_hero(CPUState* c){uint32_t s=save_base(c);return s?s+0x140:0;}
static uint32_t dark_record(CPUState* c,unsigned id){uint32_t s=save_base(c);return s && id && id<128?s+0xE380+id*0x48:0;}
/* fight_floor: 2 sides x 2 trainers. Each trainer starts with its trainer data
 * id (0x1388 is Wes, fightTrainerDB_GetKindDataId's hero kind) and holds a Hero
 * copy at +4, copied back to the save after the battle. */
static uint32_t fight_trainer(int side,int t){return 0x804A1730u+0x78+side*0x6EF0+t*0x3744;}
static int player_trainer(CPUState* c,uint32_t trainer){return read16(c,trainer)==0x1388;}
static int player_hero(CPUState* c,uint32_t hero){
    uint32_t own=save_hero(c);
    if(hero==0 || (own && hero==own))return 1;
    for(int side=0;side<2;side++)for(int t=0;t<2;t++)if(hero==fight_trainer(side,t)+4)return player_trainer(c,hero-4);
    return 0;
}

/* Capture: WS_BALL_THROW branches to 0x80219558 when the catch value a (r20)
 * is below 255, then derives the shake threshold 0xFFFF0/sqrt(sqrt(0xFF0000/a)).
 * a = 0xFF0000 makes every shake succeed. The Master Ball skips this path. */
static void catch_value(CPUState* c){
    uint32_t a=c->gpr[20];a=catch_rate==3?0xFF0000u:a*(catch_rate==1?2:4);
    c->gpr[20]=a>0xFF0000u?0xFF0000u:a;report(1u<<26,"catch rate");
}
/* The DarkPokemon status says whether a Shadow Pokemon is still the enemy's:
 * 0 unseen, 1 seen, 2 lost to Miror B., 3 snagged, 4 purified. */
static int unsnagged_shadow(CPUState* c,uint32_t pokemon){
    uint32_t entry=dark_record(c,read16(c,pokemon+0xBA));
    return entry && (read8(c,entry)>>5)<3;
}
static int player_has_balls(CPUState* c){
    for(int side=0;side<2;side++)for(int t=0;t<2;t++) {
        uint32_t hero=fight_trainer(side,t)+4;
        if(!player_trainer(c,hero-4))continue;
        for(int i=0;i<16;i++)if(read16(c,hero+0x5EC+i*4) && read16(c,hero+0x5EC+2+i*4))return 1;
    }
    return 0;
}
/* Snag retry: in WS_HP_DEC at 0x80215908, r24 is current HP, r20 damage and r22
 * the defender. An enemy Shadow Pokemon keeps 1 HP, like False Swipe, while the
 * player still has a Poke Ball, so the battle cannot become unwinnable. */
static void shadow_damage(CPUState* c){
    uint32_t hp=c->gpr[24];int32_t damage=(int32_t)c->gpr[20];
    if(hp<1 || damage<(int32_t)hp || !unsnagged_shadow(c,c->gpr[22]) || !player_has_balls(c))return;
    c->gpr[20]=hp-1;report(1u<<27,"Shadow Pokemon kept at 1 HP");
}

/* Purification: pokemonAddDp(Pokemon*, float delta) is the common heart-gauge
 * reduction used by battle, walking, Call, scents, and the Purify Chamber. */
static void purify_delta(CPUState* c){
    if(c->fpr[1]>=0)return;
    c->fpr[1]*=purify_speed==1?2:purify_speed==2?4:1e9;report(1u<<16,"purification speed");
}

/* Hooks sit on function entries, on the instruction after a call, or on branch
 * targets. A hook after a call runs before the caller reads r3, so it acts only
 * at that call site. See interpret() for how these sites are kept observable.
 *
 * EXP: WS_GET_EXP calls pokemonDB_GetGiveExp once per faint. Scaling the base
 * yield there keeps every later share, Lucky Egg, and trainer multiplier. The
 * game's 16-bit intermediate stays in range up to 8x (255*100/7*8 < 32768). */
static void give_exp(CPUState* c){
    static const unsigned scale[]={1,2,4,8};c->gpr[3]*=scale[exp_rate];report(1u<<17,"EXP multiplier");
}
/* Shared EXP: the second participation check, at distribution, counts every
 * eligible party member as a participant. The first check, which divides the
 * yield by participant count, is unchanged, so each one gets a full share. */
static void met_enemy(CPUState* c){c->gpr[3]=1;report(1u<<18,"shared EXP");}

/* HMs: the three flag checks that refuse forgetting (move menu, battle level-up,
 * Move Deleter script). Field-move use never reads this flag. */
static void hm_flag(CPUState* c){c->gpr[3]=0;report(1u<<19,"HM forgetting");}

/* Items: battle use, field use, and scents. Selling, tossing, depositing,
 * giving held items, and story scripts keep their normal removal. */
static void item_remove(CPUState* c){
    int use=(c->lr==0x8020EA98u || c->lr==0x8020EAB4u) && player_hero(c,c->gpr[3]);
    if(use){c->gpr[3]=0;report(1u<<20,"infinite battle items");}
    enter_or_return(c,use);
}
static uint32_t use_count;
static void field_use_begin(CPUState* c){use_count=c->gpr[5];}
static void field_use_end(CPUState* c){if(guest(c,use_count,4) && read32(c,use_count)){store32(c,use_count,0);report(1u<<21,"infinite field items");}use_count=0;}
static void pocket_remove(CPUState* c){
    int scent=c->lr==0x800228ECu && c->gpr[3]>=0x201u && c->gpr[3]<=0x203u;
    if(scent)report(1u<<22,"infinite scents");
    enter_or_return(c,scent);
}
/* Money and coupons never decrease; negative amounts are additions. */
static void money_spend(CPUState* c){int skip=(int32_t)c->gpr[4]>0;if(skip)report(1u<<23,"money kept");enter_or_return(c,skip);}
static void coupon_spend(CPUState* c){int skip=(int32_t)c->gpr[4]>0;if(skip)report(1u<<24,"coupons kept");enter_or_return(c,skip);}
/* Poke Spots: _esabaAppearPokemon is only called by the per-step roll. */
static void spot_appear(CPUState* c){report(1u<<25,"Poke Spot encounter suppressed");enter_or_return(c,1);}

/* Live companion. The settings window reads state.txt and writes request.txt in
 * XD_LIVE_DIR; the game exchanges them from its own per-frame task. Save edits
 * are applied outside battle, where the save Hero is the live copy. */
static char live_dir[1024];static unsigned live_frames;static int walls,walls_enabled;
static unsigned table_count(CPUState* c,uint32_t pointer){return read32(c,read32(c,pointer));}
static uint32_t species_record(CPUState* c,unsigned id){
    uint32_t base=read32(c,0x804EA638u);
    return id && id<table_count(c,0x804EA634u) && guest(c,base+id*0x124,0x124)?base+id*0x124:0;
}
static uint32_t move_record(CPUState* c,unsigned id){
    uint32_t base=read32(c,0x804E87F4u);
    return id<table_count(c,0x804E87F0u) && guest(c,base+id*0x38,0x38)?base+id*0x38:0;
}
static uint32_t type_record(CPUState* c,unsigned id){
    uint32_t base=read32(c,0x804E87CCu);
    return id<table_count(c,0x804E87C8u) && guest(c,base+id*0x30,0x30)?base+id*0x30:0;
}
static void put_utf8(char** o,char* end,unsigned u){
    char b[3];int n=u<0x80?1:u<0x800?2:3;
    if(n==1)b[0]=u;else if(n==2){b[0]=0xC0|u>>6;b[1]=0x80|(u&63);}else{b[0]=0xE0|u>>12;b[1]=0x80|((u>>6)&63);b[2]=0x80|(u&63);}
    if(*o+n<end){memcpy(*o,b,n);*o+=n;}
}
/* GSmsgGetGSchar: tables hang from _pMw+4; each lists {id, offset} pairs sorted
 * by id. Text is UTF-16; names stop at the first control code. */
static void utf16_text(CPUState* c,uint32_t a,unsigned limit,char* out,size_t size){
    char* o=out;char* end=out+size-1;
    for(unsigned i=0;i<limit;i++){unsigned u=read16(c,a+i*2);if(!u || u==0xFFFF)break;if(u>=' ' && u!='|')put_utf8(&o,end,u);}
    *o=0;
}
static void message(CPUState* c,uint32_t id,char* out,size_t size){
    *out=0;if(!id)return;
    for(uint32_t t=read32(c,read32(c,0x804E8348u)+4),guard=0;guest(c,t,0x10) && guard<64;t=read32(c,t+8),guard++) {
        unsigned char* lang=guest(c,t+6,2);
        if(id<60000 && !((lang[0]=='U' && lang[1]=='S') || (lang[0]=='J' && lang[1]=='P')))continue;
        if(read16(c,t)!=id>>20)continue;
        unsigned lo=0,hi=read16(c,t+4);
        while(lo<hi){unsigned mid=(lo+hi)/2;uint32_t key=read32(c,t+0x10+mid*8);
            if(key==(id&0xFFFFF)){utf16_text(c,t+read32(c,t+0x10+mid*8+4),40,out,size);return;}
            if(key<(id&0xFFFFF))lo=mid+1;else hi=mid;}
    }
}
static void species_name(CPUState* c,unsigned id,char* out,size_t size){
    uint32_t r=species_record(c,id);message(c,r?read32(c,r+0x18):0,out,size);if(!*out)snprintf(out,size,"#%u",id);
}
/* Type matchups store 0x3F neutral, 0x41 super effective, 0x42 resisted, 0x43 immune. */
static float matchup(CPUState* c,unsigned attack,unsigned defend){
    uint32_t r=type_record(c,attack);unsigned v=r?read16(c,r+0xC+defend*2):0x3F;
    return v==0x41?2:v==0x42?.5f:v==0x43?0:1;
}
static void write_move(CPUState* c,FILE* f,const char* key,unsigned id,unsigned pp,uint32_t target,int target_shadow){
    uint32_t m=move_record(c,id);if(!id || !m)return;
    char name[96];message(c,read32(c,m+0x20),name,sizeof(name));
    unsigned type=read8(c,m+2);int shadow=id>=0x164 && id<=0x175;
    unsigned kind=shadow?read8(c,m+0x13):read8(c,type_record(c,type));
    char type_name[64];message(c,type_record(c,type)?read32(c,type_record(c,type)+8):0,type_name,sizeof(type_name));
    float effect=1;
    if(target && shadow)effect=target_shadow?.5f:2;
    else if(target){unsigned a=read16(c,target+0x808),b=read16(c,target+0x80A);effect=matchup(c,type,a)*(b!=a?matchup(c,type,b):1);}
    fprintf(f,"%s=%s|%s|%d|%u|%u|%u|%u|%g\n",key,name,type_name,(int16_t)read16(c,m+0x18),read8(c,m+4),kind,pp,read8(c,m+1),effect);
}
/* Each trainer has 2 active FightOutPokemon. */
static uint32_t fighter(int side,int t,int k){return fight_trainer(side,t)+0x1B7C+k*0x894;}
static uint32_t fighter_pokemon(CPUState* c,uint32_t out){
    uint32_t fp=read32(c,out+4);
    if(!guest(c,fp,0x300) || (int16_t)read16(c,fp+0xD8)<0 || read8(c,out+0x860) || read8(c,fp+0xDD)==1)return 0;
    return read16(c,fp+4+4)?fp+4:0;
}
static void write_battle(CPUState* c,FILE* f){
    uint32_t player=0,enemy=0;int n=0;
    for(int side=0;side<2;side++)for(int t=0;t<2;t++)for(int k=0;k<2;k++){
        uint32_t out=fighter(side,t,k),pokemon=fighter_pokemon(c,out);if(!pokemon)continue;
        int mine=player_trainer(c,fight_trainer(side,t));
        if(mine && !player)player=out;
        if(!mine && !enemy)enemy=out;
        char name[96];species_name(c,read16(c,pokemon),name,sizeof(name));
        unsigned dark=read16(c,pokemon+0xBA);uint32_t entry=dark_record(c,dark);
        fprintf(f,"fighter%d=%s|%s|%u|%u|%u|%d|%d\n",n++,mine?"player":"opponent",name,read8(c,pokemon+0x11),
            read16(c,pokemon+4),read16(c,pokemon+0x90),dark!=0,entry?(int)(read8(c,entry)>>5):-1);
    }
    if(!player)return;
    uint32_t pokemon=fighter_pokemon(c,player),target=enemy;
    int target_shadow=enemy && read16(c,fighter_pokemon(c,enemy)+0xBA);
    char key[16];
    for(int i=0;i<4;i++){snprintf(key,sizeof(key),"move%d",i);write_move(c,f,key,read16(c,pokemon+0x80+i*4),read8(c,pokemon+0x82+i*4),target,target_shadow);}
}
static void write_party(CPUState* c,FILE* f,uint32_t hero){
    for(int i=0;i<6;i++){
        uint32_t p=hero+0x30+i*0xC4;unsigned species=read16(c,p);
        if(!species_record(c,species) || (read8(c,p+0x1D)&0x20))continue;
        char name[96],nick[64];species_name(c,species,name,sizeof(name));utf16_text(c,p+0x4E,11,nick,sizeof(nick));
        uint32_t tr=read32(c,p+0x24),rnd=read32(c,p+0x28);
        unsigned dark=read16(c,p+0xBA);uint32_t entry=dark_record(c,dark);
        int gauge=entry && (read8(c,entry)>>5)<4?(int32_t)read32(c,entry+0x24):-1;
        fprintf(f,"party%d=%s|%s|%u|%u|%u|%u|%d|%d|%d",i,name,nick,read8(c,p+0x11),read16(c,p+4),read16(c,p+0x90),
            rnd%25,((tr>>16)^(tr&0xFFFF)^(rnd>>16)^(rnd&0xFFFF))<8,(read8(c,p+0x1D)&0x40)!=0,gauge);
        for(int s=0;s<6;s++)fprintf(f,"|%u",read8(c,p+0xA8+s));
        for(int s=0;s<6;s++)fprintf(f,"|%u",read16(c,p+0x9C+s*2));
        for(int s=0;s<4;s++){char move[96]="";uint32_t m=move_record(c,read16(c,p+0x80+s*4));
            if(read16(c,p+0x80+s*4) && m)message(c,read32(c,m+0x20),move,sizeof(move));
            fprintf(f,"|%u:%s",read16(c,p+0x80+s*4),move);}
        fputc('\n',f);
    }
}
/* Shadow roster: status per DarkPokemon id, with the deck's scenario flag
 * (DeckDarkPokemon +3 bit 7) and worth; lost ones are the Miror B. candidates. */
static void write_shadows(CPUState* c,FILE* f){
    uint32_t deck=read32(c,0x804EBB60u);
    for(unsigned i=1;i<128;i++){
        uint32_t e=dark_record(c,i),d=deck+i*0x18;
        if(!e || !guest(c,d,0x18) || !read8(c,d) || !(read8(c,d+3)&0x80))continue;
        char name[96];species_name(c,read16(c,e+0x1A)?read16(c,e+0x1A):read32(c,d+4),name,sizeof(name));
        fprintf(f,"shadow%u=%s|%u|%d|%u|%u\n",i,name,read8(c,e)>>5,(int32_t)read32(c,e+0x24),read16(c,d+8),read16(c,e+0x16)==0xB5);
    }
}
/* Move names for the editor, written once text tables are loaded. */
static int moves_written;
static void write_moves(CPUState* c){
    char path[1100],temporary[1110],name[96];unsigned count=table_count(c,0x804E87F0u),written=0;
    if(count<2 || count>1024)return;
    snprintf(path,sizeof(path),"%s/moves.txt",live_dir);snprintf(temporary,sizeof(temporary),"%s.tmp",path);
    FILE* f=fopen(temporary,"w");if(!f)return;fprintf(f,"[Moves]\n");
    for(unsigned id=1;id<count;id++){
        if(id>=0x164 && id<=0x176)continue;
        message(c,read32(c,move_record(c,id)+0x20),name,sizeof(name));
        if(*name){fprintf(f,"%u=%s\n",id,name);written++;}
    }
    if(fclose(f)==0 && written>100){rename(temporary,path);moves_written=1;}else remove(temporary);
}
static void write_state(CPUState* c){
    uint32_t hero=save_hero(c);char path[1100],temporary[1110];
    snprintf(path,sizeof(path),"%s/state.txt",live_dir);snprintf(temporary,sizeof(temporary),"%s.tmp",path);
    FILE* f=fopen(temporary,"w");if(!f)return;
    fprintf(f,"[Game]\nready=%d\nbattle=%d\nwalls=%d\nwalls_available=%d\n",hero && species_record(c,read16(c,hero+0x30)),battle_active(c),walls,walls_enabled);
    if(hero && !moves_written && species_record(c,read16(c,hero+0x30)))write_moves(c);
    if(hero){
        fprintf(f,"money=%u\ncoupons=%u\n",read32(c,hero+0x8E4),read32(c,hero+0x8E8));
        fprintf(f,"[Party]\n");write_party(c,f,hero);
        fprintf(f,"[Shadows]\n");write_shadows(c,f);
        if(battle_active(c)){fprintf(f,"[Battle]\n");write_battle(c,f);}
    }
    if(fclose(f)==0)rename(temporary,path);else remove(temporary);
}
/* Gen III stat formula with XD's record layout: base stats at species+0x8E,
 * stored stats/EVs/IVs in HP, Atk, Def, SpA, SpD, Spe order. Nature n raises
 * stat n/5 and lowers n%5 in Atk, Def, Spe, SpA, SpD order. */
static void calculate_stats(CPUState* c,uint32_t p,unsigned out[6]){
    static const int nature_stat[5]={1,2,5,3,4};
    uint32_t r=species_record(c,read16(c,p));unsigned level=read8(c,p+0x11),n=read32(c,p+0x28)%25;
    for(int s=0;s<6;s++){
        unsigned base=r?read16(c,r+2*s+0x8E):0,core=(2*base+read8(c,p+0xA8+s)+read16(c,p+0x9C+s*2)/4)*level/100;
        if(s==0){out[0]=base==1?1:core+level+10;continue;}
        out[s]=core+5;
        if(n/5!=n%5){if(nature_stat[n/5]==s)out[s]=out[s]*110/100;if(nature_stat[n%5]==s)out[s]=out[s]*90/100;}
    }
}
static int stats_match(CPUState* c,uint32_t p){unsigned v[6];calculate_stats(c,p,v);for(int s=0;s<6;s++)if(read16(c,p+0x90+s*2)!=v[s])return 0;return 1;}
static void apply_stats(CPUState* c,uint32_t p){
    unsigned v[6],old_max=read16(c,p+0x90),hp=read16(c,p+4);calculate_stats(c,p,v);
    for(int s=0;s<6;s++)write16(c,p+0x90+s*2,v[s]);
    int adjusted=(int)hp+(int)v[0]-(int)old_max;write16(c,p+4,hp==0?0:adjusted<1?1:adjusted>(int)v[0]?(int)v[0]:adjusted);
}
/* Nature is personality % 25, gender reads its low byte, and shininess
 * compares its halves with the OT value. Keep the gender byte. */
static int reroll_personality(CPUState* c,uint32_t p,unsigned nature,int shiny){
    uint32_t tr=read32(c,p+0x24),rnd=read32(c,p+0x28),x=(tr>>16)^(tr&0xFFFF);
    for(unsigned k=0;k<256;k++){unsigned middle=(((rnd>>8)&0xFF)+k)&0xFF;
        for(uint32_t high=0;high<0x10000;high++){
            uint32_t v=(high<<16)|(middle<<8)|(rnd&0xFF);
            if(v%25==nature && ((x^high^(v&0xFFFF))<8)==shiny){store32(c,p+0x28,v);return 1;}
        }}
    return 0;
}
static int number_list(const char* s,int* v,int count){
    for(int i=0;i<count;i++){char* end;v[i]=(int)strtol(s,&end,10);if(end==s)return 0;s=*end==','?end+1:end;}
    return 1;
}
static const char* request_value(const char* text,const char* key,char* out,size_t size){
    size_t n=strlen(key);
    for(const char* line=text;line && *line;line=strchr(line,'\n')?strchr(line,'\n')+1:NULL)
        if(!strncmp(line,key,n) && line[n]=='='){size_t len=strcspn(line+n+1,"\r\n");if(len>=size)len=size-1;memcpy(out,line+n+1,len);out[len]=0;return out;}
    return NULL;
}
static void live_result(const char* text){
    char path[1100];snprintf(path,sizeof(path),"%s/result.txt",live_dir);FILE* f=fopen(path,"w");if(f){fputs(text,f);fclose(f);}
}
static void handle_request(CPUState* c,const char* text){
    char command[64],value[256];uint32_t hero=save_hero(c);
    if(!request_value(text,"command",command,sizeof(command)))return;
    if(!strcmp(command,"walls")){walls=walls_enabled && request_value(text,"value",value,sizeof(value)) && atoi(value);live_result(walls?"Walking through walls.":"Wall collision restored.");return;}
    if(!hero || battle_active(c)){live_result("Finish the current battle before changing save data.");return;}
    if(!strcmp(command,"max_money")){store32(c,hero+0x8E4,9999999);store32(c,hero+0x8E8,9999999);live_result("Money and Poke Coupons set to 9,999,999.");return;}
    if(!strcmp(command,"purify_party")){
        int count=0;
        for(int i=0;i<6;i++){uint32_t p=hero+0x30+i*0xC4;unsigned dark=read16(c,p+0xBA);uint32_t e=dark_record(c,dark);
            if(e && dark!=0x49 && (read8(c,e)>>5)==3 && (int32_t)read32(c,e+0x24)>0){store32(c,e+0x24,0);count++;}}
        char m[128];snprintf(m,sizeof(m),"%d heart gauge%s opened. Visit the Relic Stone to purify.",count,count==1?"":"s");live_result(m);return;
    }
    if(!strcmp(command,"edit")){
        int slot=request_value(text,"slot",value,sizeof(value))?atoi(value):-1;
        uint32_t p=hero+0x30+(slot<0?0:slot)*0xC4;
        if(slot<0 || slot>5 || !species_record(c,read16(c,p)) || (read8(c,p+0x1D)&0xA0)){live_result("That party slot cannot be edited.");return;}
        if(!stats_match(c,p)){live_result("Stats did not verify against the game's values; no changes were made.");return;}
        int ivs[6],evs[6],moves[4],nature,shiny,ability;
        if(!request_value(text,"ivs",value,sizeof(value)) || !number_list(value,ivs,6))return;
        char ev_text[256],move_text[256],n[16],sh[16],ab[16];
        if(!request_value(text,"evs",ev_text,sizeof(ev_text)) || !number_list(ev_text,evs,6) || !request_value(text,"moves",move_text,sizeof(move_text)) ||
           !number_list(move_text,moves,4) || !request_value(text,"nature",n,sizeof(n)) || !request_value(text,"shiny",sh,sizeof(sh)) || !request_value(text,"ability",ab,sizeof(ab)))return;
        nature=atoi(n);shiny=atoi(sh)!=0;ability=atoi(ab)!=0;int total=0;
        for(int s=0;s<6;s++){if(ivs[s]<0 || ivs[s]>31 || evs[s]<0 || evs[s]>255){live_result("IVs must be 0-31 and EVs 0-255.");return;}total+=evs[s];}
        if(total>510 || nature<0 || nature>24){live_result("EVs may total at most 510.");return;}
        if(!moves[0] && !moves[1] && !moves[2] && !moves[3]){live_result("A Pokemon needs at least one move.");return;}
        for(int s=0;s<4;s++)for(int t=0;t<s;t++)if(moves[s] && moves[s]==moves[t]){live_result("Each move can appear only once.");return;}
        for(int s=0;s<4;s++){if(moves[s]<0 || (moves[s] && (!move_record(c,moves[s]) || (moves[s]>=0x164 && moves[s]<=0x176)))){live_result("A selected move is not available.");return;}}
        uint32_t record=species_record(c,read16(c,p));
        if(ability && !read8(c,record+0x33)){live_result("This species has only one ability.");return;}
        if(read16(c,p+0xBA)){uint32_t e=dark_record(c,read16(c,p+0xBA));if(e && (read8(c,e)>>5)<4){live_result("Purify this Pokemon before editing it.");return;}}
        uint32_t rnd=read32(c,p+0x28),tr=read32(c,p+0x24);int was_shiny=((tr>>16)^(tr&0xFFFF)^(rnd>>16)^(rnd&0xFFFF))<8;
        if(((int)(rnd%25)!=nature || was_shiny!=shiny) && !reroll_personality(c,p,nature,shiny)){live_result("No personality value matches that nature and shininess.");return;}
        for(int s=0;s<6;s++){*guest(c,p+0xA8+s,1)=ivs[s];write16(c,p+0x9C+s*2,evs[s]);}
        unsigned char* flags=guest(c,p+0x1D,1);*flags=ability?*flags|0x40:*flags&~0x40;
        for(int s=0;s<4;s++){unsigned old=read16(c,p+0x80+s*4);if((unsigned)moves[s]==old)continue;
            write16(c,p+0x80+s*4,moves[s]);*guest(c,p+0x82+s*4,1)=moves[s]?read8(c,move_record(c,moves[s])+1):0;*guest(c,p+0x83+s*4,1)=0;}
        apply_stats(c,p);live_result("Pokemon updated. Save in game to keep the changes.");return;
    }
}
static void live_tick(CPUState* c){
    if(++live_frames%20)return;
    char path[1100];snprintf(path,sizeof(path),"%s/request.txt",live_dir);
    FILE* f=fopen(path,"r");
    if(f){char text[2048];size_t n=fread(text,1,sizeof(text)-1,f);text[n]=0;fclose(f);remove(path);handle_request(c,text);report(1u<<28,"live companion request");}
    write_state(c);
}
/* _peopleAdjustPositionSub: r3 is the wall hit test result, r30 the person;
 * resource 0x64 is the player. Height and event triggers still run. */
static void wall_hit(CPUState* c){if(walls && read32(c,c->gpr[30]+0x18)==0x64){c->gpr[3]=0;report(1u<<29,"walking through walls");}}

/* The runtime's fallback JIT can run past a hooked address inside one block
 * (observed: a battle item use skipped the _decItem and _actTukauNormal hooks).
 * Its interpreter checks every instruction, so each enabled feature asks for
 * the hooked functions and their callers to be interpreted. The runtime reads
 * this list when its core starts, after mods load. Ranges are original code. */
static char interpreted[2048];
static void interpret(const char* ranges){
    size_t n=strlen(interpreted);
    snprintf(interpreted+n,sizeof(interpreted)-n,"%s%s",n?",":"",ranges);
}
static void gameplay_hooks(void){
#define ADD(a,f) hooks[descriptor.num_hooks++]=(ModernGekkoModHook)RECOMP_HOOK(a,f)
#define PATCH(a,f) patches[descriptor.num_patches++]=(ModernGekkoModPatch)RECOMP_PATCH(a,f)
#define RET(a,f) hooks[descriptor.num_hooks++]=(ModernGekkoModHook)RECOMP_HOOK_RETURN(a,f)
    catch_rate=option("CatchRate",0,0,3);snag_retry=option("SnagRetry",0,0,1);
    purify_speed=option("PurifySpeed",0,0,3);hm_forget=option("HmForget",0,0,1);
    exp_rate=option("ExpRate",0,0,3);exp_share=option("ExpShare",0,0,1);
    infinite_items=option("InfiniteItems",0,0,1);keep_money=option("KeepMoney",0,0,1);
    no_spot_encounters=option("NoSpotEncounters",0,0,1);use_count=0;
    interpreted[0]=0;
    // WS_BALL_THROW, WS_HP_DEC, WS_GET_EXP.
    if(catch_rate){ADD(0x80219558u,catch_value);interpret("8021920C-80219878");}
    if(snag_retry){ADD(0x80215908u,shadow_damage);interpret("80215758-80215BD8");}
    if(exp_rate || exp_share)interpret("80212AFC-8021320C");
    if(exp_rate)ADD(0x80212B3Cu,give_exp);
    if(exp_share)ADD(0x80212DE4u,met_enemy);
    // pokemonAddDpFormPokemonDpFilterId + pokemonAddDp, CReliveStage::heroWalkReliveCallBack.
    if(purify_speed){ADD(0x8013EF0Cu,purify_delta);interpret("8013ED18-8013EF6C,8028D8B8-8028DA0C");}
    // _menuPokemonStatusSub, AppScript::execExtendGlobalFunction, WS_WAZAWASURE_CHECK.
    if(hm_forget){
        ADD(0x800372C4u,hm_flag);ADD(0x8021AB00u,hm_flag);ADD(0x801BD9E4u,hm_flag);
        interpret("80037194-80037390,801BD2C0-801BDF6C,8021AA94-8021AB88");
    }
    // Pocket _execActionMenu.._actTukauNormal, heroItemDecItemDataId, fightSeqItemExec.
    if(infinite_items){
        PATCH(0x8014CA5Cu,item_remove);PATCH(0x80022D18u,pocket_remove);
        ADD(0x80023490u,field_use_begin);RET(0x80023490u,field_use_end);
        interpret("800227EC-80023560,8014CA5C-8014CAE8,8020E3D8-8020EAF8");
    }
    // heroDecPokecoupon..heroDecPokedoru and their callers: coupon exchange,
    // vending machines, shops, script ops, and the whiteout penalty.
    if(keep_money){
        PATCH(0x8014C870u,money_spend);PATCH(0x8014C780u,coupon_spend);
        interpret("8014C780-8014C8C0,800608B4-8006095C,80062B94-80062FC8,801C807C-801C80D0,801C81B8-801C81FC,801F0D18-801F0D90");
    }
    // _esabaCallBackAppFunc.._esabaAppearPokemon.
    if(no_spot_encounters){PATCH(0x80295248u,spot_appear);interpret("80294EE0-802952CC");}
    const char* live=getenv("XD_LIVE_DIR");live_frames=0;walls=0;moves_written=0;
    walls_enabled=option("WalkThroughWalls",0,0,1);
    snprintf(live_dir,sizeof(live_dir),"%s",live?live:"");
    if(*live_dir && !battle_speed && !free_camera && camera_distance==1){ADD(0x801EEFC4u,battle_begin);ADD(0x801A594Cu,battle_end);}
    if(*live_dir){ADD(0x8005C914u,live_tick);interpret("8005C914-8005C9B4");}
    // _peopleAdjustPositionSub.
    if(*live_dir && walls_enabled){ADD(0x8029F760u,wall_hit);interpret("8029F528-8029F9A0");}
    if(*interpreted) {
        const char* existing=getenv("STATICRECOMP_FALLBACK_RANGES");char ranges[4096];
        snprintf(ranges,sizeof(ranges),"%s%s%s",existing?existing:"",existing && *existing?",":"",interpreted);
        setenv("STATICRECOMP_FALLBACK_RANGES",ranges,1);
    }
#undef ADD
#undef RET
#undef PATCH
}
