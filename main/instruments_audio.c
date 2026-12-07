#include "instruments_internal.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "memos.h"
#endif
enum { FS = 22050, BLOCK = 441 };
static unsigned u16(const uint8_t *s) { return s[0] | ((unsigned)s[1]<<8); }
static uint32_t u32(const uint8_t *s) { return u16(s) | ((uint32_t)u16(s+2)<<16); }
static void put32(uint8_t *p, uint32_t n) { for(int i=0;i<4;++i)p[i]=(uint8_t)(n>>(i*8)); }

bool instrument_wav_open(const char *path, instrument_wav_t *wav)
{
    *wav=(instrument_wav_t){0};
    FILE *f=fopen(path,"rb");
    if(!f)return false;
    long total;
    uint8_t b[16];
    if(fseek(f,0,SEEK_END) || (total=ftell(f))<44 || fseek(f,0,SEEK_SET) ||
       fread(b,1,12,f)!=12 || memcmp(b,"RIFF",4) || memcmp(b+8,"WAVE",4))goto fail;
    for(int chunks=0;chunks<128 && fread(b,1,8,f)==8;++chunks){
        uint32_t len=u32(b+4);
        long pos=ftell(f);
        if(pos<0 || len>(uint32_t)(total-pos))goto fail;
        if(!memcmp(b,"fmt ",4)){
            if(len<16 || fread(b,1,16,f)!=16 || u16(b)!=1 || u16(b+14)!=16)goto fail;
            wav->channels=u16(b+2);wav->rate=u32(b+4);
            if((wav->channels!=1 && wav->channels!=2) || wav->rate<8000 || wav->rate>48000 ||
               u16(b+12)!=2*wav->channels)goto fail;
        }else if(!memcmp(b,"data",4) && wav->rate && len && !(len%(2*wav->channels))){
            wav->offset=pos;wav->bytes=len;wav->file=f;return true;
        }
        if((uint64_t)pos+len+(len&1)>(uint64_t)total || fseek(f,pos+len+(len&1),SEEK_SET))break;
    }
fail: fclose(f);return false;
}

typedef struct {
    instrument_wav_t wav;
    uint64_t frame;
    int16_t input[2*961];
} playback_t;

static size_t decode(playback_t *p,int16_t *pcm,size_t count,bool *ok)
{
    instrument_wav_t *w=&p->wav;
    uint64_t frames=w->bytes/(2*w->channels);
    uint64_t output=(frames*FS+w->rate-1)/w->rate;
    if(p->frame>=output || count>BLOCK)return 0;
    if(count>output-p->frame)count=output-p->frame;
    uint64_t first=p->frame*w->rate/FS;
    uint64_t end=(p->frame+count-1)*w->rate/FS+1;
    size_t needed=end-first;
    long pos=(long)(w->offset+first*2*w->channels);
    if((ftell(w->file)!=pos && fseek(w->file,pos,SEEK_SET)) ||
       fread(p->input,2*w->channels,needed,w->file)!=needed){*ok=false;return 0;}
    for(size_t i=0;i<count;++i){
        size_t index=(p->frame+i)*w->rate/FS-first;
        pcm[i]=w->channels==1?p->input[index]:((int)p->input[2*index]+p->input[2*index+1])/2;
    }
    p->frame+=count;
    return count;
}

static int16_t click(uint64_t frame,unsigned bpm,unsigned meter)
{
    uint64_t beat=frame*bpm/(60*FS);
    uint32_t offset=frame-(beat*60*FS+bpm-1)/bpm;
    if(offset>=450)return 0;
    float pitch=beat%meter==0?1250:830;
    return (int16_t)(6500*(450-offset)/450.0f*sinf(6.2831853f*pitch*offset/FS));
}

static struct {
    unsigned id;
    atomic_uint bpm,meter,elapsed_ms;
    uint32_t generation,start_ms;
    char path[256];
    playback_t player;
    bool leased;
    atomic_bool active,failed,finished;
} audio;
static size_t render(int16_t *pcm,size_t count)
{
    playback_t *p=&audio.player;
    if(audio.id==52){
        if(!p->wav.file){
            audio.leased=instrument_read_begin(audio.path,audio.generation);
            if(!audio.leased || !instrument_wav_open(audio.path,&p->wav)){audio.failed=true;return 0;}
            p->frame=(uint64_t)audio.start_ms*FS/1000;
            if(p->frame*p->wav.rate/FS>=p->wav.bytes/(p->wav.channels*2))p->frame=0;
        }
        bool ok=true;
        count=decode(p,pcm,count,&ok);
        if(!count){audio.failed=!ok;audio.finished=ok;}
    }else{
        unsigned bpm=audio.bpm,meter=audio.meter;
        for(size_t i=0;i<count;++i)pcm[i]=click(p->frame+i,bpm,meter);
        p->frame+=count;
    }
    audio.elapsed_ms=p->frame*1000/FS;
    return count;
}
static void ended(bool ok)
{
    if(audio.player.wav.file){fclose(audio.player.wav.file);audio.player.wav.file=NULL;}
    if(audio.leased){instrument_read_end(audio.path,audio.generation);audio.leased=false;}
    if(!ok)audio.failed=true;
    audio.active=false;
}
void instrument_audio_tempo(int bpm,int beats)
{
    audio.bpm=bpm>=30 && bpm<=240?bpm:120;
    audio.meter=beats>=2 && beats<=8?beats:4;
}
bool instrument_audio_start(unsigned id,const char *path,uint32_t generation,uint32_t start,int bpm,int beats)
{
    if(audio.active || (id!=52 && id!=53) || (id==52 && (!path || !path[0])))return false;
    audio.id=id;audio.failed=false;audio.finished=false;audio.elapsed_ms=start;audio.start_ms=start;
    audio.player.frame=0;audio.generation=generation;
    snprintf(audio.path,sizeof(audio.path),"%s",path?path:"");instrument_audio_tempo(bpm,beats);
    audio.active=true;
#ifdef ESP_PLATFORM
    if(memos_stream_start(render,ended))return true;
#endif
    ended(false);return false;
}
void instrument_audio_stop(void)
{
#ifdef ESP_PLATFORM
    if(audio.active)memos_stream_stop();
#endif
}
instrument_audio_status_t instrument_audio_status(void)
{
    return (instrument_audio_status_t){.active=audio.active,.failed=audio.failed,.finished=audio.finished,.elapsed=audio.elapsed_ms};
}
bool instrument_audio_test(void)
{
    char path[256];
    if(!instrument_output_path(path,sizeof(path),"TS","WAV"))return false;
    int fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0600);
    if(fd<0)return false;
    uint8_t h[44]={0};int16_t frames[8]={100,300,200,400,300,500,400,600};
    memcpy(h,"RIFF",4);put32(h+4,36+sizeof(frames));memcpy(h+8,"WAVEfmt ",8);
    put32(h+16,16);h[20]=1;h[22]=2;put32(h+24,FS);put32(h+28,FS*4);h[32]=4;h[34]=16;
    memcpy(h+36,"data",4);put32(h+40,sizeof(frames));
    bool ok=write(fd,h,sizeof(h))==sizeof(h) && write(fd,frames,sizeof(frames))==sizeof(frames);
    if(close(fd))ok=false;
    playback_t *p=calloc(1,sizeof(*p));
    if(ok)ok=p && instrument_wav_open(path,&p->wav);
    if(ok){
        int16_t samples[2]={0};
        p->frame=2;
        bool read_ok=true;
        ok=decode(p,samples,2,&read_ok)==2 && samples[0]==400 && samples[1]==500 &&
            decode(p,samples,2,&read_ok)==0 && read_ok;
    }
    if(p && p->wav.file)fclose(p->wav.file);
    free(p);
    if(unlink(path))ok=false;
    return ok && click(1,120,4)!=click(FS/2+1,120,4) &&
           click(1,120,4)==click(FS*2+1,120,4) && click(FS/4,120,4)==0;
}
