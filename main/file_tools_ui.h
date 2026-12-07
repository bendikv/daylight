#pragma once
#include "lvgl.h"
#include "keyboard.h"
#include <stdbool.h>
#include <stddef.h>

typedef void (*ft_action_t)(int);
void ft_canvas(lv_obj_t *parent);
lv_obj_t *ft_text(lv_obj_t *parent,int x,int y,int w,const char *s,bool wrap);
lv_obj_t *ft_button(lv_obj_t *parent,int x,int y,int w,int h,const char *s,int command,ft_action_t action);
void ft_row(lv_obj_t *parent,int y,int width,const char *title,const char *detail,int command,ft_action_t action);
void ft_primary(lv_obj_t *parent,int x,int y,int w,int h,const char *s,int command,ft_action_t action);
lv_obj_t *ft_card(lv_obj_t *parent,int x,int y,int w,int h);
lv_obj_t *ft_heading(lv_obj_t *parent,int x,int y,int w,const char *s);
lv_obj_t *ft_scroll(lv_obj_t *parent,int y,int height);
/* Opens the shared keyboard and reports through the app's command handler:
   save when the text was confirmed, cancel otherwise. Returns the text field. */
lv_obj_t *ft_keyboard(lv_obj_t *parent,keyboard_t request,ft_action_t action,int save,int cancel);
typedef void (*ft_routine_t)(void *);
