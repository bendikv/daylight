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

int main(void)
{
    int tones[]={10,11,12,13,14,20,21,30,31,32,33,34,35,36,40,41,42,43,44,45,50,51,52,53,54,55,56,57,58};
    for (size_t i=0;i<sizeof(tones)/sizeof(*tones);++i) {
        long loud=energy(tones[i],false), soft=energy(tones[i],true);
        assert(soft>10000 && soft*2<loud && soft*4>loud);
    }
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
    return 0;
}
