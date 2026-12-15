#include <assert.h>
#include <stdio.h>
#include <string.h>
#define g_chime silent_chime
#define g_ru default_language
#define g_text discard_text
#include "arcade_draw_stub.h"
#undef g_chime
#undef g_ru
#undef g_text
#include "../main/settings.h"

static int last,reads,writes,legacy,saved=-1,pending=-1;
static bool russian,reject_write,reject_flush;
static const char *hint;
bool g_ru(void) { return russian; }
void g_text(int x,int y,int scale,int c,const char *s)
{
    (void)x; (void)y; (void)scale; (void)c;
    if (hint && !strcmp(s,hint)) hint=NULL;
}
void g_chime(int tone)
{
    assert(tone==20 || (tone>=60 && tone<=65));
    last=tone;
}
int32_t settings_int(const char *a,const char *k,int32_t fallback)
{
    assert(!strcmp(a,"dl_arcade"));
    ++reads;
    if (!strcmp(k,"hatch_v1")) return legacy;
    assert(!strcmp(k,"hatch_v2"));
    return saved<0 ? fallback : saved;
}
bool settings_set_int(const char *a,const char *k,int32_t n)
{
    assert(!strcmp(a,"dl_arcade") && !strcmp(k,"hatch_v2"));
    assert(n>=0 && (n&63) && ((n>>6)&7)<6 && (n&(1<<((n>>6)&7))));
    if (saved>=0) assert((n>>9)>(saved>>9) && (n&saved&63)==(saved&63));
    if (reject_write) return false;
    pending=n;
    return true;
}
bool settings_flush(void)
{
    assert(pending>=0);
    if (reject_flush) return false;
    saved=pending;
    pending=-1;
    ++writes;
    return true;
}
#include "../main/fidget_hatch.c"

static game_t g={.rng=37693};
static void touch(g_event_t e,int x,int y)
{
    event(&g,e,x,y,0);
    draw(&g);
}
static void tap(int x,int y)
{
    touch(G_DOWN,x,y);
    touch(G_UP,x,y);
}
static bool tick(void)
{
    g.ms+=30;
    g.dirty=false;
    event(&g,G_TICK,0,0,30);
    if (g.dirty) draw(&g);
    return g.dirty;
}
static void shows(const char *en,const char *ru)
{
    for (int i=0;i<2;i++) {
        russian=i;
        hint=i?ru:en;
        draw(&g);
        assert(!hint);
    }
    russian=false;
}
static void reboot(void)
{
    memset(&clutch,0,sizeof(clutch));
    clutch.day=clutch.pet=clutch.greeting=-1;
    pending=-1;
    hatch_set_day(-1);
    assert(hatch_take_new_friend()==-1);
}
static void card(int i)
{
    tap(CX,TOP);
    tap(CX+(i%3-1)*76,ROW+i/3*DY);
}

int main(void)
{
    hatch_t *h=(hatch_t *)g.state.data;
    legacy=-1;
    assert(!hatch_friends() && reads==2);
    start(&g);
    icon(24,21);
    assert(!h->found && !tick() && reads==2);
    shows("CLOCK > SYNC","ЧАСЫ > СИНХР.");
    for (int i=0;i<8;i++) tap(CX,CY);
    assert(!h->taps && !writes && hatch_take_new_friend()==-1);
    tap(CX,TOP);
    tap(CX,ROW);
    assert(h->album && !tick());
    touch(G_DOWN,CX,TOP);
    touch(G_CANCEL,0,0);
    assert(h->album);
    tap(CX,TOP);
    assert(!h->album);

    const int day=20930;
    hatch_set_day(day);
    assert(tick());
    shows("TAP OR RUB","СТУЧИ ИЛИ ТРИ");
    for (int i=0;i<8;i++) {
        unsigned before=hatch_friends();
        int old_pet=clutch.pet;
        if (i) {
            hatch_set_day(day+i);
            assert(tick() && h->pet<0 && !h->taps);
        }
        if (i&1) {
            touch(G_DOWN,CX-5*SCALE,CY);
            for(int j=0;j<5;j++) touch(G_MOVE,CX+(j%2?-5:5)*SCALE,CY);
            touch(G_UP,CX+5*SCALE,CY);
        } else {
            for (int j=1;j<=TAPS;j++) {
                tap(CX,CY);
                assert(h->taps==j && tick());
                if (j<TAPS) assert(last==20 && hatch_friends()==before && writes==i);
            }
        }
        int pet=h->pet;
        assert(h->taps==TAPS && last==60+pet && h->anim>0);
        assert(pet>=0 && pet<COUNT && pet!=old_pet && (hatch_friends()&(1u<<pet)));
        assert(saved>>9==day+i && ((saved>>6)&7)==pet && (unsigned)(saved&63)==h->found);
        if (i<COUNT) assert(!(before&(1u<<pet)));
        assert(hatch_take_new_friend()==pet && hatch_take_new_friend()==-1);
        for (int j=0;j<31;j++) tick();
        assert(!h->anim);
        shows("NEW EGG AT 00:00","ЯЙЦО В 00:00");
        tap(CX,CY);
        assert(last==60+pet && h->anim==PET);
        tap(CX,BAR);
        assert(h->pet==pet && h->taps==TAPS);
        start(&g);
        assert(h->found==(unsigned)(saved&63) && h->pet==pet);
        reboot();
        assert(hatch_friends()==(unsigned)(saved&63));
        hatch_set_day(day+i-1);
        start(&g);
        shows("CHECK THE DATE","ПРОВЕРЬ ДАТУ");
        for (int j=0;j<7;j++) tap(CX,CY);
        assert(h->pet==pet && writes==i+1);
        hatch_set_day(day+i);
        assert(tick() && h->pet==pet);
        assert(hatch_take_new_friend()==-1);
    }

    assert(writes==8 && hatch_friends()==ALL);
    for (int j=0;j<COUNT;j++) {
        card(j);
        assert(!h->album && h->pet==j && last==60+j);
        if (j!=clutch.pet) {
            shows("BACK TO PET","К МАЛЫШУ");
            tap(CX,BAR);
        }
        assert(h->pet==clutch.pet);
    }
    // Crossing midnight cancels the old contact, including with the album up.
    touch(G_DOWN,CX,CY);
    hatch_set_day(day+8);
    touch(G_MOVE,CX-5*SCALE,CY);
    touch(G_UP,CX,CY);
    assert(!h->taps && h->pet<0);
    tap(CX,CY);
    card(4);
    shows("BACK TO EGG","К ЯЙЦУ");
    tap(CX,BAR);
    assert(h->taps==1 && h->pet<0);
    tap(CX,TOP);
    hatch_set_day(day+9);
    assert(tick() && h->album);
    tap(CX,TOP);
    assert(!h->album && !h->taps && writes==8);
    assert(!g.score && !g.finish && !g.lives);

    // Pre-existing albums are available to Home before opening Hatch.
    reboot();
    legacy=0x2a;
    saved=-1;
    assert(hatch_friends()==0x2a);
    int cached=reads;
    assert(hatch_friends()==0x2a && reads==cached);
    hatch_set_day(day+10);
    start(&g);
    reject_write=true;
    for (int j=0;j<TAPS;j++) tap(CX,CY);
    assert(h->taps==5 && h->pet<0 && last==20 && hatch_friends()==0x2a);
    shows("SAVE FAILED","НЕ СОХРАНЕНО");
    assert(hatch_take_new_friend()==-1);
    reject_write=false;
    reject_flush=true;
    tap(CX,CY);
    int retry=pending;
    assert(h->save_error && retry>=0 && saved<0 && last==20 && h->found==0x2a);
    assert(hatch_take_new_friend()==-1);
    reject_flush=false;
    tap(CX,CY);
    assert(!h->save_error && saved==retry && writes==9 && h->taps==TAPS);
    assert((hatch_friends()&0x2a)==0x2a && hatch_friends()!=0x2a);
    assert(hatch_take_new_friend()==h->pet && hatch_take_new_friend()==-1);
    puts("Hatch passed daily limits, midnight, rollback, reboot, album, sounds, storage errors and migration.");
    return 0;
}
