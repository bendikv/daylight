/* Seven magnets and a spring-loaded pearl. In challenge mode the player
   traces a constellation in one trail, undoing by retracing the last link. */
#include "arcade_game.h"
#include <math.h>
#include <string.h>

enum { NODES = 7, EDGES = 12, STAGES = 12, NIGHT = 0x020410, PEARL = 24 };
typedef struct { int x,y; } point_t;
static const point_t node[NODES] = {
    {180,180},{274,180},{227,261},{133,261},{86,180},{133,99},{227,99}
};

/* 0..5 are spokes, 6..11 are the sides. Reading the routes in order is
   one solution, but every complete trail counts. Rotate and reflect them
   each run without changing solvability. */
static const char *const patterns[STAGES] = {
    "0123", "16021", "01204", "105603", "1234561", "0120432",
    "10612345", "10216032", "034012054", "1605432102", "10216034054", "16504301206"
};
typedef struct {
    float x,y,vx,vy,goal_x,goal_y;
    int active, previous, pulse, rejected, warning, complete;
    int all, left, count, length, hint;
    uint8_t route[EDGES+1];
    bool held, hint_down, assisted, rewind;
} magnet_t;
_Static_assert(sizeof(magnet_t) <= sizeof(((game_t *)0)->state), "Magnet storage");

static int link_bit(int from,int to)
{
    if (from == to) return 0;
    if (!from || !to) return 1 << (from+to-1);
    if (from > to) { int k=from; from=to; to=k; }
    if (from==1 && to==6) return 1<<11;
    return to==from+1 ? 1<<(from+5) : 0;
}

static int distance2(point_t p,int x,int y)
{
    int dx = p.x-x, dy = p.y-y;
    return dx*dx+dy*dy;
}

static int nearest(int x,int y)
{
    int best = 0;
    for (int n=1;n<NODES;n++)
        if (distance2(node[n],x,y) < distance2(node[best],x,y)) best = n;
    return best;
}

static int transform(int index,int rotation,int sign)
{
    return index ? 1 + (rotation + sign*(index-1) + 6)%6 : 0;
}

static void reset_board(game_t *g)
{
    magnet_t *m = (magnet_t *)g->state.data;
    memset(m,0,sizeof(*m));
    m->previous = m->rejected = m->hint = -1;
    if (!g->freeplay) {
        const char *route = patterns[g->level-1];
        int rotation = g->level == 1 ? 0 : g_rand(g,6);
        int sign = g->level == 1 || g_rand(g,2) ? 1 : -1;
        int last = transform(*route-'0',rotation,sign);
        m->active = m->route[0] = last;
        for (++route; *route; ++route) {
            int next = transform(*route-'0',rotation,sign);
            m->all |= link_bit(last,next);
            m->count++;
            last=next;
        }
        m->left=m->all;
    }
    m->x = m->goal_x = node[m->active].x;
    m->y = m->goal_y = node[m->active].y;
    m->pulse = 380;
}

static void magnet_start(game_t *g)
{
    g->level = 1;
    g->lives = 0;
    reset_board(g);
}

/* Edges on a trail always preserve Euler parity. Check connectivity after
   each possible step to avoid suggesting moves that maroon a separate loop. */
static bool connected(int mask,int start)
{
    int reached = 1<<start, previous = 0;
    while (mask && reached != previous) {
        previous = reached;
        for (int i=0; i<NODES; ++i) {
            if (!(reached & (1<<i))) continue;
            for (int j=0; j<NODES; ++j) {
                int edge = mask & link_bit(i,j);
                if (!edge) continue;
                reached |= 1<<j;
                mask ^= edge;
            }
        }
    }
    return !mask;
}

static int suggest(const magnet_t *m)
{
    for (int n=0; n<NODES; ++n) {
        int edge = m->left & link_bit(m->active,n);
        if (edge && connected(m->left ^ edge,n)) return n;
    }
    return -1;
}

static void anchor(game_t *g,int n)
{
    magnet_t *m = (magnet_t *)g->state.data;
    m->previous=m->active;
    m->active=n;
    m->pulse=380;
    m->hint=m->rejected=-1;
    m->warning=0;
    m->rewind=false;
    g_chime(n ? n-1 : 6);
}

static void follow(game_t *g,int n)
{
    magnet_t *m = (magnet_t *)g->state.data;
    if (n==m->active) return;
    if (g->freeplay) { anchor(g,n); return; }
    int edge = link_bit(m->active,n);
    if (m->left & edge) {
        m->left ^= edge;
        m->route[++m->length] = n;
    } else if (m->length && n==m->route[m->length-1]) {
        m->left |= edge;
        --m->length;
        m->assisted=true;
    } else {
        if (m->rejected != n) {
            m->warning=440;
            m->rejected=n;
        }
        return;
    }
    anchor(g,n);
    if (!m->left) {
        g->score += m->count*20 + (m->assisted ? 0 : 80);
        m->complete = 1060;
        m->held = false;
    } else if (suggest(m) < 0) {
        m->hint = m->route[m->length-1];
        m->rewind = true;
    }
}

static void magnet_touch(game_t *g,int x,int y)
{
    magnet_t *m = (magnet_t *)g->state.data;
    int n = nearest(x,y);
    int d2=distance2(node[n],x,y);
    /* Hysteresis keeps two magnets from fighting on a bisector. In the
       puzzle ask for deliberate entries into the large destination dots. */
    if (g->freeplay ? d2+1200<distance2(node[m->active],x,y) : d2<38*38) follow(g,n);
    point_t p = node[m->active];
    float dx = x-p.x, dy=y-p.y;
    float force = g->freeplay ? 0.68f : 0.38f;
    if (m->complete) force=0;
    float r2 = dx*dx + dy*dy;
    if (r2 > 48*48) force *= 48.f/sqrtf(r2);
    m->goal_x=p.x + force*dx;
    m->goal_y=p.y + force*dy;
}

static void spring(magnet_t *m,int dt)
{
    /* Semi-implicit spring with damping. A large move overshoots once and
       settles. Substeps keep that feel at both 20 and 60 frames per second. */
    while (dt>0) {
        int step = dt > 7 ? 7 : dt;
        dt -= step;
        float t = 0.001f*step;
        m->vx += (600.f*(m->goal_x-m->x)-28.f*m->vx)*t;
        m->vy += (600.f*(m->goal_y-m->y)-28.f*m->vy)*t;
        m->x += m->vx*t;
        m->y += m->vy*t;
        float x=m->x-180,y=m->y-180;
        if (x*x+y*y > 121*121) {
            float s=121.f/sqrtf(x*x+y*y);
            m->x=180+x*s;
            m->y=180+y*s;
            float outward=(x*m->vx+y*m->vy)/(x*x+y*y);
            if (outward>0) { m->vx-=x*outward; m->vy-=y*outward; }
        }
    }
    if (fabsf(m->goal_x-m->x)+fabsf(m->goal_y-m->y)<0.24f && fabsf(m->vx)+fabsf(m->vy)<4.f) {
        m->x=m->goal_x; m->y=m->goal_y;
        m->vx=m->vy=0;
    }
}

static void magnet_tick(game_t *g,int dt)
{
    magnet_t *m = (magnet_t *)g->state.data;
    if (m->pulse > 0) { m->pulse -= dt; g->dirty=true; }
    if (m->warning > 0) {
        m->warning -= dt;
        if (m->warning<=0) { m->rejected=-1; g->dirty=true; }
    }
    if (m->complete > 0 && (m->complete-=dt)<=0) {
        if (g->level == STAGES) g->finish=2;
        else { ++g->level; reset_board(g); }
        g->dirty=true;
        return;
    }
    if (m->x!=m->goal_x || m->y!=m->goal_y || m->vx!=0 || m->vy!=0) {
        int x=(int)(m->x+0.5f), y=(int)(m->y+0.5f);
        spring(m,dt);
        if ((int)(m->x+0.5f)!=x || (int)(m->y+0.5f)!=y) g->dirty=true;
    }
}

static bool hint_at(int x,int y) { return x>=118 && x<242 && y>=295 && y<341; }

static void magnet_event(game_t *g,g_event_t e,int x,int y,int dt)
{
    magnet_t *m = (magnet_t *)g->state.data;
    if (g->finish) return;
    if (e == G_TICK) { magnet_tick(g,dt); return; }
    if (m->complete) return;
    if (e == G_DOWN) {
        m->hint_down = !g->freeplay && hint_at(x,y);
        m->held = !m->hint_down;
    }
    if (m->hint_down) {
        if (e == G_UP && hint_at(x,y)) {
            if (m->rewind) follow(g,m->route[m->length-1]);
            else {
                m->assisted=true;
                m->hint=suggest(m);
            }
        }
        if (e == G_UP || e == G_CANCEL) m->hint_down=false;
        if (e == G_UP) {
            m->goal_x=node[m->active].x;
            m->goal_y=node[m->active].y;
        }
        return;
    }
    if (!m->held) return;
    if (e != G_CANCEL) magnet_touch(g,x,y);
    if (e == G_UP || e == G_CANCEL || m->complete) {
        m->held = false;
        m->goal_x=node[m->active].x;
        m->goal_y=node[m->active].y;
    }
}

/* A thin circle via paired spans, keeping the inner pixels untouched. */
static void orbit(int x,int y,int radius,int width,int ink)
{
    int outer=radius, inner=radius-width;
    for (int dy=0;dy<=radius;dy++) {
        while (outer*outer+dy*dy>radius*radius) --outer;
        while (inner>=0 && inner*inner+dy*dy>(radius-width)*(radius-width)) --inner;
        for (int sign=1; sign>=-1; sign-=2) {
            int row=y+sign*dy;
            if (inner<0) g_rect(x-outer,row,outer*2+1,1,ink);
            else {
                g_rect(x-outer,row,outer-inner,1,ink);
                g_rect(x+inner+1,row,outer-inner,1,ink);
            }
            if (!dy) break;
        }
    }
}

static void star_burst(int x,int y,int r,int c)
{
    g_rect(x-1,y-r,3,2*r+1,c);
    g_rect(x-r,y-1,2*r+1,3,c);
    if (r>5) {
        g_rect(x-3,y-3,7,7,c);
        g_rect(x-2,y-5,5,11,c);
        g_rect(x-5,y-2,11,5,c);
    }
}

static void night_sky(const magnet_t *m)
{
    g_rect(0,0,360,360,NIGHT);
    /* A faint field behind the seven anchors moves with the pearl. */
    for (int i=0;i<64;i++) {
        int dx=(i*83+31)%268-134, dy=(i*97+56)%268-134;
        if (dx*dx+dy*dy>131*131) continue;
        int x=180+dx+((int)m->x-180)/25;
        int y=180+dy+((int)m->y-180)/25;
        if (!(i%9)) star_burst(x,y,3,0x293263);
        else g_rect(x,y,2,2,i%3 ? 0x161c43 : 0x2a316e);
    }
    orbit(180,180,151,11,0x081134);
    orbit(180,180,148,5,0x172c7c);
    orbit(180,180,146,2,0x65a6ff);
    /* Each anchor carries an index mark on the precision ring. */
    for (int i=1;i<NODES;i++) {
        int dx=node[i].x-180,dy=node[i].y-180;
        int c=i==m->active ? G_AQUA : 0x526cbf;
        g_line(180+dx*140/94,180+dy*140/94,180+dx*152/94,180+dy*152/94,3,c);
        for (int s=-1;s<=1;s+=2) {
            int x=180+dx*145/94+s*dy/8, y=180+dy*145/94-s*dx/8;
            g_rect(x-1,y-1,3,3,c);
        }
    }
}

static void trail(const magnet_t *m)
{
    for (int i=0;i<NODES;i++) {
        for (int j=i+1;j<NODES;j++) {
            int edge=link_bit(i,j);
            if (!(m->all & edge)) continue;
            point_t p=node[i], q=node[j];
            bool lit = m->left & edge;
            if (lit) {
                g_line(p.x,p.y,q.x,q.y,11,0x0a215e);
                g_line(p.x,p.y,q.x,q.y,6,0x2248e7);
                g_line(p.x,p.y,q.x,q.y,2,G_AQUA);
                if (m->pulse>0 && (i==m->active || j==m->active)) {
                    int t=i==m->active ? 380-m->pulse : m->pulse;
                    g_disc(p.x+(q.x-p.x)*t/380,p.y+(q.y-p.y)*t/380,3,G_WHITE);
                }
            } else {
                g_line(p.x,p.y,q.x,q.y,3,0x12453f);
                star_burst((p.x+q.x)/2,(p.y+q.y)/2,4,G_MINT);
            }
        }
    }
    if (m->hint>=0) {
        point_t a=node[m->active], b=node[m->hint];
        int x=(a.x+b.x)/2,y=(a.y+b.y)/2;
        int dx=(b.x-a.x)/10, dy=(b.y-a.y)/10;
        int ink=m->rewind?G_PINK:G_GOLD;
        g_disc(x,y,14,NIGHT);
        g_line(x-dx,y-dy,x+dx,y+dy,3,ink);
        g_line(x+dx,y+dy,x-dy,y+dx,3,ink);
        g_line(x+dx,y+dy,x+dy,y-dx,3,ink);
    }
}

static void reticle(const magnet_t *m)
{
    point_t p=node[m->active];
    if (m->pulse > 0) {
        int r = 12 + (380-m->pulse)/9;
        orbit(p.x,p.y,r,2,m->pulse>200 ? G_AQUA : m->pulse>100 ? 0x297ad5 : 0x163761);
    }
    orbit(p.x,p.y,37,5,0x104680);
    orbit(p.x,p.y,36,2,0x76c7ff);
    orbit(p.x,p.y,18,4,0x59e5ff);
    for (int i=1; i<NODES; i++) {
        int dx = node[i].x-180, dy = node[i].y-180;
        g_line(p.x+dx*20/94,p.y+dy*20/94,p.x+dx*34/94,p.y+dy*34/94,2,0x59abff);
    }
}

static void pearl(const magnet_t *m)
{
    int x=(int)(m->x+0.5f), y=(int)(m->y+0.5f);
    int dx=(int)(m->vx/170), dy=(int)(m->vy/170);
    if (dx || dy) {
        g_disc(x-3*dx,y-3*dy,22,0x271659);
        g_disc(x-2*dx,y-2*dy,24,0x4135a4);
    }
    /* Reflected blues above, lilac below and an offset white-hot core. */
    g_disc(x,y,PEARL+6,0x1b266e);
    g_disc(x,y,PEARL+4,0x256dd7);
    g_disc(x,y,PEARL+2,0x77e9ff);
    g_disc(x,y,PEARL,0xa690ff);
    g_disc(x,y-2,PEARL-2,0xd8cfff);
    g_disc(x-1,y-3,PEARL-3,0xc4f7ff);
    g_disc(x-2,y-5,PEARL-6,G_WHITE);
    g_disc(x-12,y-14,4,G_WHITE);
    g_disc(x-17,y-7,2,G_WHITE);
    star_burst(x+13-dx,y+12-dy,4,G_WHITE);
}

static void magnet_draw(const game_t *g)
{
    const magnet_t *m = (const magnet_t *)g->state.data;
    night_sky(m);
    if (!g->freeplay) trail(m);
    for (int i=0;i<NODES;i++) {
        point_t p=node[i];
        if (g->freeplay) {
            g_disc(p.x,p.y,10,0x0b163e);
            g_disc(p.x,p.y,7,0x1c448f);
            g_disc(p.x,p.y,5,0x66caff);
            g_disc(p.x-1,p.y-1,3,0xd6ffff);
        } else {
            bool ready=link_bit(m->active,i) & m->left;
            bool connected_dot=false;
            for (int j=0;j<NODES;j++) if (link_bit(i,j) & m->all) connected_dot=true;
            if (!connected_dot && i != m->rejected) {
                orbit(p.x,p.y,7,2,0x253463);
                continue;
            }
            bool error=i==m->rejected || (i==m->hint && m->rewind);
            if (ready || i==m->hint || error) {
                g_disc(p.x,p.y,22,error ? 0x441333 : 0x3f201e);
                g_disc(p.x,p.y,18,error ? 0xa3235a : 0x924117);
                g_disc(p.x,p.y,14,error ? G_PINK : 0xff9613);
                g_disc(p.x,p.y-1,12,error ? 0xff83c0 : G_GOLD);
                star_burst(p.x,p.y-1,9,G_WHITE);
                if (i==m->hint) orbit(p.x,p.y,24,2,error ? G_PINK : G_GOLD);
            } else {
                g_disc(p.x,p.y,13,0x0d1b4e);
                g_disc(p.x,p.y,10,0x313fb2);
                g_disc(p.x,p.y,8,0x48b6ff);
                star_burst(p.x,p.y,5,0xdbffff);
            }
        }
    }
    reticle(m);
    pearl(m);
    if (!g->freeplay) {
        int step=12;
        for (int i=0;i<m->count;i++) {
            int x=180-(m->count-1)*step/2+i*step;
            g_rect(x-4,51,8,6,i<m->length ? 0x19a8a4 : 0x292958);
            g_rect(x-4,51,8,3,i<m->length ? G_MINT : 0x5665a5);
        }
        int top=m->complete ? 0x31d1ba : m->rewind ? G_PINK : 0x6b8aff;
        int base=m->complete ? 0x0f5850 : m->rewind ? 0x622449 : 0x1c3085;
        g_box(123,296,114,41,base);
        g_box(125,297,110,35,m->hint_down ? G_BLUE : 0x132455);
        g_rect(132,297,96,2,top);
        g_rect(133,299,16,2,G_WHITE);
        if (m->complete)
            g_text(180,309,2,G_MINT,g_ru() ? "ГОТОВО!" : "CLEAR!");
        else {
            star_burst(137,316,4,top);
            star_burst(223,316,4,top);
            g_text(180,309,2,m->rewind ? G_PINK : G_WHITE,
                   m->rewind ? (g_ru() ? "НАЗАД" : "UNDO") : (g_ru() ? "ПОМОЩЬ" : "HINT"));
        }
    }
}

static void magnet_icon(int x,int y)
{
    orbit(x,y,19,2,0x65a6ff);
    for (int i=1;i<NODES;i++) g_disc(x+(node[i].x-180)/7,y+(node[i].y-180)/7,2,G_AQUA);
    g_disc(x,y,9,G_BLUE);
    g_disc(x,y,7,G_WHITE);
}

const game_def_t game_magnet = {
    "Magnet", "Магнит",
    "Trace each blue link once.\nDrag or tap gold dots to move.\nGo back one link to undo.",
    "Пройди синие линии по разу.\nВеди шар или жми жёлтые точки.\nШаг назад отменяет ход.",
    G_MINT, magnet_icon, magnet_start, magnet_event, magnet_draw
};
