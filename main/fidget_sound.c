#include "fidget_sound.h"
#include <stdatomic.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#define FIDGET_NOW_MS() ((uint32_t)(esp_timer_get_time()/1000))
#elif !defined(FIDGET_NOW_MS)
#define FIDGET_NOW_MS() 0u
#endif

// The UI may cross every string or several teeth between two audio blocks.
// Keep those events in order without queuing a separate amplifier start per hit.
enum { CAP=32, VOICES=5, HZ=22050 };
typedef struct { int tone; bool quiet; unsigned session; uint32_t stamp; } note_t;
static note_t queue[CAP];
static atomic_uint head,tail,session;

bool fidget_pending(void) { return atomic_load(&tail)!=atomic_load(&head); }
void fidget_silence(void) { atomic_fetch_add(&session,1); }

void fidget_note(int tone,bool quiet)
{
    unsigned h=atomic_load(&head),used=h-atomic_load(&tail);
    // Limit the delay on a very fast zip. Leave room for the end stop.
    if (used>=CAP || (tone==20 && used>=12)) return;
    queue[h%CAP]=(note_t){tone,quiet,atomic_load(&session),FIDGET_NOW_MS()};
    atomic_store(&head,h+1);
}

// A struck object has three different time scales. Air or surface noise
// dies out first, then a bright skin or rim vibration, then the body rings.
// Pitches are Hz, gains are peak PCM units, durations are milliseconds.
// The glide time controls the initial pitch transient independently of decay.
typedef struct {
    uint16_t start, end, glide, body, length;
    uint16_t ring_hz, ring, ring_ms;
    uint16_t air, air_ms;
} timbre_t;

static const timbre_t palette[]={
    // The five strings share a plucked envelope, tuned at strike time.
    [10]={523,523,10,6250,230,1046,3040,76,1820,12},
    [20]={2320,1530, 1,5200, 19,3860,2690,12,5300,10}, // tooth
    [21]={1490, 568, 2,7460, 53,2010,3380,25,6750,14}, // end stop

    // A ball compresses on contact, then the shell relaxes to nearly
    // the same hollow pitch. Stronger throws excite more of the rim.
    [30]={ 334, 226, 3,5830, 93, 673,2780,66,3190,21},
    [31]={ 355, 230, 3,7050, 99, 678,3260,68,4480,22},
    [32]={ 377, 235, 3,8240,107, 686,3880,70,5870,23},
    [33]={ 402, 240, 3,9510,115, 693,4620,72,7240,24},
    [34]={ 427, 245, 3,10900,123,708,5450,74,8930,25},
    [35]={1610,1320, 2,4620, 44,3090,1920,22,2830, 8}, // marble
    [36]={ 784,1570,57,5300,213,1175,3200,95,   0, 1},

    // Film rupture and a short pressure drop. Vary the cavity size.
    [40]={2320, 362, 1,10300,53,1670,3850,19,13600,20},
    [41]={2650, 438, 1,9820,47,2180,3580,17,13600,18},
    [42]={1960, 314, 1,10800,59,1570,4660,21,13900,24},
    [43]={ 508,1120,31,5560,101,1030,1380,29,1240,26}, // jump
    [44]={ 780,1510,14,5580, 78,2340,2020,41,   0, 1},
    [45]={ 468, 152,34,6300,163, 585,1640,85,2520,37},
    [50]={1855,1840, 1,5380,135,3140,3450,57,4500, 7}, // steel spheres
    [51]={1090, 830, 3,5690, 73,2290,3100,42,5900,13}, // lid
    [52]={2380, 935, 5,3140, 41,3500,2430,19,8210,33}, // wheel
    [53]={ 314, 125,26,2800,195, 485, 920,63,7730,173},// ignition
    [54]={1480,1080, 1,6440, 39,2560,3080,18,4910, 8}, // billiard balls
    [55]={ 527, 202, 8,6420,110, 655,1790,52,5460,64}, // pocket
    [56]={2360,2280, 1,4620, 82,3750,3090,29,6330,11}, // fracture
    [57]={3780,3780,29,3380,214,2750,3610,177,9010,152},
    [58]={1320, 767, 1,4620, 31,2180,2100,16,3720, 9}, // bearing
    [59]={ 785, 784,24, 824,191,1176,1060,122,5130,147}  // brush
};

typedef struct {
    float phase, step, end, glide, ring_phase, ring_step;
    float body, ring, air, body_decay, ring_decay, air_decay;
    float noise, rise, attack;
    int left,delay;
} voice_t;
static voice_t voices[VOICES];
static int gap,idle;
static unsigned current;
static uint32_t seed=1;

static float random_sample(void)
{
    seed=1664525*seed+1013904223;
    return ((int)(seed>>16)-32768)/32768.f;
}

// Approximately -46 dB after the indicated time. Set up once per note,
// keeping division, exp and trigonometry out of the sample loop.
static float decay(int ms) { return 1.f-5000.f/(HZ*ms); }

static void play(const timbre_t *p, float ratio, float gain, int delay, float attack)
{
    // Steal the quietest tail on busy sweeps. Picking the shortest
    // duration would let a long puff steal its own fresh snap.
    voice_t *v=voices;
    float least=1e6f;
    for (int i=0;i<VOICES;++i) {
        voice_t *candidate=voices+i;
        if (!candidate->left) { v=candidate; break; }
        float level=candidate->body+candidate->ring+candidate->air;
        if (level<least) { v=candidate; least=level; }
    }
    *v=(voice_t){
        .step=p->start*ratio/HZ, .end=p->end*ratio/HZ,
        .glide=1000.f/(HZ*p->glide), .ring_step=p->ring_hz*ratio/HZ,
        .body=p->body*gain, .ring=p->ring*gain, .air=p->air*gain,
        .body_decay=decay(p->length), .ring_decay=decay(p->ring_ms), .air_decay=decay(p->air_ms),
        .attack=attack, .delay=delay, .left=HZ*p->length/1000
    };
}

// Each friend has a two-syllable call. Keep a little variation between
// taps while preserving the pitch interval within one call.
enum { FRIEND_FIRST=60, FRIEND_FROG=63, FRIEND_AXOLOTL=64, FRIEND_LAST=65 };
static void chirp(int tone,bool quiet)
{
    static const struct {
        timbre_t first, reply;
        unsigned delay_ms;
    } calls[]={
        // Chick: two climbing peeps.
        {{880,1319,12,7100,112,2637,1170,67,910,51},
         {1046,1568,14,6740,131,3136,1130,65,860,54}, 92},
        // Bunny: a soft breath and a tiny, higher squeak.
        {{659,494,10,5570,124,988,1440,86,4260,93},
         {784,988,18,5790,112,1976,1200,73,2190,60}, 106},
        // Fox: one arched yip with a warm falling tail.
        {{494,1046,22,7800,156,1568,2080,94,2260,74},
         {1046,659,33,6160,176,1318,1610,125,1360,84}, 64},
        // Frog: throaty, descending ribbit.
        {{392,220,10,8490,131,493,3840,92,1530,71},
         {586,294,13,7920,152,588,3310,118,1760,91}, 88},
        // Axolotl: three little rising water drops.
        {{398,523, 6,6200,120,1046,1830,89,660,23},
         {605,784, 8,6490,136,1568,2020,92,680,22}, 122},
        // Penguin: a reedy, downward pair of honks.
        {{784,659,16,6140,127,1319,3260,120,1510,57},
         {587,494,18,7020,154,988,3640,138,1680,71}, 97}
    };
    _Static_assert(sizeof(calls)/sizeof(*calls)==FRIEND_LAST-FRIEND_FIRST+1,"Hatch calls");
    int k=tone-FRIEND_FIRST;
    float pitch=1.f+.016f*random_sample();
    float gain=quiet ? .34f : 1.f;
    play(&calls[k].first,pitch,gain,0,1.f/105);
    if (tone==FRIEND_FROG) play(&calls[k].first,pitch*.93f,gain*.56f,HZ*29/1000,1.f/64);
    if (tone==FRIEND_AXOLOTL) play(&calls[k].first,pitch*1.26f,gain*.88f,HZ*59/1000,1.f/84);
    play(&calls[k].reply,pitch,gain,HZ*calls[k].delay_ms/1000,1.f/118);
}

static void strike(note_t n,unsigned waiting)
{
    int t=n.tone;
    if (t>=FRIEND_FIRST && t<=FRIEND_LAST) {
        chirp(t,n.quiet);
        gap=480;
        return;
    }
    bool string=t>=10 && t<=14;
    if (string) {
        gap=480;
    } else if (t>=40 && t<=42) {
        // Keep quick pops distinct even when one swipe crosses a whole row.
        gap=waiting>=4 ? 214 : 480;
    } else {
        gap=t==52 ? 665 : 145;
    }
    unsigned id=string ? 10 : (unsigned)t;
    if (id>=sizeof(palette)/sizeof(*palette) || !palette[id].length) id=45;
    const timbre_t *p=&palette[id];
    static const float pitches[]={523.25f,587.33f,659.26f,783.99f,880};
    float ratio=string ? pitches[t-10]/523.f : 1.f+.026f*random_sample();
    float gain=n.quiet ? .34f : 1.f;
    if (id>=40 && id<=42 && waiting>=4) gain*=.82f;
    play(p,ratio,gain,0,t==59 ? 1.f/90 : string ? 1.f/23 : 1.f/7);
    if (id>=30 && id<=34) {
        // A softened wall reflection, carrying the shell vibration beyond
        // the initial thud. Only one extra voice is needed per rebound.
        static const timbre_t wall={394,205,9,5700,205,474,3050,145,4940,63};
        play(&wall,ratio,gain*(.54f+.115f*(id-30)),HZ*10/1000,1.f/131);
    } else if (id>=40 && id<=42) {
        // Air trails the snap as the film collapses.
        static const timbre_t puff={1240,265,4,6520,97,581,2760,72,12430,81};
        play(&puff,ratio,gain,HZ*4/1000,1.f/53);
    } else if (id==57) {
        // Small, differently sized chips hit in quick succession.
        for (int i=0;i<4;++i)
            play(&palette[56],1+.4f*random_sample(),gain*(.86f-.16f*i),366+i*i*292,1.f/7);
    }
}

// A parabolic sine approximation avoids per-sample transcendental calls.
static float wave(float p)
{
    float x=p<0.5f ? p*2 : p*2-2;
    return 4*x*(1-(x<0?-x:x));
}

static float render(voice_t *v)
{
    if (v->delay) { --v->delay; return 0; }
    float value=v->body*wave(v->phase)+v->ring*wave(v->ring_phase);
    if (v->air>.1f) {
        v->noise+=.69f*(random_sample()-v->noise);
        value+=v->noise*v->air;
        v->air*=v->air_decay;
    }
    v->phase+=v->step;
    if (v->phase>=1) v->phase-=1;
    v->step+=(v->end-v->step)*v->glide;
    v->ring_phase+=v->ring_step;
    if (v->ring_phase>=1) v->ring_phase-=1;
    v->body*=v->body_decay;
    v->ring*=v->ring_decay;
    if (v->rise<1.f) {
        value*=v->rise;
        v->rise+=v->attack;
    }
    if (--v->left<32) value*=v->left*(1.f/32);
    return value;
}

size_t fidget_pcm(int16_t *out,size_t count,bool first,int request)
{
    unsigned s=atomic_load(&session);
    // Drain the speaker here instead of in close_speaker(). This lets us
    // respond to the next tap while the previous note trails off.
    enum { IDLE=HZ/8 };
    if (first || current!=s) {
        memset(voices,0,sizeof(voices));
        gap=0; idle=IDLE;
        current=s;
    }
    // A Home reply is owned by the accepted speaker request. Do not post
    // a note to the UI queue when another sound might own the speaker.
    if (first && ((request>=FRIEND_FIRST && request<=FRIEND_LAST) ||
                  (request<=-FRIEND_FIRST && request>=-FRIEND_LAST)))
        chirp(request<0 ? -request : request,request<0);
    // Consume only the notes visible at the start of this block. A timer
    // or voice note may have kept the speaker busy since the original touch.
    unsigned t=atomic_load(&tail), end=atomic_load(&head);
    uint32_t now=FIDGET_NOW_MS();
    for (size_t i=0;i<count;++i) {
        if (!gap) {
            while (t!=end) {
                note_t n=queue[t++%CAP];
                atomic_store(&tail,t);
                if (n.session==current && now-n.stamp<=250) { strike(n,end-t); break; }
            }
        }
        if (gap) --gap;
        float sample=0;
        bool sounding=false;
        for (int j=0;j<VOICES;++j) {
            voice_t *v=&voices[j];
            if (!v->left) continue;
            sounding=true;
            sample+=render(v);
        }
        if (sounding) idle=0;
        else if (++idle>IDLE) return i;
        // Round only the highest peaks of overlapping bursts. The curve
        // meets unity gain at 18000 and flattens smoothly at 29000.
        float peak=sample<0 ? -sample : sample;
        if (peak>18000) {
            float over=peak-18000;
            if (over>22000) over=22000;
            peak=18000+over*(1.f-over*(1.f/44000));
            sample=sample<0 ? -peak : peak;
        }
        out[i]=(int16_t)sample;
    }
    return count;
}
