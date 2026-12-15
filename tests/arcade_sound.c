#include <assert.h>
#include <stdlib.h>
static unsigned now_ms;
#define FIDGET_NOW_MS() now_ms
#include "fidget_sound.c"

static long energy(int tone,bool quiet)
{
    int16_t samples[441];
    fidget_note(tone,quiet);
    long total=0;
    for (int i=0;i<20;++i) {
        size_t n=fidget_pcm(samples,441,!i,0);
        for (size_t j=0;j<n;++j) total+=abs(samples[j]);
        if (n<441) return total;
    }
    assert(0);
    return 0;
}

static long level(const int16_t *s,int n)
{
    long sum=0;
    for (int i=0;i<n;++i) {
        assert(abs(s[i])<=29000);
        sum+=abs(s[i]);
    }
    return sum/n;
}

static void impact_and_pop(void)
{
    int16_t samples[4410];
    // Hard throws excite more of the shell. A wall hit should still have a
    // recognizable tail after 100 ms, even on a gentle bounce.
    long soft=0;
    for (int tone=30;tone<=34;++tone) {
        fidget_note(tone,false);
        assert(fidget_pcm(samples,4410,true,0)==4410);
        long knock=level(samples,220);
        if (tone==30) soft=knock;
        if (tone==34) assert(knock>soft*3/2);
        assert(level(samples+2205,441)>80);
        assert(level(samples+3969,441)<knock/20);
    }
    for (int tone=40;tone<=42;++tone) {
        fidget_note(tone,false);
        assert(fidget_pcm(samples,4410,true,0)==4410);
        // Sharp leading rupture, audible air through 20-40 ms, then quiet.
        long snap=level(samples,88);
        long air=level(samples+441,441);
        assert(snap>3000 && snap>air*2 && air>700);
        assert(level(samples+2646,441)==0);
    }
    // A single fast drag can cross a whole sheet between audio blocks.
    // Every burst starts within 160 ms, and the brush/ambient tails must
    // never leak into the next toy after cancellation.
    for (int k=0;k<20;++k) {
        for (int i=0;i<12;++i) fidget_note(40+(i+k)%3,false);
        assert(fidget_pcm(samples,3528,true,0)==3528 && !fidget_pending());
        for (int i=0;i<7;++i) assert(level(samples+i*441,441)>1300);
    }
    fidget_note(59,false);
    assert(fidget_pcm(samples,441,true,0)==441 && level(samples,441)>500);
    fidget_silence();
    assert(fidget_pcm(samples,441,false,0)==0);
}

static void friend_calls(void)
{
    int16_t samples[8820],queued[8820];
    int envelope[6][11];
    for (int id=0;id<6;++id) {
        int tone=60+id;
        // Reuse a seed so we compare the same performance in the toy and
        // on Home. Home gets the signed ID on every hardware callback.
        seed=12345;
        fidget_note(tone,false);
        size_t n=fidget_pcm(queued,8820,true,0);
        assert(n<8820 && !fidget_pending());
        for (int quiet=0;quiet<2;++quiet) {
            seed=12345;
            size_t used=0;
            while (used<8820) {
                size_t got=fidget_pcm(samples+used,441,!used,quiet?-tone:tone);
                used+=got;
                if (got<441) break;
            }
            assert(used==n && !fidget_pending());
            if (!quiet) {
                assert(!memcmp(samples,queued,n*sizeof(*samples)));
                assert(level(samples,661)>900 && level(samples+2425,663)>200);
                for (size_t i=0;i<n;++i) assert(abs(samples[i])<12000);
                for (int b=0;b<11;++b) envelope[id][b]=(int)level(samples+441*b,441);
            } else {
                long normal=level(queued,(int)n),soft=level(samples,(int)n);
                assert(soft*4>normal && soft*2<normal);
            }
        }
        // Distinct musical rhythms, not merely detuned copies.
        for (int k=0;k<id;++k) {
            int difference=0;
            for (int b=0;b<11;++b) difference+=abs(envelope[k][b]-envelope[id][b]);
            assert(difference>2000);
        }
    }
    // Cancelling a call must also silence its delayed answering notes.
    assert(fidget_pcm(samples,441,true,64)==441);
    fidget_silence();
    assert(!fidget_pcm(samples,441,false,64));
    assert(!fidget_pcm(samples,441,true,0));
}

int main(void)
{
    int tones[]={10,11,12,13,14,20,21,30,31,32,33,34,35,36,40,41,42,43,44,45,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65};
    for (size_t i=0;i<sizeof(tones)/sizeof(*tones);++i) {
        long loud=energy(tones[i],false), soft=energy(tones[i],true);
        assert(soft>10000 && soft*2<loud && soft*4>loud);
    }
    impact_and_pop();
    friend_calls();
    int16_t samples[2205];
    for (int i=10;i<=14;++i) fidget_note(i,false);
    assert(fidget_pcm(samples,2205,true,0)==2205 && !fidget_pending());
    for (int i=0;i<5;++i) assert(voices[i].left>0);
    for (int i=0;i<1000;++i) fidget_note(20,false);
    fidget_note(21,false);
    assert(fidget_pcm(samples,2205,false,0)==2205 && !fidget_pending());
    fidget_note(43,false);
    fidget_silence();
    assert(!fidget_pcm(samples,2205,false,0));
    assert(!fidget_pending());
    fidget_note(20,false);
    now_ms=400;
    assert(!fidget_pcm(samples,2205,true,0));
    assert(!fidget_pending());
    // Sustained sweeps span the hardware worker's old 250-block cutoff.
    for (int i=0;i<325;i++) {
        now_ms+=20;
        if (i%9==0) fidget_note(40+i/9%3,false);
        assert(fidget_pcm(samples,441,i==0,0)==441);
        if (i%9==0) {
            int peak=0;
            for (int j=0;j<441;j++) if (abs(samples[j])>peak) peak=abs(samples[j]);
            assert(peak>2000);
        }
    }
    fidget_silence();
    assert(!fidget_pcm(samples,441,false,0));
    return 0;
}
