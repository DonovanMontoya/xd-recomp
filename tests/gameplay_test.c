#include "../frontend/camera.c"
#include <assert.h>
static void put32(CPUState* c,uint32_t a,uint32_t v){store32(c,a,v);}
int main(void){
 CPUState c={0};c.ram_size=24*1024*1024;c.ram=calloc(1,c.ram_size);assert(c.ram);
 // Save layout: Savedata at 0x80600000, Hero +0x140, DarkPokemon table +0xE380.
 const uint32_t save=0x80600000,hero=save+0x140;put32(&c,0x804EB6F8u,save);put32(&c,hero+0x2C,0x12345678);

 // Conditional replacement either returns or performs stwu r1,-0x20(r1).
 put32(&c,0x8014CA5Cu,0x9421FFE0u);c.pc=0x8014CA5Cu;c.lr=0x80001000;c.gpr[1]=0x80700000;
 c.gpr[3]=0;c.gpr[5]=3;enter_or_return(&c,0);assert(c.pc==0x8014CA60u && c.gpr[1]==0x806FFFE0u && read32(&c,0x806FFFE0u)==0x80700000u);
 c.pc=0x8014CA5Cu;c.gpr[1]=0x80700000;enter_or_return(&c,1);assert(c.pc==0x80001000 && c.gpr[1]==0x80700000);

 // Battle use by the player's Hero copy is free; opponents and selling are not.
 uint32_t copy=0x804A1730u+0x78+4;write16(&c,copy-4,0x1388);uint32_t other=0x804A1730u+0x78+0x6EF0+4;write16(&c,other-4,2);
 c.pc=0x8014CA5Cu;c.lr=0x8020EA98u;c.gpr[3]=copy;item_remove(&c);assert(c.pc==c.lr && c.gpr[3]==0);
 c.pc=0x8014CA5Cu;c.gpr[1]=0x80700000;c.gpr[3]=other;item_remove(&c);assert(c.pc==0x8014CA60u);
 c.pc=0x8014CA5Cu;c.gpr[1]=0x80700000;c.lr=0x80022D44u;c.gpr[3]=0;item_remove(&c);assert(c.pc==0x8014CA60u);
 // Field use clears the decrement; scents skip removal; other pocket removals run.
 put32(&c,0x80670000,1);c.gpr[5]=0x80670000;field_use_begin(&c);field_use_end(&c);assert(read32(&c,0x80670000)==0);
 put32(&c,0x80022D18u,0x9421FFF0u);c.pc=0x80022D18u;c.lr=0x800228ECu;c.gpr[3]=0x202;pocket_remove(&c);assert(c.pc==c.lr);
 c.pc=0x80022D18u;c.gpr[1]=0x80700000;c.lr=0x80022708u;pocket_remove(&c);assert(c.pc==0x80022D1Cu);
 // Spending is skipped; negative amounts (additions) still run.
 put32(&c,0x8014C870u,0x9421FFF0u);c.pc=0x8014C870u;c.lr=0x80062F34u;c.gpr[4]=500;money_spend(&c);assert(c.pc==c.lr);
 c.pc=0x8014C870u;c.gpr[1]=0x80700000;c.gpr[4]=(uint32_t)-5;money_spend(&c);assert(c.pc==0x8014C874u);

 // Catch value and purification scaling.
 catch_rate=1;c.gpr[20]=100;catch_value(&c);assert(c.gpr[20]==200);
 catch_rate=2;c.gpr[20]=100;catch_value(&c);assert(c.gpr[20]==400);
 catch_rate=3;c.gpr[20]=3;catch_value(&c);assert(c.gpr[20]==0xFF0000);
 purify_speed=2;c.fpr[1]=-3;purify_delta(&c);assert(c.fpr[1]==-12);c.fpr[1]=5;purify_delta(&c);assert(c.fpr[1]==5);
 exp_rate=3;c.gpr[3]=64;give_exp(&c);assert(c.gpr[3]==512);

 // Snag retry: an enemy Shadow Pokemon (status 1) survives while a ball remains.
 uint32_t dp=save+0xE380+5*0x48,pokemon=0x80680000;*guest(&c,dp,1)=1<<5;write16(&c,pokemon+0xBA,5);
 uint32_t player=copy;write16(&c,player+0x5EC,4);write16(&c,player+0x5EE,2);
 c.gpr[22]=pokemon;c.gpr[24]=30;c.gpr[20]=80;shadow_damage(&c);assert(c.gpr[20]==29);
 c.gpr[20]=10;shadow_damage(&c);assert(c.gpr[20]==10);
 write16(&c,player+0x5EE,0);c.gpr[20]=80;shadow_damage(&c);assert(c.gpr[20]==80); // No balls: normal KO.
 write16(&c,player+0x5EE,2);*guest(&c,dp,1)=3<<5;shadow_damage(&c);assert(c.gpr[20]==80); // Snagged: unprotected.

 // Species record with base stats; party Pokemon at Hero+0x30.
 uint32_t species=0x80690000;put32(&c,0x804EA638u,species);put32(&c,0x804EA634u,0x80691000);put32(&c,0x80691000,400);
 uint32_t r=species+25*0x124;unsigned base[6]={35,55,30,50,40,90};for(int s=0;s<6;s++)write16(&c,r+s*2+0x8E,base[s]);
 *guest(&c,r+0x33,1)=31;
 uint32_t p=hero+0x30;write16(&c,p,25);*guest(&c,p+0x11,1)=50;put32(&c,p+0x24,0x0000ABCD);put32(&c,p+0x28,25*1000+3);
 for(int s=0;s<6;s++)*guest(&c,p+0xA8+s,1)=31;
 unsigned stats[6];calculate_stats(&c,p,stats);
 // Lonely(1)... nature 3 is Adamant: +Atk, -SpA. Pikachu at 50 with 31 IVs.
 assert(stats[0]==110 && stats[1]==82 && stats[3]==63 && stats[5]==110);
 for(int s=0;s<6;s++)write16(&c,p+0x90+s*2,stats[s]);write16(&c,p+4,100);assert(stats_match(&c,p));
 assert(reroll_personality(&c,p,13,1));
 apply_stats(&c,p);
 uint32_t v=read32(&c,p+0x28);assert(v%25==13 && (v&0xFF)==((25*1000+3)&0xFF) && ((0xABCDu^(v>>16)^(v&0xFFFF))<8));

 // Message tables: _pMw -> +4 list {table id, count, next, ..., {id, offset}}.
 put32(&c,0x804E8348u,0x806A0000);put32(&c,0x806A0004,0x806A1000);
 uint32_t t=0x806A1000;write16(&c,t,0);write16(&c,t+4,1);memcpy(guest(&c,t+6,2),"US",2);put32(&c,t+0x10,77);put32(&c,t+0x14,0x40);
 const char* text="Pikachu";for(int i=0;text[i];i++)write16(&c,t+0x40+i*2,text[i]);
 char name[32];message(&c,77,name,sizeof(name));assert(!strcmp(name,"Pikachu"));
 put32(&c,r+0x18,77);species_name(&c,25,name,sizeof(name));assert(!strcmp(name,"Pikachu"));

 // Edit request: EVs and moves change, stats are recalculated.
 put32(&c,0x804E87F4u,0x806B0000);put32(&c,0x804E87F0u,0x806B1000);put32(&c,0x806B1000,400);*guest(&c,0x806B0000+85*0x38+1,1)=15;
 snprintf(live_dir,sizeof(live_dir),"%s","/tmp");in_battle=0;
 handle_request(&c,"command=edit\nslot=0\nnature=13\nshiny=1\nability=1\nivs=31,31,31,31,31,31\nevs=0,252,0,0,4,252\nmoves=85,0,0,0\n");
 assert(read16(&c,p+0x80)==85 && read8(&c,p+0x82)==15 && read16(&c,p+0x9E)==252 && (read8(&c,p+0x1D)&0x40));
 assert(stats_match(&c,p) && read16(&c,p+0x9A)>110);
 handle_request(&c,"command=max_money\n");assert(read32(&c,hero+0x8E4)==9999999 && read32(&c,hero+0x8E8)==9999999);
 free(c.ram);puts("Catch, snag retry, purification, EXP, items, money, editor stats, and text lookup checks passed.");
}
