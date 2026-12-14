#include "visits.h"
#include "visit_link.h"
#include "lang.h"
#include "settings.h"
#include "toast.h"
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_random.h"
#include "memos.h"
#include "wifi_service.h"
#include <math.h>
#endif

#define SAY(en,ru) (lang()==LANG_RUSSIAN ? (ru) : (en))
typedef struct {
    uint32_t buddy;
    uint8_t enabled,last_away,reserved[2];
} friend_t;

// Short listening windows and longer invitations also meet when the clocks
// disagree. There is no persistent connection or wake-up in the background.
enum { LISTEN_MS=3200, PERIOD_MS=15000, INVITE_MS=32000, MEET_MS=45000 };
enum mode { OFF, LISTEN, AUTO, SEND, INVITE, MEET };
static struct {
    friend_t saved;
    bool loaded, nearby, returning;
    enum mode mode;
    uint32_t next_listen,next_auto,deadline;
    visit_link_t session;
    cat_look_t peer;
    bool select_guest;
    unsigned resident_action;  // encoded as action+1, zero for idle
    uint32_t resident_at;
} visit;

static uint32_t random_id(void)
{
#ifdef ESP_PLATFORM
    return esp_random();
#else
    return lv_tick_get() ^ 0x1f4c5d78u;
#endif
}

static void schedule(uint32_t now)
{
    visit.next_listen=now+PERIOD_MS;
    visit.next_auto=now+300000+random_id()%240001;
}

static void load(void)
{
    if(visit.loaded)return;
    visit.loaded=true;
    if (!settings_read("dl_cat","friend_v1",&visit.saved,sizeof(friend_t)) ||
        visit.saved.enabled>1 || visit.saved.last_away>1 || !visit.saved.buddy)
        visit.saved=(friend_t){0};
    schedule(lv_tick_get());
    visit.next_listen=lv_tick_get()+3000;
}

static bool remember(friend_t next)
{
    if(!memcmp(&next,&visit.saved,sizeof(next)))return true;
    if(!settings_write("dl_cat","friend_v1",&next,sizeof(next))) {
        toast_show(TOAST_WARN,SAY("Cannot save visits","Ошибка сохранения"));
        return false;
    }
    visit.saved=next;
    return true;
}

bool visits_linked(void) { load(); return visit.saved.buddy!=0; }
bool visits_enabled(void) { load(); return visit.saved.enabled; }
bool visits_available(void)
{
    return visit.mode==LISTEN && visit.nearby && !visit.session.link.me.to &&
           !visit.session.closing && visits_enabled();
}

void visits_resume(void)
{
    if(!visits_enabled() || visit.mode)return;
    visit.next_listen=lv_tick_get()+350;
    visit.returning=true;
}

bool visits_active(void) { return visit.session.active; }
bool visits_away(void) { return visits_active() && visit.session.away; }
bool visits_asking(void) { return visit.session.asking; }
bool visits_waiting(void) { return visit.session.waiting; }
bool visits_finding(void)
{
    return visit.mode>=SEND && !visits_active() && !visit.session.closing &&
           !visits_asking() && !visits_waiting();
}
uint32_t visits_prompt_ms(void) { return lv_tick_elaps(visit.session.prompt); }
void visits_answer(bool allow)
{
    if(!visits_asking() || !visits_enabled())return;
    visit_link_answer(&visit.session,allow,lv_tick_get());
}
uint32_t visits_elapsed(void) { return lv_tick_elaps(visit.session.started); }
uint32_t visits_cheer_age(void) { return lv_tick_elaps(visit.session.cheer); }
const cat_look_t *visits_peer(void) { return &visit.peer; }

void visits_stop(void)
{
    if(!visit.mode)return;
    if(visit.session.active) visit_link_return(&visit.session,lv_tick_get());
    vs_transport_end(&visit.session.link);
    visit.nearby=false;
    visit.mode=OFF;
    visit.session=(visit_link_t){0};
    visit.peer=(cat_look_t){0};
    visit.select_guest=false;
    visit.resident_action=0;
}

void visits_enable(bool enabled)
{
    if(!visits_linked())return;
    visits_stop();
    friend_t next=visit.saved;
    next.enabled=enabled;
    if(remember(next))schedule(lv_tick_get());
}

void visits_forget(void)
{
    visits_stop();
    remember((friend_t){0});
}

static void unavailable(void)
{
    toast_show(TOAST_WARN,SAY("Radio busy. Try later","Связь занята. Позже"));
}

static void begin(enum mode mode,uint32_t now)
{
    visit.next_listen=now+PERIOD_MS;
    if(mode==AUTO)schedule(now);
    // A ready pair can start with its current station without a radio restart.
    bool promote=visit.mode==LISTEN && (mode==INVITE || mode==AUTO);
    unsigned fixed=promote ? (visit.session.link.me.flags&VS_FIXED) : 0;
    if(!promote && !vs_transport_begin()) {
        if(mode>=SEND)unavailable();
        return;
    }
    visit_link_t *v=&visit.session;
    visit_link_init(v,random_id(),visit.saved.buddy,mode==SEND,visit.saved.last_away,mode==LISTEN,now);
    v->link.me.flags|=fixed;
    visit.nearby=false;
    if(mode==INVITE)visit_link_invite(v);
    cat_look_t look=cat_look_current();
    memcpy(v->link.me.look,&look,sizeof(look));
    visit.mode=mode;
    visit.deadline=now+(mode==LISTEN ? (visit.returning?PERIOD_MS+LISTEN_MS:LISTEN_MS)
                            : mode==MEET ? MEET_MS : INVITE_MS);
    visit.returning=false;
}

void visits_start(bool invite)
{
    bool linked=visits_linked();
    if((invite && !visits_available()) || (linked && !visits_enabled()))return;
    if(!invite)visits_stop();
    begin(invite?INVITE:linked?SEND:MEET,lv_tick_get());
}

void visits_tick(void)
{
    uint32_t now=lv_tick_get();
    if(!visit.mode) {
        if(!visits_enabled())return;
        if((int32_t)(now-visit.next_listen)>=0)begin(LISTEN,now);
        return;
    }
    visit_link_t *v=&visit.session;
    bool found=v->link.me.to!=0, playing=v->active;
    if(!vs_transport_poll(&v->link,now)) {
        if(visits_finding())unavailable();
        visits_stop();
        return;
    }
    if(visit.mode==LISTEN && !v->link.me.to) {
        visit.nearby=v->link.nearby && now-v->link.confirmed<1550;
        if(visits_available()) {
            visit.deadline=now+LISTEN_MS;
            if((int32_t)(now-visit.next_auto)>=0) { begin(AUTO,now); return; }
        }
    }
    if(!found && v->link.me.to) {
        visit.deadline=now+4000;
        memcpy(&visit.peer,v->link.other.look,sizeof(visit.peer));
        if(!cat_look_valid(&visit.peer)) { visits_stop(); return; }
    }
    if(visits_finding())lv_display_trigger_activity(NULL);
    if(!v->active && !v->closing && (int32_t)(now-visit.deadline)>=0) {
        if(visits_finding())toast_show(TOAST_NOTE,SAY("No friend in reach","Нет друга рядом"));
        visits_stop();
        return;
    }
    bool prompt=v->asking || v->waiting, declined=v->declined;
    visit_link_step(v,now);
    if(v->asking || v->waiting) {
        if(!prompt) {
            visit.deadline=now+24000;
            schedule(now); // declining should not immediately trigger an automatic visit
        }
        lv_display_trigger_activity(NULL);
    }
    if(!declined && v->declined && visit.mode==INVITE)
        toast_show(TOAST_NOTE,SAY("Invitation not accepted","Приглашение не принято"));
    if(v->active && !playing) {
        friend_t next=visit.saved;
        next.buddy=v->key;
        next.last_away=v->away;
        if(visit.mode==MEET)next.enabled=1;
        if(!remember(next)) {
            visit_link_return(v,now);
            return;
        }
        schedule(now);
    }
    if(v->active && (visit.mode>=SEND || (v->link.other.data[VISIT_INTENT]&(VISIT_REQUEST|VISIT_INVITE))))
        lv_display_trigger_activity(NULL);
    if(v->done) { visits_stop(); visits_resume(); }
}

void visits_cheer(void) { visit_link_cheer(&visit.session,lv_tick_get()); }

void visits_select(bool guest)
{
    if(visits_active() && !visits_away())visit.select_guest=guest;
}

visit_care_t visits_care_state(void)
{
    visit_link_t *v=&visit.session;
    visit_care_t c={.guest=visit.select_guest,.action={-1,-1}};
    if(!v->active)return c;
    uint32_t now=lv_tick_get();
    c.age[0]=now-v->care_at;
    c.age[1]=now-visit.resident_at;
    if(v->care_serial && v->care_action<CAT_ACTIONS)c.action[0]=(int)v->care_action;
    if(visit.resident_action)c.action[1]=(int)visit.resident_action-1;
    for(int i=0;i<2;++i)
        if(c.action[i]!=CAT_NAP && c.age[i]>=3000)c.action[i]=-1;
    return c;
}

void visits_care(cat_action_t action)
{
    if(!visits_active() || visits_away() || (unsigned)action>=CAT_ACTIONS)return;
    visit_care_t c=visits_care_state();
    bool wake=action==CAT_NAP && c.action[c.guest?0:1]==CAT_NAP;
    if(c.guest)visit_link_care(&visit.session,wake?CAT_ACTIONS:action,lv_tick_get());
    else {
        visit.resident_at=lv_tick_get();
        visit.resident_action=wake?0:action+1;
    }
}

unsigned visits_received_care(void)
{
    return visits_away()?visit.session.care_mask:0;
}

bool visits_leave_pile(void) { return visit_link_leave_pile(&visit.session); }
bool visits_take_pile(void) { return visit_link_take_pile(&visit.session); }

#ifdef ESP_PLATFORM
// Two overlapping, fading bell notes through the normal short-sound mixer.
static size_t bell(int16_t *out,size_t capacity,bool first,int volume)
{
    static int offset;
    if(first)offset=0;
    size_t count=0;
    while(offset<10800 && count<capacity) {
        float a=offset/22050.0f,b=a-0.114f;
        float env=fminf(1,a*500)*(1-a*2);
        float sample=sinf(6.2831853f*1046.5f*a)*env*env;
        if(b>0) {
            float e=fminf(1,b*500)*(1-b*2.65f);
            sample+=sinf(6.2831853f*1318.5f*b)*e*e;
        }
        out[count++]=(int16_t)(sample*(volume==CAT_NORMAL ? 4800 : 1650));
        offset++;
    }
    return count;
}
#endif
void visits_recall(void)
{
    if(!visits_away())return;
    visit_link_return(&visit.session,lv_tick_get());
#ifdef ESP_PLATFORM
    if(cat_volume()!=CAT_QUIET_OFF) memos_short_sound(bell,cat_volume());
#endif
}

void visits_report(char *out,size_t capacity)
{
    int wifi=-1;
#ifdef ESP_PLATFORM
    wf_state_t radio_state;
    int8_t strength;
    wf_glance(&radio_state,&strength);
    wifi=radio_state;
#endif
    const char *state=visits_active() ? (visits_away()?"away":"host") :
        visits_asking() ? "asking" : visits_waiting() ? "waiting" :
        visit.session.closing ? "return" : visits_finding()?"finding":visit.mode?"listening":"home";
    visit_care_t care=visits_care_state();
    snprintf(out,capacity,"state=%s linked=%d enabled=%d wifi=%d cheer=%d elapsed=%u ready=%d selected=%d guest=%d resident=%d",
        state,visits_linked(),visits_enabled(),wifi,visits_active() && visits_cheer_age()<2000,
        visits_active()?(unsigned)visits_elapsed():0,visits_available(),
        care.guest?0:1,care.action[0],care.action[1]);
}
#ifndef ESP_PLATFORM
void visits_simulate_prompt(bool outgoing)
{
    visits_stop();
    visit.saved=(friend_t){.buddy=42,.enabled=1};
    visit.mode=outgoing?INVITE:LISTEN;
    visit.peer=(cat_look_t){.fur=7,.pattern=6,.ink=5,.ears=7};
    visit.deadline=lv_tick_get()+24000;
    visit.session=(visit_link_t){.asking=!outgoing,.waiting=outgoing,.prompt=lv_tick_get()};
}
void visits_simulate(bool on,bool away)
{
    visits_stop();
    if(!on) { visit.saved=(friend_t){0}; return; }
    visit.mode=SEND;
    visit.peer=(cat_look_t){.fur=7,.pattern=6,.ink=5,.ears=7};
    visit.session=(visit_link_t){.active=true,.away=away,.started=lv_tick_get(),.cheer=lv_tick_get()-2000};
    visit.session.link.me.flags=VS_ACK | (away ? 0 : VISIT_ACCEPTS_PILE);
    visit.session.link.other.flags=VS_ACK | (away ? VISIT_ACCEPTS_PILE : 0);
}
void visits_simulate_pile(void)
{
    if(visits_active() && !visits_away())visit.session.link.other.flags|=VISIT_LEFT_PILE;
}

static void reply_to_beacon(visit_link_t *peer)
{
    vs_link_t *local=&visit.session.link;
    uint32_t now=lv_tick_get();
    ++local->me.seq;
    vs_accept(&peer->link,&local->me,now);
    ++peer->link.me.seq;
    vs_accept(local,&peer->link.me,now);
    visits_tick();
}

void visits_simulate_ready(void)
{
    visits_stop();
    visit.loaded=true;
    visit.saved=(friend_t){.buddy=42,.enabled=1};
    uint32_t now=lv_tick_get();
    schedule(now);
    begin(LISTEN,now);
    visit_link_t peer;
    visit_link_init(&peer,1,42,false,true,true,now);
    reply_to_beacon(&peer);
}

// Step only the visit manager. Advancing the simulator's global timers by
// several minutes here would also fire unrelated alarms and dim the display.
static uint32_t check_ms;
static uint32_t check_now(void) { return check_ms; }

static bool exchange(visit_link_t *peer)
{
    vs_link_t *local=&visit.session.link;
    ++local->me.seq;
    ++peer->link.me.seq;
    if(!vs_accept(&peer->link,&local->me,check_ms) ||
       !vs_accept(local,&peer->link.me,check_ms))return false;
    visits_tick();
    visit_link_step(peer,check_ms);
    return true;
}

static bool scheduled_visit(bool away)
{
    check_ms=visit.next_auto-2000;
    visits_tick();
    if(visit.mode!=LISTEN || visits_available())return false;
    visit_link_t peer;
    visit_link_init(&peer,1,42,false,away,true,check_ms);
    reply_to_beacon(&peer);
    if(!visits_available())return false;
    // A stale beacon cannot authorize the trip when its scheduled time arrives.
    check_ms=visit.next_auto;
    visits_tick();
    if(visit.mode!=LISTEN || visits_available())return false;
    reply_to_beacon(&peer);
    if(visit.mode!=AUTO || visits_available() || visit.deadline-check_ms!=INVITE_MS)return false;
    vs_link_t *local=&visit.session.link;
    if(local->me.data[VISIT_INTENT]!=(away?0:VISIT_LAST_AWAY))return false;
    // Complete the handshake at one instant, then keep both endpoints alive
    // so only the 30-second visit duration can trigger a return.
    for(unsigned i=0;i<8;i++)if(!exchange(&peer))return false;
    uint32_t delay=visit.next_auto-check_ms;
    if(delay<300000 || delay>540000 || visit.saved.last_away!=away)return false;
    for(unsigned t=0;t<30000;t+=100) {
        if(!visits_active() || !peer.active || visits_away()!=away || peer.away==away)return false;
        check_ms+=100;
        if(!exchange(&peer))return false;
    }
    if(visits_active() || !visit.session.closing || !peer.closing)return false;
    check_ms+=500;
    visits_tick();
    return visit.mode==OFF && visit.returning && visit.next_listen==check_ms+350;
}

static bool schedule_cases(void)
{
    visit.loaded=true;
    visit.saved=(friend_t){.buddy=42};
    visits_tick();
    visits_start(true);
    visits_start(false);
    if(visit.mode!=OFF || visits_enabled())return false;
    visits_enable(true);
    visits_start(true);
    if(visit.mode!=OFF)return false;
    check_ms+=PERIOD_MS-1;
    visits_tick();
    if(visit.mode!=OFF)return false;
    check_ms++;
    visits_tick();
    if(visit.mode!=LISTEN || !(visit.session.link.me.data[VISIT_INTENT]&VISIT_PASSIVE))return false;
    check_ms+=LISTEN_MS-1;
    visits_tick();
    if(visit.mode!=LISTEN)return false;
    check_ms++;
    visits_tick();
    return visit.mode==OFF && scheduled_visit(true) && scheduled_visit(false);
}

bool visits_schedule_check(void)
{
    friend_t saved;
    bool present=settings_has("dl_cat","friend_v1");
    if(present && !settings_read("dl_cat","friend_v1",&saved,sizeof(saved)))return false;
    unsigned char previous[sizeof(visit)];
    memcpy(previous,&visit,sizeof(visit));
    memset(&visit,0,sizeof(visit));
    lv_tick_get_cb_t tick=lv_tick_get_cb();
    check_ms=1000;
    lv_tick_set_cb(check_now);
    bool ok=schedule_cases();
    visits_stop();
    lv_tick_set_cb(tick);
    memcpy(&visit,previous,sizeof(visit));
    bool restored=present ? settings_write("dl_cat","friend_v1",&saved,sizeof(saved))
                          : settings_erase("dl_cat","friend_v1");
    return ok && restored;
}
#endif
