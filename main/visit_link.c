#include "visit_link.h"

enum { STALE_MS=1800, RECALL_MS=500, VISIT_MS=30000, ANSWER_MS=20000 };

void visit_link_init(visit_link_t *v, uint32_t nonce, uint32_t key,
                     bool request_away, bool last_away, bool passive, uint32_t now)
{
    *v=(visit_link_t){ .key=key, .cheer=now-2000u };
    vs_init(&v->link,key ? VISIT_BUDDY : VISIT_MEET,nonce,now);
    v->link.visit_key=key;
    vs_frame_t *m=&v->link.me;
    if (key) m->data[VISIT_TAG]=visit_tag(key,m->from);
    m->data[VISIT_INTENT]=(request_away ? VISIT_REQUEST : 0) |
                          (last_away ? VISIT_LAST_AWAY : 0) |
                          (passive ? VISIT_PASSIVE : 0);
}

void visit_link_invite(visit_link_t *v)
{
    vs_frame_t *m=&v->link.me;
    if (!v->key || m->phase!=VS_FIND || m->seq) return;
    m->data[VISIT_INTENT]=(m->data[VISIT_INTENT]&VISIT_LAST_AWAY)|VISIT_INVITE;
}

void visit_link_return(visit_link_t *v, uint32_t now)
{
    if (v->closing || v->done) return;
    v->active=v->asking=v->waiting=false;
    v->ending=now;
    v->closing=true;
    v->link.me.phase=VS_FINISH;
    v->link.me.finish=v->declined ? 2 : 1;
    v->done=!v->link.me.to;
}

static void decline(visit_link_t *v, uint32_t now)
{
    v->declined=true;
    visit_link_return(v,now);
}

void visit_link_answer(visit_link_t *v, bool allow, uint32_t now)
{
    if (!v->asking) return;
    if (!allow || now-v->prompt>=ANSWER_MS) {
        decline(v,now);
        return;
    }
    v->asking=false;
    v->away=true;
    v->link.me.data[VISIT_ANSWER]=v->link.other.from;
    v->link.me.phase=VS_READY;
}

void visit_link_cheer(visit_link_t *v, uint32_t now)
{
    if (!v->active) return;
    v->cheer=now;
    ++v->link.me.data[VISIT_HEART];
}

void visit_link_care(visit_link_t *v, unsigned action, uint32_t now)
{
    if (!v->active || v->away || action>VISIT_WAKE) return;
    ++v->care_serial;
    v->care_action=action;
    v->care_at=now;
    if (action<VISIT_WAKE) v->care_mask|=1u<<action;
    v->link.me.data[VISIT_CARE]=(v->care_serial<<3)|action;
    v->link.me.data[VISIT_CARE_MASK]=v->care_mask;
}

bool visit_link_leave_pile(visit_link_t *v)
{
    if (!v->active || !v->away || !(v->link.other.flags&VISIT_ACCEPTS_PILE) ||
        (v->link.me.flags&VISIT_LEFT_PILE)) return false;
    // Repeat through the last snapshot, even if the owner rings the bell.
    v->link.me.flags|=VISIT_LEFT_PILE;
    return true;
}

bool visit_link_take_pile(visit_link_t *v)
{
    const vs_frame_t *p=&v->link.other;
    // vs_accept has already checked both session IDs and sequence numbers.
    // Only an arrived guest can leave one. A cleaned pile stays gone.
    if (v->pile_taken || v->away || !(v->link.me.flags&VISIT_ACCEPTS_PILE) ||
        !(p->flags&VS_ACK) || !(p->flags&VISIT_LEFT_PILE) || (p->flags&VISIT_ACCEPTS_PILE) ||
        !(v->active || (v->closing && !v->done && p->phase==VS_FINISH))) return false;
    v->pile_taken=true;
    return true;
}

static void receive_care(visit_link_t *v, uint32_t now)
{
    const vs_frame_t *p=&v->link.other;
    unsigned event=p->data[VISIT_CARE], serial=event>>3, action=event&7u;
    uint32_t mask=p->data[VISIT_CARE_MASK];
    if (serial<=v->care_serial || action>VISIT_WAKE || mask>=(1u<<VISIT_WAKE)) return;
    if (action<VISIT_WAKE && !(mask&(1u<<action))) return;
    v->care_serial=serial;
    v->care_action=action;
    v->care_at=now;
    v->care_mask|=mask;
}

static bool visitor(const vs_link_t *link)
{
    uint32_t mine=link->me.data[VISIT_INTENT], theirs=link->other.data[VISIT_INTENT];
    if ((mine^theirs)&VISIT_REQUEST) return (mine&VISIT_REQUEST)!=0;
    if (link->visit_key && ((mine^theirs)&VISIT_LAST_AWAY)) return !(mine&VISIT_LAST_AWAY);
    return vs_left(link);
}

void visit_link_step(visit_link_t *v, uint32_t now)
{
    vs_link_t *l=&v->link;
    vs_frame_t *m=&l->me, *p=&l->other;
    if (v->done) return;
    if (v->closing) {
        if (now-v->ending>=RECALL_MS) v->done=true;
        return;
    }
    if (!m->to) return;

    // Echo the latest received sequence even while standing still. Check
    // both directions: receiving fresh frames alone can hide a one-way loss.
    if (!m->data[VISIT_ECHO] || p->data[VISIT_ECHO]>v->last_ack) {
        v->last_ack=p->data[VISIT_ECHO];
        v->progress=now;
    }
    m->data[VISIT_ECHO]=p->seq;
    if (l->lost || p->phase==VS_FINISH || now-l->seen>=STALE_MS ||
        now-v->progress>=STALE_MS || (v->active && now-v->started>=VISIT_MS)) {
        if (p->phase==VS_FINISH && p->finish==2) v->declined=true;
        visit_link_return(v,now);
        return;
    }
    if (!l->agreed) return;
    if (m->phase==VS_PAIRED) {
        bool mine=m->data[VISIT_INTENT]&VISIT_INVITE;
        bool theirs=p->data[VISIT_INTENT]&VISIT_INVITE;
        if (mine && theirs) {
            decline(v,now);
            return;
        }
        // Keep exchanging heartbeats while the recipient considers the
        // invitation. Even a simultaneous manual or scheduled trip waits.
        if (theirs || (mine && p->phase<VS_READY)) {
            if (!v->asking && !v->waiting) v->prompt=now;
            v->asking=theirs;
            v->waiting=mine;
            if (now-v->prompt>=ANSWER_MS) decline(v,now);
            return;
        }
        v->waiting=false;
        v->away=!mine && visitor(l);
        m->phase=VS_READY;
    }
    // The host offers a place, the visitor accepts, then the host confirms
    // the arrival. The owner keeps their cat until that last confirmation.
    if (p->phase<VS_READY) return;
    if (!v->away || p->phase==VS_PLAY) m->phase=VS_PLAY;
    if (p->phase!=VS_PLAY || (v->away && !(p->flags&VS_ACK))) return;
    if (!v->active) {
        v->started=now;
        v->active=true;
        m->flags|=VS_ACK;
        if (!v->away) m->flags|=VISIT_ACCEPTS_PILE;
        if (!v->key) v->key=vs_seed(l); // peer nonces are distinct
    }
    if (v->away) receive_care(v,now);
    if (p->data[VISIT_HEART]!=v->peer_cheer) {
        v->peer_cheer=p->data[VISIT_HEART];
        v->cheer=now;
    }
}
