#include "file_tools_ui.h"
#include "kit.h"
#include "pixel_font.h"
#include "touch_input.h"
#include <stdlib.h>

/* Starts a page. Inside kit_begin the kit decides what stays on it. */
void ft_canvas(lv_obj_t *p)
{
    if(!kit_rebuilding(p))lv_obj_clean(p);
    lv_obj_set_style_bg_color(p,lv_color_hex(KIT_INK),0);lv_obj_set_style_bg_opa(p,LV_OPA_COVER,0);
}
lv_obj_t *ft_text(lv_obj_t *p,int x,int y,int w,const char *s,bool wrap)
{
    lv_obj_t *l=kit_label(p,x,y,s,KIT_SMALL,KIT_PAPER);lv_obj_set_width(l,w);
    if(!wrap)lv_label_set_long_mode(l,LV_LABEL_LONG_MODE_DOTS);
    return l;
}
/* The command is kept on the button and the app's handler in the event, so a
   button owns no memory. */
static void clicked(lv_event_t *e)
{
    ft_action_t action=(ft_action_t)lv_event_get_user_data(e);
    action((int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e)));
}
static lv_obj_t *control(lv_obj_t *p,int x,int y,int w,int h,const char *s,int command,ft_action_t action,int fill)
{
    lv_obj_t *o=kit_button(p,x,y,w,h,s,fill,KIT_PAPER,clicked,(void *)action);
    lv_obj_set_user_data(o,(void *)(intptr_t)command);
    return o;
}
lv_obj_t *ft_button(lv_obj_t *p,int x,int y,int w,int h,const char *s,int command,ft_action_t action)
{
    return control(p,x,y,w,h,s,command,action,KIT_RAISED);
}
void ft_row(lv_obj_t *parent,int y,int width,const char *title,const char *detail,int command,ft_action_t action)
{
    lv_obj_t *row=control(parent,0,y,width,47,title,command,action,KIT_RAISED);
    lv_obj_t *name=lv_obj_get_child(row,0);
    lv_obj_set_style_text_font(name,KIT_BODY,0);
    lv_obj_set_style_text_align(name,LV_TEXT_ALIGN_LEFT,0);
    lv_obj_set_width(name,width-16);
    lv_label_set_long_mode(name,LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(name,LV_ALIGN_TOP_LEFT,8,3);
    lv_obj_t *caption=ft_text(row,8,27,width-16,detail,false);
    lv_obj_set_style_text_color(caption,lv_color_hex(KIT_MUTED),0);
}
void ft_primary(lv_obj_t *p,int x,int y,int w,int h,const char *s,int command,ft_action_t action)
{
    control(p,x,y,w,h,s,command,action,KIT_ROYAL);
}
lv_obj_t *ft_card(lv_obj_t *parent,int x,int y,int w,int h)
{
    return kit_box(parent,x,y,w,h,KIT_PANEL);
}
lv_obj_t *ft_heading(lv_obj_t *p,int x,int y,int w,const char *s)
{
    lv_obj_t *label=ft_text(p,x,y,w,s,true);
    lv_obj_set_style_text_font(label,KIT_BODY,0);
    return label;
}
lv_obj_t *ft_scroll(lv_obj_t *p,int y,int h)
{
    return kit_scroll(p,4,y,312,h);
}
static struct {ft_action_t action;int save,cancel;} typing;
static void typed(const char *text,void *context){(void)context;typing.action(text?typing.save:typing.cancel);}
lv_obj_t *ft_keyboard(lv_obj_t *p,keyboard_t request,ft_action_t fn,int save,int cancel)
{
    typing.action=fn;typing.save=save;typing.cancel=cancel;request.done=typed;
    return keyboard_open(p,&request);
}
