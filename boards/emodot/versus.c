#include "versus.h"
#include <string.h>

enum { MAGIC = 0x014d4c44, COUNT_MS = 3000 };
_Static_assert(sizeof(vs_frame_t)==68, "Unexpected Versus wire format");

bool vs_supported(int slot) { return slot>=0 && slot<10 && slot!=1 && slot!=3; }
unsigned vs_limit(int slot)
{
    switch(slot) {
        case 0: case 5: return 30000;
        case 4: case 6: return 45000;
        case 7: case 8: case 9: return 60000;
        default:return 0;
    }
}

void vs_init(vs_link_t *v, int slot, uint32_t id, uint32_t now)
{
    *v=(vs_link_t){.me={.magic=MAGIC,.slot=slot,.from=id?id:1},.opened=now};
}

bool vs_left(const vs_link_t *v) { return v->me.from < v->other.from; }
uint32_t vs_seed(const vs_link_t *v) { return v->me.from ^ v->other.from; }

bool vs_accept(vs_link_t *v, const vs_frame_t *in, uint32_t now)
{
    vs_frame_t *me=&v->me, *peer=&v->other;
    if (in->magic!=MAGIC || in->slot!=me->slot || !in->from || in->from==me->from ||
        (in->to && in->to!=me->from) || (!in->to && in->phase!=VS_FIND) ||
        (me->to && me->to!=in->from) || in->seq<=peer->seq ||
        in->phase>VS_QUIT || in->finish>2 || in->score>999999 || in->ms>3600000 ||
        (in->phase==VS_COUNT && in->ms>COUNT_MS) || (in->phase==VS_FINISH && !in->finish))
        return false;
    if (!me->to && in->phase>VS_PAIRED) return false;
    if (in->phase==VS_QUIT) {
        if (peer->phase!=VS_FINISH) v->lost=true;
        return false;
    }
    if(peer->phase>in->phase) return false;
    *peer=*in;
    v->seen=now;
    me->to=in->from;
    if (me->phase==VS_FIND) me->phase=VS_PAIRED;
    if (in->to==me->from) v->agreed=true;
    if(in->phase==VS_FINISH) me->flags|=VS_ACK;
    return true;
}

bool vs_hold(const vs_link_t *v,uint32_t now)
{
    return ((v->me.flags|v->other.flags)&VS_HOLD) || now-v->seen>=750;
}

void vs_step(vs_link_t *v,uint32_t now)
{
    vs_frame_t *m=&v->me, *p=&v->other;
    if (v->lost) return;
    if (m->phase<VS_COUNT && now-v->opened>60000) v->lost=true;
    if (!m->to) return;
    if (now-v->seen>5500) {
        if (m->phase==VS_PAIRED && !v->agreed) {
            memset(p,0,sizeof(*p));
            m->to=0;
            m->phase=VS_FIND;
        } else v->lost=true;
        return;
    }
    // Only the left cat starts a countdown. Every repeated announcement
    // carries remaining time, so a dropped first frame costs no extra second.
    if (m->phase==VS_READY && p->phase>=VS_READY && v->agreed) {
        if(vs_left(v)) {
            v->countdown=now+COUNT_MS;
            m->phase=VS_COUNT;
        } else if (p->phase>=VS_COUNT) {
            v->countdown=now+(p->phase==VS_COUNT?p->ms:0);
            m->phase=VS_COUNT;
        }
    }
    if (m->phase==VS_COUNT) {
        int32_t left=(int32_t)(v->countdown-now);
        m->ms=left>0 ? (unsigned)left : 0;
        if (!m->ms && p->phase>=VS_COUNT && now-v->seen<750) m->phase=VS_PLAY;
    }
}

static int compare(unsigned a,unsigned b) { return (a>b)-(a<b); }

int vs_result(const vs_link_t *v)
{
    const vs_frame_t *a=&v->me, *b=&v->other;
    if(a->slot>=7) {
        if (a->finish!=b->finish) return compare(a->finish,b->finish);
        if (a->finish==2) {
            if(a->slot==8 && a->data[0]!=b->data[0]) return compare(b->data[0],a->data[0]);
            // Within a single animation frame call a simultaneous solve a draw.
            if(a->ms+75<b->ms)return 1;
            if(b->ms+75<a->ms)return -1;
            return 0;
        }
    }
    return compare(a->score,b->score);
}
