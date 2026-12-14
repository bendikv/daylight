#pragma once
#include "versus.h"

enum { VISIT_MEET=64, VISIT_BUDDY=65 };

typedef struct {
    vs_link_t link;
    uint32_t key, started, cheer;
    bool active, away, closing, done, pile_taken;
    bool asking, waiting, declined;
    uint32_t prompt;
    uint32_t last_ack, progress, peer_cheer, ending;
    uint8_t care_mask;
    unsigned care_serial, care_action;
    uint32_t care_at;
} visit_link_t;

// key=0 is an explicit first meeting. Copy the eight appearance bytes into
// link.me.look before starting the transport. Save key and away on arrival.
// A scheduled visit has both request_away and passive clear.
void visit_link_init(visit_link_t *v, uint32_t nonce, uint32_t key,
                     bool request_away, bool last_away, bool passive, uint32_t now);
// Request that the linked cat come here. Set before the first poll.
// The recipient stays on Home until its owner answers yes.
void visit_link_invite(visit_link_t *v);
void visit_link_answer(visit_link_t *v, bool allow, uint32_t now);
// Step after polling the radio. The owner of the radio sets the search
// deadline. Continue polling through closing until done to repeat the recall.
void visit_link_step(visit_link_t *v, uint32_t now);
void visit_link_cheer(visit_link_t *v, uint32_t now);
// Host caring for the guest. Bits 0..4 retain all completed actions this
// visit. Action 5 wakes the cat. Only a new serial restarts the animation.
enum { VISIT_WAKE=5 };
void visit_link_care(visit_link_t *v, unsigned action, uint32_t now);
// Two visit-only bits above VS_FIXED. Older hosts never advertise support,
// so their guests keep the pending meal for the trip home.
enum { VISIT_ACCEPTS_PILE=8, VISIT_LEFT_PILE=16 };
bool visit_link_leave_pile(visit_link_t *v);
bool visit_link_take_pile(visit_link_t *v);
void visit_link_return(visit_link_t *v, uint32_t now);

// Visit snapshots occupy eight words in the existing Versus packet. Filter
// them before vs_accept picks a peer, including the initial discovery frame.
enum { VISIT_TAG, VISIT_INTENT, VISIT_ECHO, VISIT_HEART, VISIT_ANSWER, VISIT_PRESENCE,
       VISIT_CARE, VISIT_CARE_MASK };
enum { VISIT_REQUEST=1, VISIT_LAST_AWAY=2, VISIT_PASSIVE=4, VISIT_INVITE=8 };

// A per-session match tag keeps unrelated pairs apart. As in Versus, the
// traffic is public. A matching tag does not establish a secure channel.
static inline uint32_t visit_tag(uint32_t key, uint32_t nonce)
{
    uint32_t tag=key^nonce;
    tag^=tag>>16;
    tag*=0x85ebca6bu;
    tag^=tag>>13;
    tag*=0xc2b2ae35u;
    return tag^(tag>>16);
}

static inline bool visit_accepts(const vs_link_t *link, const vs_frame_t *f)
{
    uint32_t intent=f->data[VISIT_INTENT], mine=link->me.data[VISIT_INTENT];
    if (f->phase==VS_COUNT || intent>15 || f->data[VISIT_ECHO]>link->me.seq) return false;
    if ((intent&VISIT_INVITE) && (intent&(VISIT_PASSIVE|VISIT_REQUEST))) return false;
    if (link->me.to && intent!=link->other.data[VISIT_INTENT]) return false;
    if (link->me.slot==VISIT_MEET)
        return !link->visit_key && !(intent&(VISIT_PASSIVE|VISIT_INVITE)) && !f->data[VISIT_TAG];
    // An ordinary Ready frame can never double as an invitation response.
    if (f->phase==VS_READY || f->phase==VS_PLAY) {
        if ((mine&VISIT_INVITE) && f->data[VISIT_ANSWER]!=link->me.from) return false;
        if ((intent&VISIT_INVITE) && link->me.data[VISIT_ANSWER]!=f->from) return false;
    }
    return link->visit_key && f->data[VISIT_TAG]==visit_tag(link->visit_key,f->from) &&
           !(intent & mine & VISIT_PASSIVE);
}
