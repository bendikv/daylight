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

typedef struct {
    float phase,step,bend,gain,harmonic,noise;
    int left,length;
} voice_t;
static voice_t voices[VOICES];
static int gap,idle;
static unsigned current;

static void strike(note_t n)
{
    int t=n.tone, len=930, wait=250;
    float hz=600, end=440, amp=4700, overtone=0.16f, noise=0;
    if (t>=10 && t<=14) {
        hz=(float[]){523.25f,587.33f,659.26f,783.99f,880}[t-10];
        end=hz*0.993f; len=4250; wait=480; overtone=0.36f;
    } else if (t==20 || t==21) {
        bool stop=t==21;
        hz=stop?1430:2520; end=stop?550:1460; amp=stop?6100:4080;
        len=stop?940:410; wait=158; noise=0.41f; overtone=0.33f;
    } else if (t>=30 && t<=35) {
        int force=t==35?1:t-30;
        hz=710+force*148; end=hz*0.59f; amp=2800+850*force;
        len=920+force*86; overtone=0.32f; noise=0.08f;
    } else if (t==36 || t==44) {
        hz=780; end=1510; len=t==36?3650:1080;
    } else if (t>=40 && t<=42) {
        hz=1110+(t-40)*120; end=195; amp=6650;
        len=1240; wait=400; noise=0.24f;
    } else if (t==43) {
        hz=510; end=1080; len=1540;
    } else if (t==50) { // short steel contact with a bright ring
        hz=1830; end=1710; amp=4900; len=1300; overtone=.51f; noise=.16f;
    } else if (t==51) {
        hz=1170; end=460; len=1380; noise=.42f; overtone=.32f;
    } else if (t==52) {
        hz=2410; end=890; len=960; noise=1.4f; wait=665; amp=3400;
    } else if (t==53) {
        hz=320; end=114; len=3800; noise=1.6f; amp=2700;
    } else if (t==54 || t==55) { // pool ball and felt pocket
        hz=t==54?1240:514; end=t==54?810:140;
        len=t==54?730:1800; noise=.22f; overtone=.33f;
    } else if (t==56) {
        hz=2170; end=1840; len=902; noise=.55f; overtone=.35f;
    } else if (t==57) {
        hz=2380; end=840; len=3550; noise=1.25f; overtone=.59f; amp=3880;
    } else if (t==58) {
        hz=1280; end=680; len=570; amp=3200; noise=.48f; overtone=.29f;
    } else {
        hz=445; end=165; len=2550; noise=0.12f;
    }
    voice_t *v=voices;
    for (int i=1;i<VOICES;++i) if (voices[i].left<v->left) v=&voices[i];
    *v=(voice_t){0,hz/HZ,(end-hz)/(HZ*len),n.quiet?amp*0.34f:amp,overtone,noise,len,len};
    gap=wait;
}

// A parabolic sine approximation avoids per-sample transcendental calls.
static float wave(float p)
{
    if (p>=1) p-=1;
    float x=p<0.5f ? p*2 : p*2-2;
    return 4*x*(1-(x<0?-x:x));
}

size_t fidget_pcm(int16_t *out,size_t count,bool first,int request)
{
    (void)request;
    static uint32_t seed=1;
    unsigned s=atomic_load(&session);
    if (first || current!=s) {
        memset(voices,0,sizeof(voices));
        gap=0; idle=HZ/16;
        current=s;
    }
    // Consume only the notes visible at the start of this block. A timer
    // or voice note may have kept the speaker busy since the original touch.
    unsigned t=atomic_load(&tail), end=atomic_load(&head);
    uint32_t now=FIDGET_NOW_MS();
    for (size_t i=0;i<count;++i) {
        if (!gap) {
            while (t!=end) {
                note_t n=queue[t++%CAP];
                atomic_store(&tail,t);
                if (n.session==current && now-n.stamp<=250) { strike(n); break; }
            }
        }
        if (gap) --gap;
        float sample=0;
        bool sounding=false;
        for (int j=0;j<VOICES;++j) {
            voice_t *v=&voices[j];
            if (!v->left) continue;
            sounding=true;
            float decay=(float)v->left/v->length;
            int age=v->length-v->left;
            float env=decay*decay*(age<20?age*0.05f:1);
            float value=wave(v->phase)+v->harmonic*wave(2*v->phase);
            if (v->noise) {
                seed=1664525*seed+1013904223;
                value+=v->noise*decay*((int)(seed>>16)-32768)/32768.0f;
            }
            sample+=v->gain*env*value;
            v->phase+=v->step;
            if (v->phase>=1) v->phase-=1;
            v->step+=v->bend;
            --v->left;
        }
        if (sounding) idle=0;
        else if (++idle>HZ/16) return i;
        out[i]=(int16_t)(sample>30000?30000:sample<-30000?-30000:sample);
    }
    return count;
}
