#include "instruments_internal.h"
#include "lang.h"
#include "settings.h"
#include "worker.h"
#include "kit.h"
#include "files_store.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "jpeg_decoder.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <stdatomic.h>
#endif
enum { WIDTH=160, HEIGHT=128, SIDE=16, HISTORY=9 };
static const uint32_t colors[]={0x17233a,0xffffff,0xff0000,0xffbf36,0x40c990,0x337dff,0x9846be,0xff88ad};
static const char *const brush_names[]={N_("Navy"),N_("White"),N_("Red"),N_("Gold"),N_("Mint"),N_("Blue"),N_("Purple"),N_("Pink")};
typedef struct {unsigned w,h;uint8_t *rgb;} picture_t;
typedef struct {unsigned count,index;uint8_t frame[HISTORY][SIDE*SIDE];} paint_history_t;
static void record_stroke(paint_history_t *h,const uint8_t *pixels)
{
    if(h->count && !memcmp(h->frame[h->index],pixels,SIDE*SIDE))return;
    if(h->count){
        if(h->index==HISTORY-1)memmove(h->frame,h->frame+1,(HISTORY-1)*SIDE*SIDE);
        else ++h->index;
    }
    h->count=h->index+1;memcpy(h->frame[h->index],pixels,SIDE*SIDE);
}
static bool recall_stroke(paint_history_t *h,uint8_t *pixels,bool forward)
{
    if(!h || (forward?h->index+1>=h->count:h->index==0))return false;
    if(forward)++h->index;else --h->index;
    memcpy(pixels,h->frame[h->index],SIDE*SIDE);return true;
}
static struct {
    unsigned id,brush,zoom,rotation;
    bool pressed,fill,dirty,stroke_started;
    uint32_t changed,generation;
    int px,py,lastx,lasty;
    char path[256];
    uint8_t pixels[SIDE*SIDE];
    paint_history_t *history;
    picture_t source;
    uint16_t *screen;
    lv_image_dsc_t desc;
    lv_obj_t *parent,*img,*info,*zoom_key,*fit_key,*rotate_key,*undo_key,*redo_key,*fill_key,*swatch[8];
    lv_timer_t *poll;
} art;
static struct {
    char path[256];
    uint32_t generation;
} last_image;
#ifndef ESP_PLATFORM
static uint8_t desktop_draft[SIDE*SIDE];
#endif
static bool paint_draft(bool save)
{
#ifdef ESP_PLATFORM
    bool ok = save ? settings_write("instruments","paint_v1",art.pixels,sizeof(art.pixels)) :
                     settings_read("instruments","paint_v1",art.pixels,sizeof(art.pixels));
    if(!save && !ok) return false;
    if(!save) for(unsigned i=0;i<sizeof(art.pixels);i++) if(art.pixels[i]>=8) return false;
    return ok;
#else
    if(save) memcpy(desktop_draft,art.pixels,sizeof(art.pixels));
    else memcpy(art.pixels,desktop_draft,sizeof(art.pixels));
    return true;
#endif
}
static void autosave(lv_timer_t *timer)
{
    if(!art.dirty || art.pressed || lv_tick_elaps(art.changed)<2500) return;
    if(paint_draft(true)) art.dirty=false;
    else lv_label_set_text(art.info,tr("Draft unavailable / export BMP to keep your work"));
    if(timer)lv_timer_pause(timer);
}
static void changed(void)
{
    art.dirty=true;art.changed=lv_tick_get();
    if(art.poll){lv_timer_resume(art.poll);lv_timer_reset(art.poll);}
}
static void pan_limits(void)
{
    if(!art.source.rgb){art.px=art.py=0;return;}
    bool rotate=art.rotation&1;
    int w=rotate?art.source.h:art.source.w, h=rotate?art.source.w:art.source.h;
    float scale=fminf((float)WIDTH/w,(float)HEIGHT/h)*art.zoom;
    int max_x=(int)fmaxf(0,(w*scale-WIDTH)*.5f);
    int max_y=(int)fmaxf(0,(h*scale-HEIGHT)*.5f);
    if(art.px>max_x)art.px=max_x;
    if(art.px< -max_x)art.px=-max_x;
    if(art.py>max_y)art.py=max_y;
    if(art.py< -max_y)art.py=-max_y;
}
static void palette(void)
{
    for(int i=0;i<8;i++) {
        bool selected=i==art.brush;
        lv_obj_set_style_border_width(art.swatch[i],selected?3:1,0);
        lv_obj_set_style_border_color(art.swatch[i],lv_color_hex(selected?KIT_YELLOW:KIT_LINE),0);
        lv_obj_t *mark=lv_obj_get_child(art.swatch[i],0);
        bool marked=lv_label_get_text(mark)[0]!=0;
        if (marked!=selected) lv_label_set_text_static(mark,selected?"*":"");
    }
    lv_obj_set_state(art.undo_key,LV_STATE_DISABLED,!art.history || !art.history->index);
    lv_obj_set_state(art.redo_key,LV_STATE_DISABLED,!art.history || art.history->index+1>=art.history->count);
    lv_obj_set_style_bg_color(art.fill_key,lv_color_hex(art.fill?KIT_ROYAL:KIT_DEEP),0);
}
static unsigned u16(const uint8_t *p){return p[0]|((unsigned)p[1]<<8);}
static uint32_t u32(const uint8_t*p){return u16(p)|((uint32_t)u16(p+2)<<16);}
static void put32(uint8_t*p,uint32_t x){for(int i=0;i<4;++i)p[i]=x>>(8*i);}
static bool bmp_save(const char *path,const uint8_t *rgb,int w,int h)
{
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);if(fd<0)return false;
    uint32_t stride=(w*3+3)&~3u;uint8_t head[54]={0};
    memcpy(head,"BM",2);put32(head+2,54+stride*h);put32(head+10,54);put32(head+14,40);
    put32(head+18,w);put32(head+22,h);head[26]=1;head[28]=24;
    uint8_t *line=calloc(1,stride);
    bool ok=line && write(fd,head,54)==54;
    for(int y=h-1;y>=0 && ok;--y){
        for(int x=0;x<w;++x){const uint8_t *p=rgb+3*(y*w+x);
            line[3*x]=p[2];line[3*x+1]=p[1];line[3*x+2]=p[0];}
        ok=write(fd,line,stride)==stride;
    }
    free(line);if(ok)ok=fsync(fd)==0;if(close(fd)!=0)ok=false;if(!ok)unlink(path);return ok;
}
#ifdef ESP_PLATFORM
static atomic_uint picture_request;
static bool wanted(unsigned token){return !token || token==atomic_load(&picture_request);}
#else
static bool wanted(unsigned token){(void)token;return true;}
#endif
static bool read_bmp(FILE *f,picture_t *pic,unsigned token)
{
    uint8_t hdr[54];
    if(fread(hdr,1,54,f)!=54 || memcmp(hdr,"BM",2) || u32(hdr+14)<40 || u16(hdr+26)!=1 ||
        u16(hdr+28)!=24 || u32(hdr+30)!=0)return false;
    int w=(int32_t)u32(hdr+18),h=(int32_t)u32(hdr+22);bool down=h<0;
    if(w<=0 || w>4096||!h||h < -4096 ||h>4096)return false;
    h=abs(h);unsigned stride=(3*w+3)&~3u,off=u32(hdr+10);
    if((uint64_t)off < (uint64_t)14+u32(hdr+14) || fseek(f,0,SEEK_END) || ftell(f)<(int64_t)off+(int64_t)stride*h)return false;
    unsigned div=1;while((unsigned)(w+div-1)/div>480||(unsigned)(h+div-1)/div>360)++div;
    unsigned pw=(w+div-1)/div,ph=(h+div-1)/div;
    uint8_t *rgb=malloc(3*pw*ph),*row=malloc(stride);
    bool ok=rgb && row;
    for(unsigned y=0;ok&&y<ph;++y){
        unsigned sy=down?y*div:h-1-y*div;
        ok=wanted(token) && fseek(f,off+sy*stride,SEEK_SET)==0 && fread(row,1,stride,f)==stride;
        if(ok)for(unsigned x=0;x<pw;++x){uint8_t *p=rgb+3*(y*pw+x),*s=row+3*x*div;p[0]=s[2];p[1]=s[1];p[2]=s[0];}
    }
    free(row);if(!ok){free(rgb);return false;}
    *pic=(picture_t){pw,ph,rgb};return true;
}
#ifdef ESP_PLATFORM
// Validate every header segment before the JPEG library skips over metadata.
static bool jpeg_size(const uint8_t *data,size_t length,unsigned *width,unsigned *height)
{
    if(length<4 || data[0]!=0xff || data[1]!=0xd8)return false;
    for(size_t i=2;i+4<=length;){
        if(data[i++]!=0xff)return false;
        while(i<length && data[i]==0xff)++i;
        if(length-i<3)return false;
        unsigned marker=data[i++],n=((unsigned)data[i]<<8)|data[i+1];
        if(n<2 || n>length-i)return false;
        if(marker==0xc0){
            if(n<11 || *width || data[i+2]!=8)return false;
            *height=((unsigned)data[i+3]<<8)|data[i+4];
            *width=((unsigned)data[i+5]<<8)|data[i+6];
            if(!*width || !*height || *width>3840 || *height>2880)return false;
        }else if(marker==0xda)return n>=8 && *width && *height && n<length-i;
        else if((marker>=0xc1 && marker<=0xcf && marker!=0xc4) || marker==0xd9)return false;
        i+=n;
    }
    return false;
}
static uint8_t *read_jpg(FILE *f,size_t *length,unsigned token)
{
    if(fseek(f,0,SEEK_END))return false;
    long len=ftell(f);
    if(len<=0 || len>2*1024*1024 || fseek(f,0,SEEK_SET))return false;
    uint8_t *compressed=malloc(len);
    if(!compressed)return false;
    size_t done=0;
    while(done<(size_t)len && wanted(token)){
        size_t n=(size_t)len-done;
        if(n>8192)n=8192;
        if(fread(compressed+done,1,n,f)!=n)break;
        done+=n;
    }
    if(done!=(size_t)len){free(compressed);return NULL;}
    *length=done;return compressed;
}
static bool unpack_jpg(uint8_t *compressed,size_t len,picture_t *pic,unsigned token)
{
    esp_jpeg_image_cfg_t cfg={.indata=compressed,.indata_size=len,.out_format=JPEG_IMAGE_FORMAT_RGB888};
    esp_jpeg_image_output_t output={0};
    unsigned w=0,h=0;
    bool ok=wanted(token) && jpeg_size(compressed,len,&w,&h);
    unsigned div=1;
    while(ok && (w/div>480 || h/div>360)){div*=2;++cfg.out_scale;}
    if(ok){
        cfg.outbuf_size=(w/div)*(h/div)*3;
        cfg.outbuf=cfg.outbuf_size?malloc(cfg.outbuf_size):NULL;
        ok=cfg.outbuf && esp_jpeg_decode(&cfg,&output)==ESP_OK &&
            output.width==w/div && output.height==h/div && output.output_len==cfg.outbuf_size;
    }
    free(compressed);
    if(!ok){free(cfg.outbuf);return false;}
    *pic=(picture_t){output.width,output.height,cfg.outbuf};return true;
}
#endif
static void note(const char *s){lv_label_set_text(art.info,s);}
static void zoom_controls(void)
{
    unsigned width=art.zoom>1?68:140;
    lv_obj_set_width(art.zoom_key,width);
    lv_obj_set_flag(art.fit_key,LV_OBJ_FLAG_HIDDEN,art.zoom==1);
    lv_obj_t *caption=lv_obj_get_child(art.zoom_key,0);
    lv_point_t text;
    lv_text_get_size(&text,lv_label_get_text(caption),KIT_BODY,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
    lv_obj_set_style_text_font(caption,text.x>(int)width-8?KIT_SMALL:KIT_BODY,0);
}
static uint16_t rgb565(uint32_t c){return ((c>>8)&0xf800)|((c>>5)&0x7e0)|((c>>3)&31);}
static void draw(void)
{
    if(!art.screen)return;
    bool rotated=(art.rotation&1)!=0;
    int w=art.source.w,h=art.source.h,rw=rotated?h:w,rh=rotated?w:h;
    int sx_map[WIDTH],sy_map[HEIGHT];
    if(art.id==58 && art.source.rgb){
        float scale=fminf((float)WIDTH/rw,(float)HEIGHT/rh)*art.zoom;
        for(int x=0;x<WIDTH;++x)sx_map[x]=(int)floorf((x-WIDTH/2-art.px)/scale+rw*.5f);
        for(int y=0;y<HEIGHT;++y)sy_map[y]=(int)floorf((y-HEIGHT/2-art.py)/scale+rh*.5f);
    }
    for(int y=0;y<HEIGHT;++y)for(int x=0;x<WIDTH;++x){
        uint32_t c=0x0b111c;
        if(art.id==59){
            if(x>=16 && x<144){
                c=colors[art.pixels[(y/8)*SIDE+(x-16)/8]];
                if(c==colors[0] && ((x-16)%8==0 || y%8==0))c=0x26344c;
            }
        }else if(art.source.rgb){
            int rx=sx_map[x],ry=sy_map[y];
            if(rx>=0 && ry>=0 && rx<rw && ry<rh){
                int sx=rx,sy=ry;
                if(art.rotation==1){sx=ry;sy=h-1-rx;}
                else if(art.rotation==2){sx=w-1-rx;sy=h-1-ry;}
                else if(art.rotation==3){sx=w-1-ry;sy=rx;}
                const uint8_t *p=art.source.rgb+3*(sy*w+sx);
                c=((uint32_t)p[0]<<16)|((unsigned)p[1]<<8)|p[2];
            }
        }
        art.screen[y*WIDTH+x]=rgb565(c);
    }
    lv_image_cache_drop(&art.desc);lv_obj_invalidate(art.img);
}
typedef struct {char path[256];uint32_t generation,token;int step;} image_job_t;
typedef struct {char path[256];unsigned token;uint32_t generation;picture_t picture;} image_result_t;
static void decode_image(image_job_t *job,image_result_t *result)
{
    result->token=job->token;
    if(job->step && !instrument_find_file("IMAGE",job->path,job->step,job->path,sizeof(job->path),&job->generation,wanted,job->token))return;
    snprintf(result->path,sizeof(result->path),"%s",job->path);
    result->generation=job->generation;
    const char *ext=strrchr(job->path,'.');
    if(!wanted(job->token) || !ext || !instrument_read_begin(job->path,job->generation))return;
#ifdef ESP_PLATFORM
    uint8_t *compressed=NULL;size_t jpeg_length=0;
#endif
    FILE *f=fopen(job->path,"rb");
    if(f){
        if(!strcasecmp(ext,".bmp"))read_bmp(f,&result->picture,job->token);
#ifdef ESP_PLATFORM
        else if(!strcasecmp(ext,".jpg") || !strcasecmp(ext,".jpeg"))compressed=read_jpg(f,&jpeg_length,job->token);
#endif
        fclose(f);
    }
    instrument_read_end(job->path,job->generation);
#ifdef ESP_PLATFORM
    if(compressed)unpack_jpg(compressed,jpeg_length,&result->picture,job->token);
#endif
}
static void show_image(image_result_t *result)
{
    strcpy(art.path,result->path);art.generation=result->generation;
    free(art.source.rgb);art.source=result->picture;
    art.zoom=1;art.rotation=0;art.px=art.py=0;
    zoom_controls();
    lv_obj_set_state(art.zoom_key,LV_STATE_DISABLED,!art.source.rgb);
    lv_obj_set_state(art.rotate_key,LV_STATE_DISABLED,!art.source.rgb);
    if(art.source.rgb){
        snprintf(last_image.path,sizeof(last_image.path),"%s",art.path);
        last_image.generation=result->generation;
        char message[128];
        snprintf(message,sizeof(message),"%s   %ux%u",strrchr(art.path,'/')+1,art.source.w,art.source.h);
        note(message);
    }else note(!art.path[0]?tr("No BMP or JPEG found"):tr("Image unavailable, unsupported or too large"));
    draw();
}
#ifdef ESP_PLATFORM
static portMUX_TYPE picture_lock=portMUX_INITIALIZER_UNLOCKED;
static image_result_t completed;
/* On the shared worker (worker.h): a picture nobody waits for any more is not decoded. */
static void decode_job(void *queued)
{
    image_job_t *job=queued;
    image_result_t result={0};
    if(!wanted(job->token))return;
    decode_image(job,&result);
    portENTER_CRITICAL(&picture_lock);
    if(wanted(job->token)){completed=result;result.picture.rgb=NULL;}
    portEXIT_CRITICAL(&picture_lock);
    free(result.picture.rgb);
}
static void abandon_image(void)
{
    portENTER_CRITICAL(&picture_lock);
    ++picture_request;
    uint8_t *old=completed.picture.rgb;
    completed=(image_result_t){0};
    portEXIT_CRITICAL(&picture_lock);
    free(old);
}
static void image_ready(void *job)
{
    (void)job;
    image_result_t result={0};
    portENTER_CRITICAL(&picture_lock);
    if(completed.token){result=completed;completed=(image_result_t){0};}
    portEXIT_CRITICAL(&picture_lock);
    if(result.token)show_image(&result);
}
#endif
static void request_image(const char *path,uint32_t generation,int step)
{
    image_job_t job={.generation=generation,.step=step};
    snprintf(job.path,sizeof(job.path),"%s",path);
#ifdef ESP_PLATFORM
    abandon_image();
    job.token=atomic_load(&picture_request);
    image_job_t *queued=malloc(sizeof(*queued));
    if(queued)*queued=job;
    if(!queued || !worker_submit(&art,queued,decode_job,image_ready)){free(queued);note(tr("Image reader unavailable"));return;}
    note(tr("Opening image..."));
#else
    image_result_t result={0};decode_image(&job,&result);show_image(&result);
#endif
}
static void picked_image(const char *path,uint32_t generation){request_image(path,generation,0);}
static void load_image(int step){request_image(art.path,art.generation,step);}
static void fill_color(uint8_t *pixels,int x,int y,unsigned brush)
{
    unsigned old=pixels[y*SIDE+x];
    if(old==brush)return;
    uint8_t queue[SIDE*SIDE];int begin=0,end=1;
    queue[0]=y*SIDE+x;pixels[queue[0]]=brush;
    while(begin<end){
        int p=queue[begin++],near[]={p-1,p+1,p-SIDE,p+SIDE};
        for(int i=0;i<4;++i){
            int n=near[i];
            if(n<0||n>=SIDE*SIDE||(i<2&&n/SIDE!=p/SIDE)||pixels[n]!=old)continue;
            pixels[n]=brush;queue[end++]=n;
        }
    }
}
static void stroke(uint8_t *pixels,int x,int y,int endx,int endy,unsigned brush)
{
    int dx=abs(endx-x),sx=x<endx?1:-1,dy=-abs(endy-y),sy=y<endy?1:-1,err=dx+dy;
    for(;;){
        pixels[y*SIDE+x]=brush;
        if(x==endx && y==endy)return;
        int twice=2*err;
        if(twice>=dy){err+=dy;x+=sx;}
        if(twice<=dx){err+=dx;y+=sy;}
    }
}
static void action(lv_event_t *e)
{
    int cmd=(int)(intptr_t)lv_event_get_user_data(e);
    char msg[96];
    if(cmd==9){instrument_browse(art.parent,picked_image);return;}
    if(cmd==1 || cmd==4){load_image(cmd==1?1:-1);return;}
    if(cmd==2){art.zoom=art.zoom%3+1;art.px=art.py=0;}
    if(cmd==11){art.zoom=1;art.px=art.py=0;}
    if(cmd==2 || cmd==3 || cmd==11){
        zoom_controls();
        snprintf(msg,sizeof(msg),tr("%ux / %u deg%s"),art.zoom,((art.rotation+(cmd==3))%4)*90,art.zoom>1?tr(" / drag to pan"):tr(" / fit"));
        note(msg);
    }
    if(cmd==3){art.rotation=(art.rotation+1)%4;art.px=art.py=0;}
    if(cmd==5 || (cmd>=20 && cmd<28)){
        art.brush=cmd==5?(art.brush+1)%8:(unsigned)(cmd-20);
        snprintf(msg,sizeof(msg),tr("%s brush"),tr(brush_names[art.brush]));note(msg);
    }
    if((cmd==6 || cmd==10) && recall_stroke(art.history,art.pixels,cmd==10)){
        changed();note(cmd==6?tr("Stroke undone"):tr("Stroke restored"));
    }
    if(cmd==7){art.fill=!art.fill;note(art.fill?tr("Tap an area to fill"):tr("Draw on the grid"));}
    if(cmd==8){
        char path[256];uint8_t rgb[SIDE*SIDE*3];
        for(int i=0;i<SIDE*SIDE;++i){
            uint32_t c=colors[art.pixels[i]];rgb[3*i]=c>>16;rgb[3*i+1]=c>>8;rgb[3*i+2]=c;
        }
        bool ok=instrument_output_path(path,sizeof(path),"PX","BMP")&&bmp_save(path,rgb,SIDE,SIDE);
        if(ok)snprintf(msg,sizeof(msg),"%s / %s",tr("Internal"),strrchr(path,'/')+1);
        else snprintf(msg,sizeof(msg),"%s",tr("Could not save bitmap"));
        note(msg);
    }
    if(art.id==59)palette();
    draw();
}
static void finish_stroke(void)
{
    if(!art.stroke_started)return;
    art.stroke_started=false;
    if(art.history){
        if(!memcmp(art.pixels,art.history->frame[art.history->index],sizeof(art.pixels)))return;
        record_stroke(art.history,art.pixels);
    }
    changed();palette();
}
static void touch(lv_event_t *e)
{
    lv_event_code_t code=lv_event_get_code(e);
    if(code==LV_EVENT_RELEASED || code==LV_EVENT_PRESS_LOST){art.pressed=false;if(art.id==59)finish_stroke();return;}
    lv_indev_t *indev=lv_event_get_indev(e);if(!indev)return;
    lv_point_t pt;lv_indev_get_point(indev,&pt);lv_area_t a;lv_obj_get_coords(art.img,&a);
    int x=pt.x-a.x1,y=pt.y-a.y1;
    if(x<0 || x>=WIDTH || y<0 || y>=HEIGHT || (art.id==59 && (x<16 || x>=144)))return;
    if(art.id==59){x=(x-16)/8;y/=8;}
    if(code==LV_EVENT_PRESSED){
        art.pressed=true;art.lastx=x;art.lasty=y;
        if(art.id==59){
            art.stroke_started=true;
            if(art.fill){
                fill_color(art.pixels,x,y,art.brush);art.fill=false;art.pressed=false;finish_stroke();palette();note(tr("Filled"));draw();return;
            }
        }
    }else if(!art.pressed || (x==art.lastx && y==art.lasty))return;
    if(art.id==59)stroke(art.pixels,art.lastx,art.lasty,x,y,art.brush);
    else{art.px+=x-art.lastx;art.py+=y-art.lasty;pan_limits();}
    art.lastx=x;art.lasty=y;draw();
}
void instrument_image_close(void)
{
#ifdef ESP_PLATFORM
    worker_cancel(&art);
    abandon_image();
#endif
    if(art.id==59 && (art.dirty || art.stroke_started))paint_draft(true);
    if(art.poll)lv_timer_delete(art.poll);
    if(art.img)lv_image_set_src(art.img,NULL);
    lv_image_cache_drop(&art.desc);free(art.screen);free(art.source.rgb);free(art.history);memset(&art,0,sizeof(art));
}
void instrument_image_open(unsigned id,lv_obj_t *p)
{
    art.parent=p;art.id=id;art.brush=1;art.zoom=1;
    art.info=instrument_label(p,6,159,309,"");art.screen=calloc(WIDTH*HEIGHT,sizeof(uint16_t));
    if(!art.screen){note(tr("Not enough memory for image"));return;}
    art.desc=(lv_image_dsc_t){.header={.magic=LV_IMAGE_HEADER_MAGIC,.cf=LV_COLOR_FORMAT_RGB565,.w=WIDTH,.h=HEIGHT,.stride=WIDTH*2},
        .data_size=WIDTH*HEIGHT*2,.data=(const uint8_t*)art.screen};
    art.img=lv_image_create(p);lv_obj_set_pos(art.img,5,8);lv_image_set_src(art.img,&art.desc);
    lv_obj_add_flag(art.img,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(art.img,touch,LV_EVENT_PRESSED,NULL);lv_obj_add_event_cb(art.img,touch,LV_EVENT_PRESSING,NULL);
    lv_obj_add_event_cb(art.img,touch,LV_EVENT_RELEASED,NULL);lv_obj_add_event_cb(art.img,touch,LV_EVENT_PRESS_LOST,NULL);
    const char *const viewer[]={tr("Next file"),tr("Previous"),tr("Zoom"),tr("Rotate")},*const painting[]={tr("Color"),tr_at("paint","Undo"),tr("Fill"),tr("Export BMP")};
    const int vc[]={1,4,2,3},pc[]={5,6,7,8};
    for(int i=0;i<4;++i){
        lv_obj_t *b=instrument_button(p,172,4+i*37,140,id==59?painting[i]:viewer[i],action,id==59?pc[i]:vc[i]);
        if(id==59 && i==1){
            art.undo_key=b;lv_obj_set_width(b,68);
            art.redo_key=instrument_button(p,244,4+i*37,68,tr("Redo"),action,10);
        }
        if(id==59 && i==2) art.fill_key=b;
        if(id==58 && i==2){
            art.zoom_key=b;
            art.fit_key=instrument_button(p,244,4+i*37,68,tr("Fit"),action,11);
            lv_obj_add_flag(art.fit_key,LV_OBJ_FLAG_HIDDEN);
        }
        if(id==58 && i==3) art.rotate_key=b;
    }
    if(id==59){
        if(!paint_draft(false))memset(art.pixels,0,sizeof(art.pixels));
        art.history=calloc(1,sizeof(*art.history));if(art.history)record_stroke(art.history,art.pixels);
        lv_obj_set_pos(art.info,7,146);
        for(int i=0;i<8;i++){
            art.swatch[i]=instrument_button(p,6+i*39,163,36,"",action,20+i);
            lv_obj_set_height(art.swatch[i],31);
            lv_obj_set_style_bg_color(art.swatch[i],lv_color_hex(colors[i]),0);
            lv_obj_set_style_text_color(art.swatch[i],lv_color_hex(i==0 || i==6?KIT_PAPER:KIT_INK),0);
        }
        art.poll=lv_timer_create(autosave,2800,NULL);if(art.poll)lv_timer_pause(art.poll);
        note(tr("Draw or tap a color / draft saved locally"));palette();draw();
    }
    else{
        instrument_button(p,172,152,140,tr("Browse"),action,9);
        lv_obj_set_pos(art.info,6,145);lv_obj_set_width(art.info,160);
        lv_obj_add_state(art.zoom_key,LV_STATE_DISABLED);
        lv_obj_add_state(art.rotate_key,LV_STATE_DISABLED);
        if(last_image.path[0])request_image(last_image.path,last_image.generation,0);
        else{note(tr("Browse for a BMP or JPEG image"));draw();}
    }
}
bool instrument_image_test(void)
{
    uint8_t pixels[SIDE*SIDE]={0};paint_history_t *h=calloc(1,sizeof(*h));if(!h)return false;
    record_stroke(h,pixels);stroke(pixels,1,2,8,2,1);record_stroke(h,pixels);
    fill_color(pixels,1,2,2);record_stroke(h,pixels);
    bool ok=pixels[2*SIDE+8]==2 && pixels[2*SIDE+9]==0 &&
            recall_stroke(h,pixels,false) && pixels[2*SIDE+8]==1 &&
            recall_stroke(h,pixels,false) && pixels[2*SIDE+8]==0 &&
            recall_stroke(h,pixels,true) && pixels[2*SIDE+8]==1;
    pixels[0]=3;record_stroke(h,pixels);ok=ok && !recall_stroke(h,pixels,true);
    free(h);if(!ok)return false;
    const char *root=instrument_dir();
    char dir[220],path[256],next[256],found[256];uint32_t gen=0;
    if(!root || !files_private_test_dir(root,"PIC",dir,sizeof(dir)))return false;
    snprintf(path,sizeof(path),"%s/frame1.bmp",dir);snprintf(next,sizeof(next),"%s/frame2.bmp",dir);
    uint8_t rgb[]={255,0,0,0,255,0};ok=bmp_save(path,rgb,2,1) && bmp_save(next,rgb,2,1);
    ok=ok && instrument_find_file("IMAGE",path,1,found,sizeof(found),&gen,NULL,0) && !strcmp(found,next) &&
       instrument_find_file("IMAGE",found,-1,found,sizeof(found),&gen,NULL,0) && !strcmp(found,path);
    FILE *f=fopen(path,"rb");picture_t pic={0};
    ok=ok && f && read_bmp(f,&pic,0) && pic.w==2 && pic.h==1 && !memcmp(pic.rgb,rgb,6);
    if(f)fclose(f);
    free(pic.rgb);
    if(unlink(path) && errno!=ENOENT)ok=false;
    if(unlink(next) && errno!=ENOENT)ok=false;
    if(rmdir(dir))ok=false;
    return ok;
}
