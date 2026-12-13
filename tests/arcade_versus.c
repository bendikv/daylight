// Two endpoints exchange copies of actual session frames. No shared clocks,
// simulated keyboard input or ESP libraries are required for this test.
#include <assert.h>
#include <stdio.h>
#include "../boards/emodot/versus.c"
#include "../boards/emodot/versus_net.c"

static bool send_frame(vs_link_t *from,vs_link_t *to,uint32_t now)
{
    vs_frame_t frame=from->me;
    frame.seq=++from->me.seq;
    return vs_accept(to,&frame,now);
}

static void reject(vs_link_t *receiver,vs_frame_t frame)
{
    unsigned char before[sizeof(*receiver)];
    memcpy(before,receiver,sizeof(before));
    assert(!vs_accept(receiver,&frame,1234));
    // Spurious traffic must not refresh the watchdog or alter the pairing.
    assert(!memcmp(before,receiver,sizeof(before)));
}

static void filter(void)
{
    vs_link_t a,b,c;
    vs_init(&a,2,0,25);
    vs_init(&b,2,300,100);
    vs_init(&c,2,600,100);
    assert(a.me.from && !a.me.to && a.me.phase==VS_FIND && !a.agreed);
    vs_frame_t f=b.me;
    reject(&a,f); // old sequence
    f.seq=1;
    vs_frame_t bad=f;
    bad.magic++;
    reject(&a,bad);
    bad=f; bad.slot=0; reject(&a,bad);
    bad=f; bad.from=a.me.from; reject(&a,bad);
    bad=f; bad.from=0; reject(&a,bad);
    bad=f; bad.to=c.me.from; reject(&a,bad);
    bad=f; bad.phase=VS_PAIRED; reject(&a,bad); // broadcast must be discovery
    bad=f; bad.phase=VS_PLAY; bad.to=a.me.from; reject(&a,bad);
    assert(send_frame(&b,&a,50));
    assert(a.me.to==b.me.from && a.me.phase==VS_PAIRED && !a.agreed);
    reject(&a,f);
    c.me.seq=5;
    reject(&a,c.me); // third cat cannot evict the selected opponent
    assert(send_frame(&a,&b,110));
    assert(b.agreed && b.me.to==a.me.from);
    assert(send_frame(&b,&a,60));
    assert(a.agreed);
    f=b.me;
    f.seq+=2;
    bad=f; bad.phase=VS_QUIT+1; reject(&a,bad);
    bad=f; bad.phase=VS_FINISH; reject(&a,bad);
    bad=f; bad.finish=3; reject(&a,bad);
    bad=f; bad.phase=VS_COUNT; bad.ms=3001; reject(&a,bad);
    bad=f; bad.score=1000000; reject(&a,bad);
    bad=f; bad.ms=3600001; reject(&a,bad);
    bad=f; bad.phase=VS_FIND; bad.to=0; reject(&a,bad); // no phase rollback
    f.phase=VS_READY;
    assert(vs_accept(&a,&f,80));
    f.seq--;
    reject(&a,f);
}

static void timeouts(void)
{
    vs_link_t a,b,c;
    uint32_t base=UINT32_MAX-200;
    vs_init(&a,2,1,base);
    vs_init(&b,2,2,base);
    vs_init(&c,2,3,base);
    vs_step(&a,base+60001);
    assert(a.lost);
    vs_init(&a,2,1,base);
    assert(send_frame(&b,&a,base));
    vs_step(&a,base+5501);
    assert(!a.lost && a.me.phase==VS_FIND && !a.me.to && !a.other.from);
    // A one-sided sighting times out and allows a fresh opponent.
    assert(send_frame(&c,&a,base+5550));
    assert(send_frame(&a,&c,base+5560));
    assert(send_frame(&c,&a,base+5570));
    assert(a.agreed && c.agreed && a.me.to==c.me.from);
    assert(!vs_hold(&a,a.seen+749));
    assert(vs_hold(&a,a.seen+750));
    vs_step(&a,a.seen+5400);
    assert(!a.lost);
    vs_step(&a,a.seen+5501);
    assert(a.lost);
    a.me.phase=VS_QUIT;
    assert(!send_frame(&a,&c,base+5600));
    assert(c.lost);
}

static void interrupted_countdown(void)
{
    vs_link_t a,b;
    vs_init(&a,2,1,0);
    vs_init(&b,2,2,0);
    assert(send_frame(&b,&a,0));
    assert(send_frame(&a,&b,0));
    assert(send_frame(&b,&a,0));
    a.me.phase=b.me.phase=VS_READY;
    assert(send_frame(&b,&a,0));
    vs_step(&a,0);
    assert(send_frame(&a,&b,0));
    vs_step(&b,0);
    assert(send_frame(&b,&a,0));
    // An expired timer alone must never launch a match while disconnected.
    vs_step(&a,3100);
    vs_step(&b,3100);
    assert(a.me.phase==VS_COUNT && b.me.phase==VS_COUNT);
    assert(send_frame(&a,&b,3500));
    assert(send_frame(&b,&a,3500));
    vs_step(&a,3500);
    vs_step(&b,3500);
    assert(a.me.phase==VS_PLAY && b.me.phase==VS_PLAY);
}

static void exchange(int slot,bool swap)
{
    vs_link_t a,b;
    // The two uptime counters deliberately disagree and one wraps mid-match.
    const uint32_t ta=UINT32_MAX-900, tb=559237;
    vs_init(&a,slot,swap?901:119,ta);
    vs_init(&b,slot,swap?119:901,tb);
    a.me.look[0]=4;
    b.me.look[0]=6;
    assert(send_frame(&b,&a,ta));
    assert(send_frame(&a,&b,tb));
    assert(send_frame(&b,&a,ta));
    assert(vs_left(&a)!=vs_left(&b) && vs_left(&a)!=swap);
    assert(vs_seed(&a) && vs_seed(&a)==vs_seed(&b));
    assert(a.other.look[0]==6 && b.other.look[0]==4);

    a.me.phase=VS_READY;
    assert(send_frame(&a,&b,tb+10));
    vs_step(&b,tb+10);
    vs_step(&a,ta+10);
    assert(a.me.phase==VS_READY && b.me.phase==VS_PAIRED);
    b.me.phase=VS_READY;
    int start_a=-1,start_b=-1,drops=0;
    for(int t=50;t<=4000;t+=50) {
        vs_step(&a,ta+t);
        vs_step(&b,tb+t);
        if(a.me.phase==VS_PLAY && start_a<0)start_a=t;
        if(b.me.phase==VS_PLAY && start_b<0)start_b=t;
        // Lose the first four countdown announcements, then duplicate frames.
        bool da=a.me.phase==VS_COUNT && vs_left(&a) && drops<4;
        bool db=b.me.phase==VS_COUNT && vs_left(&b) && drops<4;
        if(da){ ++a.me.seq; ++drops; }
        else { assert(send_frame(&a,&b,tb+t)); reject(&b,a.me); }
        if(db){ ++b.me.seq; ++drops; }
        else { assert(send_frame(&b,&a,ta+t)); reject(&a,b.me); }
        if(start_a>=0 && start_b>=0)break;
    }
    assert(drops==4 && !a.lost && !b.lost);
    assert(start_a>=3000 && start_b>=3000);
    assert(start_a-start_b<=50 && start_b-start_a<=50);
    assert(send_frame(&b,&a,ta+4040));
    assert(!vs_hold(&a,ta+4050));
    a.me.flags|=VS_HOLD;
    assert(send_frame(&a,&b,tb+4050));
    assert(vs_hold(&a,ta+4050) && vs_hold(&b,tb+4050));
    a.me.flags&=~VS_HOLD;
    a.me.score=3;
    a.me.data[7]=0xfedcba98u;
    assert(send_frame(&a,&b,tb+4100));
    assert(send_frame(&b,&a,ta+4100));
    assert(!vs_hold(&a,ta+4100) && !vs_hold(&b,tb+4100));
    assert(b.other.score==3 && b.other.data[7]==0xfedcba98u);
    assert(vs_hold(&b,tb+4900)); // link stalled
    assert(send_frame(&a,&b,tb+4950));
    assert(!vs_hold(&b,tb+4950));

    a.me.phase=VS_FINISH;
    a.me.finish=2;
    ++a.me.seq; // first result lost
    assert(send_frame(&a,&b,tb+5000));
    assert((b.me.flags&VS_ACK) && !(a.me.flags&VS_ACK));
    b.me.phase=VS_FINISH;
    b.me.finish=1;
    assert(send_frame(&b,&a,ta+5050));
    assert(send_frame(&a,&b,tb+5100));
    assert((a.other.flags&VS_ACK) && (b.other.flags&VS_ACK));
    assert(vs_result(&a)==1 && vs_result(&b)==-1);
    a.me.phase=VS_QUIT;
    assert(!send_frame(&a,&b,tb+5150) && !b.lost);
}

static void outcomes(void)
{
    for(int slot=0;slot<10;++slot) {
        if(!vs_supported(slot))continue;
        vs_link_t v={.me={.slot=slot,.score=4,.finish=1},
                     .other={.slot=slot,.score=4,.finish=1}};
        assert(!vs_result(&v));
        ++v.other.score;
        assert(vs_result(&v)==-1);
        v.me.finish=2;
        if(slot<7) {
            assert(vs_result(&v)==-1); // score race
            continue;
        }
        assert(vs_result(&v)==1); // solved before timeout
        v.other.finish=2;
        v.me.ms=10100;
        v.other.ms=10175;
        assert(!vs_result(&v));
        ++v.other.ms;
        assert(vs_result(&v)==1);
        v.me.ms=11200;
        assert(vs_result(&v)==-1);
        v.other.data[0]=5;
        v.me.data[0]=4;
        assert(vs_result(&v)==(slot==8?1:-1)); // parcel uses fewer pushes
    }
}

static void desktop(void)
{
    vs_link_t a;
    vs_init(&a,2,17,0);
    assert(vs_transport_begin());
    for(unsigned t=0;t<500;t+=50)assert(vs_transport_poll(&a,t));
    assert(!a.me.to); // no invisible opponent in interactive desktop runs
    vs_simulate_peer(true);
    for(unsigned t=500;t<4500;t+=50) {
        assert(vs_transport_poll(&a,t));
        if(a.me.phase==VS_PAIRED && a.agreed)a.me.phase=VS_READY;
        vs_step(&a,t);
    }
    assert(a.me.phase==VS_PLAY && a.other.phase==VS_PLAY);
    a.me.phase=VS_FINISH;
    a.me.finish=2;
    a.me.score=5;
    assert(vs_transport_poll(&a,4500));
    assert(a.other.phase==VS_FINISH && (a.other.flags&VS_ACK) && vs_result(&a)==1);
    vs_transport_end(&a);
    vs_simulate_peer(false);
}

static void lobby_names(void)
{
    vs_link_t a,b;
    vs_init(&a,2,123,0);
    vs_init(&b,2,456,0);
    const char *name="Абвгдеёжзийк";
    assert(strlen(name)==VS_NAME_BYTES);
    vs_set_name(&a,name);
    vs_set_name(&b,"Pip");
    a.me.seq++;
    vs_frame_t f=vs_packet(&a);
    assert(!memcmp(&f,&a.me,sizeof(f)) && vs_accept(&b,&f,1));
    b.me.seq++;
    f=vs_packet(&b);
    assert(!memcmp(&f,&b.me,sizeof(f)) && vs_accept(&a,&f,2));
    assert(!a.peer_name[0]);
    for(int phase=VS_PAIRED;phase<=VS_COUNT;phase++) {
        a.me.phase=b.me.phase=phase;
        a.me.seq++;
        f=vs_packet(&a);
        assert(vs_accept(&b,&f,3) && !strcmp(b.peer_name,name) && !b.other.data[0]);
        b.me.seq++;
        f=vs_packet(&b);
        assert(vs_accept(&a,&f,4) && !strcmp(a.peer_name,"Pip"));
    }
    a.me.phase=VS_PLAY;
    a.me.seq++;
    a.me.data[0]=NAME_MARK;
    a.me.data[1]=555;
    f=vs_packet(&a);
    assert(!memcmp(&f,&a.me,sizeof(f)) && vs_accept(&b,&f,5));
    assert(b.other.data[1]==555 && !strcmp(b.peer_name,name));
    a.me.slot=VISIT_BUDDY;
    a.me.phase=VS_PAIRED;
    f=vs_packet(&a);
    assert(!memcmp(&f,&a.me,sizeof(f)));
    vs_init(&a,2,123,0);
    assert(!a.peer_name[0] && !a.local_name[0]);
}

int main(void)
{
    const unsigned limits[]={30000,0,0,0,45000,30000,45000,60000,60000,60000};
    assert(!vs_supported(-1) && !vs_supported(10));
    for(int slot=0;slot<10;slot++) {
        assert(vs_supported(slot)==(slot!=1 && slot!=3));
        assert(vs_limit(slot)==limits[slot]);
        if(vs_supported(slot)){ exchange(slot,false); exchange(slot,true); }
    }
    lobby_names();
    filter();
    timeouts();
    interrupted_countdown();
    outcomes();
    desktop();
    puts("Versus: discovery, filtering, countdown loss, pause, timeout, results and desktop endpoint passed.");
}
