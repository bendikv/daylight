// Two independent Home loops exchanging the same snapshots as the radio.
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include "../main/versus.c"
#include "../main/visit_link.c"
#include "../main/paw_steps.h"

static void paw_test(void)
{
    int16_t pcm[1400];
    int peaks[4]={0};
    for(int req=0;req<4;req++) {
        size_t total=0;
        for(size_t n=0;(n=paw_block(pcm+total,100,total==0,req));) {
            total+=n;
            assert(total<=1323);
        }
        assert(total==1323 && pcm[0]==0 && pcm[1322]==0);
        for(size_t i=0;i<total;i++)
            if(abs(pcm[i])>peaks[req])peaks[req]=abs(pcm[i]);
        assert(peaks[req]>400 && peaks[req]<5000);
    }
    assert(peaks[2]>3*peaks[0] && peaks[3]>3*peaks[1] && peaks[2]!=peaks[3]);
}

static const uint8_t blue[8]={11,1,3,5,25,3,0,5}, rose[8]={7,6,5,0,7,0,0,0};
static visit_link_t a,b;
static uint32_t ta,tb;
static const unsigned period=100;

static void setup(uint32_t key, unsigned id1, unsigned id2, unsigned intent1, unsigned intent2)
{
    ta=UINT32_MAX-350;
    tb=8910245;
    visit_link_init(&a,id1,key,intent1&1,intent1&2,intent1&4,ta);
    visit_link_init(&b,id2,key,intent2&1,intent2&2,intent2&4,tb);
    memcpy(a.link.me.look,blue,8);
    memcpy(b.link.me.look,rose,8);
    assert(!a.active && !b.active && a.link.me.slot==(key ? VISIT_BUDDY : VISIT_MEET));
}

static void reject(vs_link_t *v, const vs_frame_t *packet)
{
    vs_link_t snapshot=*v;
    assert(!vs_accept(v,packet,0));
    assert(!memcmp(v,&snapshot,sizeof(snapshot)));
}

static void filter(void)
{
    setup(157,23,185,0,VISIT_PASSIVE);
    vs_frame_t p=b.link.me;
    ++p.seq;
    visit_link_t stranger;
    visit_link_init(&stranger,30,158,false,false,false,100);
    reject(&stranger.link,&p); // different buddy
    visit_link_init(&stranger,30,0,false,false,false,100);
    reject(&stranger.link,&p); // first meeting must be explicit on both
    vs_frame_t wrong=p;
    wrong.slot=VISIT_MEET;
    reject(&a.link,&wrong);
    wrong=p;
    wrong.from=190;
    reject(&a.link,&wrong); // tags belong to one session
    wrong=p;
    wrong.data[VISIT_ECHO]=50;
    reject(&a.link,&wrong); // cannot echo a future sequence
    assert(vs_accept(&a.link,&p,ta));
    p.seq++;
    p.data[VISIT_INTENT]=VISIT_REQUEST;
    reject(&a.link,&p); // cannot change roles once paired
    setup(157,22,185,VISIT_PASSIVE,VISIT_PASSIVE);
    ++a.link.me.seq;
    ++b.link.me.seq;
    assert(!vs_accept(&a.link,&b.link.me,ta));
    assert(!a.link.nearby); // a one-way beacon is not enough
    assert(!vs_accept(&b.link,&a.link.me,tb));
    ++b.link.me.seq;
    assert(!vs_accept(&a.link,&b.link.me,ta));
    assert(a.link.nearby && b.link.nearby);
    assert(a.link.confirmed==ta && b.link.confirmed==tb);
    assert(!a.link.me.to && !b.link.me.to);
    visit_link_return(&a,ta);
    assert(a.done && !a.active);
}

static void exchange(bool ab, bool ba)
{
    ta+=period;
    tb+=period;
    vs_frame_t pa=a.link.me, pb=b.link.me;
    pa.seq=++a.link.me.seq;
    pb.seq=++b.link.me.seq;
    if(ab && !a.done) {
        vs_accept(&b.link,&pa,tb);
        reject(&b.link,&pa); // duplicates cannot advance the clock
    }
    if(ba && !b.done) {
        vs_accept(&a.link,&pb,ta);
        reject(&a.link,&pb);
    }
    visit_link_step(&a,ta);
    visit_link_step(&b,tb);
}

static void join(bool away)
{
    for (int i=1;i<=30 && !(a.active && b.active);i++) {
        exchange(i%3!=1,i%3!=0); // lose different packets in each direction
        if (a.active && a.away) assert(b.active);
        if (b.active && b.away) assert(a.active);
    }
    assert(a.active && b.active && a.away==away && b.away!=away);
    assert(a.key && a.key==b.key);
    assert(!memcmp(a.link.other.look,rose,8) && !memcmp(b.link.other.look,blue,8));
    assert(ta-a.cheer>=2000 && tb-b.cheer>=2000);
}

static void roles(void)
{
    setup(0,11,13,0,0);
    join(true);
    uint32_t key=a.key;
    setup(key,1,9,VISIT_LAST_AWAY,VISIT_PASSIVE);
    join(false);
    assert(a.key==key);
    setup(key,34,3,VISIT_PASSIVE,VISIT_LAST_AWAY);
    join(true);
    setup(key,34,3,VISIT_REQUEST|VISIT_LAST_AWAY,VISIT_PASSIVE);
    join(true); // manual request takes precedence over alternating roles
    setup(key,1,9,0,VISIT_REQUEST|VISIT_LAST_AWAY);
    join(false);
    setup(key,4,2,VISIT_REQUEST,VISIT_REQUEST);
    join(false); // both press Visit now
    setup(0,11,13,0,0);
    for (int i=0;i<4;i++) exchange(true,false);
    assert(!a.active && !b.active);
    for (int i=0;i<26;i++){
        exchange(true,!(b.link.me.flags&VS_ACK));
        assert(!a.active); // owner still sees their own cat without confirmation
    }
    assert(!b.active);
}

static void care(void)
{
    setup(97,1,5,VISIT_PASSIVE,VISIT_REQUEST);
    visit_link_care(&a,0,ta);
    assert(!a.care_serial);
    join(false);
    visit_link_care(&b,0,tb); // the visiting cat's owner cannot act as host
    visit_link_care(&a,6,ta);
    assert(!a.care_serial && !b.care_serial);
    assert(!b.link.me.data[VISIT_CARE] && !b.link.me.data[VISIT_CARE_MASK]);
    uint32_t ca=a.cheer, cb=b.cheer;
    visit_link_care(&a,0,ta); // feed
    assert(a.care_serial==1 && a.care_at==ta && a.care_action==0 && a.care_mask==1);
    exchange(false,true);
    assert(!b.care_serial);
    visit_link_care(&a,1,ta); // play before the first feed frame got through
    exchange(true,true);
    assert(b.care_at==tb && b.care_serial==2 && b.care_action==1 && b.care_mask==3);
    assert(ca==a.cheer && cb==b.cheer);
    visit_link_cheer(&a,ta);
    exchange(true,true);
    assert(b.cheer==tb && tb-b.care_at==period && b.care_serial==2);
    visit_link_care(&a,1,ta); // a second deliberate tap can replay the animation
    exchange(true,true);
    assert(b.care_at==tb && b.care_serial==3 && b.care_mask==3 && tb-b.cheer==period);
    visit_link_return(&a,ta);
    visit_link_care(&a,2,ta);
    assert(a.care_serial==3);

    setup(97,1,5,VISIT_REQUEST,VISIT_PASSIVE);
    join(true);
    assert(!a.care_serial && !b.care_serial && !a.care_mask && !b.care_mask);
    // Even a care payload from the wrong endpoint cannot affect the host.
    a.link.me.data[VISIT_CARE]=8;
    a.link.me.data[VISIT_CARE_MASK]=1;
    exchange(true,true);
    assert(!b.care_serial && !b.care_mask);
    for(unsigned action=2;action<=4;++action)visit_link_care(&b,action,tb);
    exchange(true,false);
    exchange(true,true);
    assert(a.care_serial==3 && a.care_at==ta && a.care_mask==28 && a.care_action==4);
    visit_link_care(&b,VISIT_WAKE,tb);
    exchange(true,true);
    assert(a.care_action==VISIT_WAKE && a.care_serial==4 && a.care_at==ta && a.care_mask==28);
    exchange(true,true);
    assert(ta-a.care_at==period);
}

static void piles(void)
{
    setup(97,1,5,VISIT_PASSIVE,VISIT_REQUEST);
    assert(!visit_link_leave_pile(&b) && !visit_link_take_pile(&a));
    join(false);
    assert(!visit_link_leave_pile(&a)); // host cannot send
    assert(!visit_link_take_pile(&a) && !visit_link_take_pile(&b));
    // A guest on newer firmware must keep its timer with an older host.
    a.link.me.flags&=~VISIT_ACCEPTS_PILE;
    exchange(true,true);
    assert(!visit_link_leave_pile(&b));
    a.link.me.flags|=VISIT_ACCEPTS_PILE;
    visit_link_care(&a,0,ta);
    exchange(true,true);
    assert(b.care_mask==1 && visit_link_leave_pile(&b));
    assert(!visit_link_leave_pile(&b));
    exchange(true,false); // lose the first pile report
    assert(!visit_link_take_pile(&a));
    exchange(true,true);
    assert(visit_link_take_pile(&a));
    assert(!visit_link_take_pile(&a)); // already cleaned
    vs_frame_t old=b.link.me;
    old.seq++;
    visit_link_cheer(&a,ta);
    visit_link_care(&a,3,ta);
    exchange(true,true);
    assert(b.care_mask==9 && b.cheer==tb);
    assert(!visit_link_take_pile(&a) && !visit_link_take_pile(&b));

    // The next session starts clean, with roles reversed.
    setup(97,7,12,VISIT_REQUEST,VISIT_PASSIVE);
    join(true);
    reject(&a.link,&old);
    assert(!visit_link_take_pile(&b));
    b.link.me.flags|=VISIT_LEFT_PILE; // wrongly echoed by the host
    exchange(true,true);
    assert(!visit_link_take_pile(&a));
    b.link.me.flags&=~VISIT_LEFT_PILE;
    assert(visit_link_leave_pile(&a));
    visit_link_return(&a,ta); // recall before the next radio poll
    exchange(true,true);
    assert(b.closing && visit_link_take_pile(&b));
    exchange(true,true);
    assert(!visit_link_take_pile(&b));
    assert(!visit_link_leave_pile(&a));
}

static void recall(void)
{
    setup(97,1,5,VISIT_REQUEST,VISIT_PASSIVE);
    join(true);
    visit_link_cheer(&a,ta);
    assert(a.cheer==ta);
    exchange(false,true);
    exchange(true,true);
    assert(b.cheer==tb);
    exchange(true,true);
    assert(tb-b.cheer==period); // a repeated frame does not restart the heart
    visit_link_cheer(&b,tb);
    exchange(true,true);
    assert(a.cheer==ta);
    visit_link_return(&a,ta);
    assert(!a.active && a.closing && !a.done && b.active);
    for (int i=0;i<3;i++) exchange(false,true);
    exchange(true,true);
    assert(!b.active && b.closing && !a.done);
    visit_link_return(&a,ta); // repeated tap cannot extend the teardown
    exchange(true,true);
    assert(a.done && !b.done);
    for (int i=0;i<5;i++) exchange(false,false);
    assert(a.done && b.done && !a.active && !b.active);
}

static void disconnected(void)
{
    // Lose both directions, then just one. The surviving receiver must
    // notice its own progress has stopped even when it still hears a peer.
    for(int direction=0;direction<3;direction++) {
        setup(74,123,99,0,0);
        join(false);
        for(int i=0;i<5;i++) exchange(true,true);
        for(int i=0;i<20;i++) {
            if(direction==1) {
                ++b.link.me.seq;
                assert(vs_accept(&a.link,&b.link.me,ta+period));
                // A frozen peer keeps sending old ACKs with fresh sequences.
                ta+=period;
                visit_link_step(&a,ta);
            } else exchange(direction==2,false);
        }
        assert(!a.active && a.closing);
        if(direction!=1) assert(!b.active && b.closing);
    }
    setup(67,777,101,VISIT_REQUEST,0);
    join(true);
    for(int i=0;i<280;i++) exchange(true,true);
    assert(a.active && b.active);
    for(int i=0;i<30;i++) exchange(true,true);
    assert(a.done && b.done && !a.active && !b.active);
}

static void invite(unsigned receiver_mode)
{
    setup(92,1,4,VISIT_REQUEST,receiver_mode);
    visit_link_invite(&a);
    assert(a.link.me.data[VISIT_INTENT]==VISIT_INVITE);
    assert(!a.waiting && !b.asking);
    for(int i=0;i<12;i++) exchange(i%4!=0,i%3!=0);
    assert(a.waiting && b.asking && !a.asking && !b.waiting);
    assert(!a.active && !b.active && !a.away && !b.away);
    assert(a.link.me.phase==VS_PAIRED && b.link.me.phase==VS_PAIRED);
}

static void invitations(void)
{
    // Unlinked first meetings cannot request a transfer.
    setup(0,2,5,0,0);
    visit_link_invite(&a);
    assert(!a.link.me.data[VISIT_INTENT]);
    // Passive, scheduled and simultaneous "Visit now" all wait for a tap.
    const unsigned modes[]={VISIT_PASSIVE,0,VISIT_REQUEST};
    for(unsigned i=0;i<sizeof(modes)/sizeof(*modes);++i) {
        invite(modes[i]);
        visit_link_answer(&a,true,ta); // the inviter cannot consent for its buddy
        vs_frame_t bad=b.link.me;
        ++bad.seq;
        bad.phase=VS_READY;
        reject(&a.link,&bad);
        for(int j=0;j<130;j++) exchange(j%3!=0,j%4!=2);
        assert(a.waiting && b.asking && !a.active && !b.active);
        visit_link_answer(&b,true,tb);
        assert(!b.asking && !b.active && !a.active);
        visit_link_answer(&b,false,tb); // second tap after the prompt closed
        join(false);
        assert(!a.waiting && !a.declined && !b.declined);
        visit_link_return(&b,tb);
        exchange(true,true);
        assert(!a.active && !b.active);
    }
    // The other direction uses the inviter as host even if the previous
    // trip and nonce ordering would have selected the opposite direction.
    setup(55,23,4,VISIT_LAST_AWAY|VISIT_PASSIVE,0);
    visit_link_invite(&b);
    for(int i=0;i<6;i++) exchange(true,true);
    assert(a.asking && b.waiting);
    visit_link_answer(&a,true,ta);
    join(true);

    invite(VISIT_PASSIVE);
    visit_link_answer(&b,false,tb);
    assert(b.declined && !b.asking && b.closing && !b.done);
    assert(b.link.me.phase==VS_FINISH && b.link.me.finish==2);
    for(int i=0;i<3;i++) exchange(true,false);
    assert(a.waiting);
    exchange(true,true);
    assert(a.declined && !a.waiting && a.closing && !a.active);

    invite(0);
    visit_link_return(&a,ta);
    exchange(true,true);
    assert(!a.waiting && !b.asking && b.closing && !b.declined);

    invite(0);
    for(int i=0;i<210;i++) exchange(true,true);
    assert(a.done && b.done && a.declined && b.declined && !a.waiting && !b.asking);
    visit_link_answer(&b,true,tb);
    assert(!b.active && b.done);
    invite(0);
    visit_link_answer(&b,true,b.prompt+20000u);
    assert(b.declined && b.closing && !b.active);

    invite(VISIT_REQUEST);
    for(int i=0;i<25;i++) exchange(true,false);
    assert(!a.waiting && !b.asking && !a.active && !b.active);
    assert(!a.declined && !b.declined);

    setup(17,8,1,0,0);
    visit_link_invite(&a);
    visit_link_invite(&b);
    for(int i=0;i<12;i++) exchange(i%4!=0,true);
    assert(a.done && b.done && a.declined && b.declined);
    assert(!a.active && !b.active && !a.asking && !b.asking);
}

int main(void)
{
    paw_test();
    filter();
    roles();
    care();
    piles();
    recall();
    disconnected();
    invitations();
    puts("Visits: buddy selection, turn taking, invitations, two-way arrival, care, piles, cheer, bell and timeout passed.");
    return 0;
}
