#include "versus.h"
#include <string.h>
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#include "visit_link.h"
#include "ble_service.h"
#include "wifi_service.h"
#include "esp_now.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"

// Wi-Fi callbacks only copy bytes. Match logic, peers and radio lifetime
// belong to the display task. Discovery broadcasts never contain a name.
typedef struct { vs_frame_t frame; uint8_t src[6], channel; } report_t;
static portMUX_TYPE guard=portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool leased, started, live, found, fixed, changed_ps;
    uint8_t addr[6], original_channel, channel, channels;
    uint32_t sent;
    wifi_ps_type_t ps;
} radio;
static const uint8_t broadcast[6]={255,255,255,255,255,255};
enum { QUEUE=6, DEFAULT_CHANNEL=6 };
static report_t packets[QUEUE];
static unsigned head, tail;

static void heard(const esp_now_recv_info_t *info,const uint8_t *bytes,int count)
{
    if(count!=sizeof(vs_frame_t) || !info || !info->rx_ctrl || !info->src_addr)return;
    portENTER_CRITICAL(&guard);
    report_t *r=&packets[head%QUEUE];
    memcpy(&r->frame,bytes,count);
    memcpy(r->src,info->src_addr,6);
    r->channel=info->rx_ctrl->channel;
    if (++head-tail>QUEUE) ++tail;
    portEXIT_CRITICAL(&guard);
}

static bool take(report_t *r)
{
    portENTER_CRITICAL(&guard);
    bool ok=head!=tail;
    if(ok)*r=packets[tail++%QUEUE];
    portEXIT_CRITICAL(&guard);
    return ok;
}

static bool add(const uint8_t addr[6])
{
    esp_now_peer_info_t peer={.ifidx=WIFI_IF_STA};
    memcpy(peer.peer_addr,addr,6);
    return esp_now_add_peer(&peer)==ESP_OK;
}

static bool channel(unsigned n)
{
    if(radio.channel==n)return true;
    if(esp_wifi_set_channel(n,WIFI_SECOND_CHAN_NONE)!=ESP_OK)return false;
    radio.channel=n;
    return true;
}

bool vs_transport_begin(void)
{
    if(radio.leased || dl_ble_active())return false;
    memset(&radio,0,sizeof(radio));
    return true;
}

static bool online(bool fixed)
{
    wifi_second_chan_t second;
    wifi_country_t country;
    radio.fixed=fixed;
    if (esp_wifi_get_channel(&radio.channel,&second)!=ESP_OK || esp_wifi_get_ps(&radio.ps)!=ESP_OK)return false;
    radio.original_channel=radio.channel;
    radio.channels=esp_wifi_get_country(&country)==ESP_OK && country.schan==1 && country.nchan<=14 && country.nchan>=6 ?
                   country.nchan:11;
    if(!fixed && !channel(DEFAULT_CHANNEL))return false;
    if(radio.ps!=WIFI_PS_NONE) radio.changed_ps=esp_wifi_set_ps(WIFI_PS_NONE)==ESP_OK;
    if(esp_now_init()!=ESP_OK)return false;
    radio.live=true;
    portENTER_CRITICAL(&guard);
    head=tail=0;
    portEXIT_CRITICAL(&guard);
    return esp_now_register_recv_cb(heard)==ESP_OK && add(broadcast);
}

bool vs_transport_poll(vs_link_t *v,uint32_t now)
{
    // A rematch may arrive while the previous asynchronous Wi-Fi stop
    // is still finishing. Retry a short time without blocking the UI.
    if(!radio.leased) {
        if(dl_ble_active())return false;
        radio.leased=wf_game_claim(&radio.started);
        if(!radio.leased)return now-v->opened<1500;
    }
    wf_state_t state;
    int8_t rssi;
    wf_glance(&state,&rssi);
    if(!radio.live) {
        if(state==WF_OFF && radio.started && now-v->opened<4000)return true;
        if ((state!=WF_IDLE && state!=WF_READY) || !online(state==WF_READY))return false;
        if(radio.fixed)v->me.flags|=VS_FIXED;
    }
    if(state!=(radio.fixed?WF_READY:WF_IDLE))return false;
    if(radio.found && !v->me.to) {
        esp_now_del_peer(radio.addr);
        radio.found=false;
    }
    report_t r;
    for(int i=0;i<QUEUE && take(&r);i++){
        if(radio.found && memcmp(r.src,radio.addr,6))continue;
        // Two unassociated stations meet on channel 6. An unassociated
        // station also listens for cats already on a home Wi-Fi channel.
        if(!radio.fixed && !(r.frame.flags & VS_FIXED) && r.channel!=DEFAULT_CHANNEL)continue;
        if(!vs_accept(v,&r.frame,now))continue;
        if(!radio.found) {
            if(!radio.fixed && !channel(r.channel))return false;
            if(!add(r.src))return false;
            memcpy(radio.addr,r.src,6);
            radio.found=true;
        }
    }
    if(!radio.found && !radio.fixed) {
        unsigned age=now-v->opened;
        unsigned ch=age<1100 || (age/220)%2==0 ? DEFAULT_CHANNEL : 1+(age/440)%radio.channels;
        if(v->me.slot==VISIT_BUDDY && (v->me.data[VISIT_INTENT]&VISIT_PASSIVE)) {
            // Most pairs meet on 6. Leave long enough to hear a visiting cat
            // pinned to a nearby access point on any other channel as well.
            unsigned tick=(age/125)%24;
            if(v->me.data[VISIT_PRESENCE] && now-v->heard<750)ch=radio.channel;
            else if(tick>=8)ch=1+(tick-8)%radio.channels;
            else ch=DEFAULT_CHANNEL;
        }
        if(!channel(ch))return false;
    }
    bool beacon=v->me.slot==VISIT_BUDDY && !v->me.to && v->nearby && now-v->confirmed<750;
    if(!radio.sent || now-radio.sent>=(beacon?320:42)) {
        if(v->me.phase==VS_COUNT) {
            int32_t remaining=(int32_t)(v->countdown-now);
            v->me.ms=remaining>0 ? (unsigned)remaining : 0;
        }
        ++v->me.seq;
        vs_frame_t packet=radio.found ? vs_packet(v) : v->me;
        esp_err_t sent=esp_now_send(radio.found?radio.addr:broadcast,(const uint8_t *)&packet,sizeof(packet));
        if(sent!=ESP_OK && sent!=ESP_ERR_ESPNOW_NO_MEM)return false;
        radio.sent=now;
    }
    return true;
}

void vs_transport_end(vs_link_t *v)
{
    if(!radio.leased)return;
    if(radio.live) {
        if(radio.found) {
            vs_frame_t last=v->me;
            if(last.phase!=VS_FINISH)last.phase=VS_QUIT;
            last.seq++;
            esp_now_send(radio.addr,(const uint8_t *)&last,sizeof(last));
        }
        esp_now_unregister_recv_cb();
        esp_now_deinit();
    }
    if(!radio.fixed && !radio.started && radio.original_channel) channel(radio.original_channel);
    if(radio.changed_ps)esp_wifi_set_ps(radio.ps);
    wf_game_release(radio.started);
    memset(&radio,0,sizeof(radio));
}
#else
// A second protocol endpoint only for scripted desktop checks. Never
// silently supply an opponent to an interactive simulator or a real cat.
static vs_link_t pair;
static bool simulate;
void vs_simulate_peer(bool on){simulate=on;}
bool vs_transport_begin(void){memset(&pair,0,sizeof(pair));return true;}
void vs_transport_end(vs_link_t *v){(void)v;}
bool vs_transport_poll(vs_link_t *v,uint32_t now)
{
    if(simulate){
        if(!pair.me.from) {
            vs_init(&pair,v->me.slot,UINT32_MAX,now);
            vs_set_name(&pair,v->me.slot==2?"Ириска":v->me.slot==0?"Marmalade and Marshmallow":"");
        }
        v->me.seq++;
        vs_frame_t local=vs_packet(v);
        vs_accept(&pair,&local,now);
        if(pair.agreed && pair.me.phase==VS_PAIRED)pair.me.phase=VS_READY;
        vs_step(&pair,now);
        pair.me.seq++;
        if(pair.me.phase==VS_PLAY && pair.other.phase==VS_FINISH) {
            pair.me.phase=VS_FINISH;
            pair.me.finish=1;
        }
        vs_frame_t remote=vs_packet(&pair);
        vs_accept(v,&remote,now);
    }
    return true;
}
#endif
