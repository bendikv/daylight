#pragma once
#include "../boards/emodot/arcade_game.h"
void g_rect(int x,int y,int w,int h,int c){(void)x;(void)y;(void)w;(void)h;(void)c;}
void g_box(int x,int y,int w,int h,int c){g_rect(x,y,w,h,c);}
void g_line(int x,int y,int x2,int y2,int thickness,int c){g_rect(x,y,x2,y2,c);(void)thickness;}
void g_disc(int x,int y,int r,int c){g_rect(x,y,r,r,c);}
void g_text(int x,int y,int scale,int color,const char *s){g_rect(x,y,scale,0,color);(void)s;}
void g_num(int x,int y,int scale,int c,int n){g_rect(x,y,scale,n,c);}
void g_cat(int x,int y,int scale,cat_pose_t p,bool mirror){g_rect(x,y,scale,p,mirror);}
void g_opponent_cat(int x,int y,int scale,cat_pose_t p,bool mirror){g_cat(x,y,scale,p,mirror);}
void g_prop(int x,int y,int scale,cat_prop_t p){g_rect(x,y,scale,p,0);}
bool g_ru(void){return false;}

void g_chime(int tone){(void)tone;}
