#include "calculator_page.h"
#include "lang.h"
#include "kit.h"
#include "file_tools_ui.h"
#include "pixel_font.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef enum { MAIN_PAD, EDIT_VALUE, CHOOSE_FAMILY, CHOOSE_FROM, CHOOSE_TO, HISTORY } calc_view_t;
enum { EDIT=1, SAVE, CANCEL, FAMILY, FROM, TO, SWAP, SHOW_HISTORY, KEY_FIRST=20, PICK=100, RECALL=200 };
static const char *const families[] = {"", N_("Length"), N_("Mass"), N_("Temperature"), N_("Volume"), N_("Area"), N_("Speed")};
static const char *const keys[] = {
    "7","8","9","/","DEL", "4","5","6","*","(",
    "1","2","3","-",")", "AC","0",".","+","="
};
static struct {
    unsigned id;
    lv_obj_t *parent, *input, *readout;
    program_data_t *data;
    void (*persist)(void);
    calc_view_t page;
    bool evaluated;
    size_t from, to;
    char amount[40], last_answer[48], error[72];
} calc;

static void draw(void);
static void activate(int command);

static lv_obj_t *key(lv_obj_t *parent, int x, int y, int w, int h, const char *s, int cmd, bool primary)
{
    lv_obj_t *o=ft_button(parent,x,y,w,h,s,cmd,activate);
    if(o && primary) lv_obj_set_style_bg_color(o,lv_color_hex(KIT_ROYAL),0);
    return o;
}
static bool valid_amount(const char *text)
{
    char *end;
    double value=strtod(text,&end);
    if(end==text || !isfinite(value))return false;
    while(isspace((unsigned char)*end))end++;
    return !*end;
}
static void select_family(unsigned family)
{
    size_t n=calculator_unit_count();
    if(family<1 || family>6)return;
    int64_t a=calc.data->value[(family-1)*2], b=calc.data->value[(family-1)*2+1];
    if(a>0 && b>0 && a<=(int64_t)n && b<=(int64_t)n &&
       calculator_unit_family(a-1)==(int)family && calculator_unit_family(b-1)==(int)family){
        calc.from=(size_t)(a-1);calc.to=(size_t)(b-1);return;
    }
    for(size_t i=0;i<n;i++) if(calculator_unit_family(i)==(int)family) {
        calc.from=i;
        calc.to=i+1<n && calculator_unit_family(i+1)==(int)family?i+1:i;
        return;
    }
}
static void convert(void)
{
    int pair=(calculator_unit_family(calc.from)-1)*2;
    calc.data->value[pair]=(int64_t)calc.from+1;
    calc.data->value[pair+1]=(int64_t)calc.to+1;
    snprintf(calc.data->text,sizeof(calc.data->text),"%s %s %s",calc.amount,
             calculator_unit_name(calc.from),calculator_unit_name(calc.to));
    calculators_run(42,0,calc.data);
}
static void restore_units(void)
{
    char from[12],to[12],amount[40],extra;
    size_t n=calculator_unit_count();
    for(size_t i=0;i<n;i++){
        if(!strcmp(calculator_unit_name(i),"C"))calc.to=i;
        if(!strcmp(calculator_unit_name(i),"F"))calc.from=i;
    }
    snprintf(calc.amount,sizeof(calc.amount),"32");
    if(sscanf(calc.data->text,"%39s %11s %11s %c",amount,from,to,&extra)==3 && valid_amount(amount)){
        size_t n=calculator_unit_count(),a=n,b=n;
        for(size_t i=0;i<n;i++){
            if(!strcasecmp(from,calculator_unit_name(i)))a=i;
            if(!strcasecmp(to,calculator_unit_name(i)))b=i;
        }
        if(a<n && b<n && calculator_unit_family(a)==calculator_unit_family(b)){
            calc.from=a;calc.to=b;strcpy(calc.amount,amount);
        }
    }
    convert();
}
static const lv_font_t *value_font(const char *text,int width)
{
    lv_point_t size;
    lv_text_get_size(&size,text,KIT_BODY,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
    return size.x<=width?KIT_BODY:KIT_SMALL;
}
static void unit_card(int x,int width,size_t unit,int cmd)
{
    lv_obj_t *card=key(calc.parent,x,115,width,69,calculator_unit_name(unit),cmd,false);
    lv_obj_t *symbol=lv_obj_get_child(card,0);
    lv_obj_set_style_text_font(symbol,KIT_SMALL,0);
    lv_obj_set_style_text_color(symbol,lv_color_hex(KIT_MUTED),0);
    lv_obj_align(symbol,LV_ALIGN_BOTTOM_MID,0,-11);
    const char *full=calculator_unit_fullname(unit);
    lv_obj_t *name=kit_fitted(card,4,14,width-8,full,value_font(full,width-8),KIT_PAPER);
    lv_obj_set_style_text_align(name,LV_TEXT_ALIGN_CENTER,0);
}
static void converter(void)
{
    int family=calculator_unit_family(calc.from);
    key(calc.parent,8,2,207,36,tr(families[family]),FAMILY,false);
    key(calc.parent,221,2,91,36,tr("Swap"),SWAP,false);
    ft_text(calc.parent,10,47,140,tr("AMOUNT"),false);
    ft_text(calc.parent,164,47,145,tr("RESULT"),false);
    key(calc.parent,8,61,145,46,calc.amount,EDIT,true);
    lv_obj_t *card=ft_card(calc.parent,159,61,153,46);
    /* Preserve every digit, also for a result in scientific notation. */
    lv_obj_t *value=ft_text(card,3,0,147,calc.data->result,true);
    lv_obj_set_style_text_font(value,value_font(calc.data->result,147),0);
    lv_obj_set_style_text_align(value,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_center(value);
    unit_card(8,145,calc.from,FROM);
    unit_card(159,153,calc.to,TO);
}
static void keypad(void)
{
    const char *line=calc.error[0]?calc.error:calc.evaluated?calc.last_answer:calc.data->text;
    lv_obj_t *display=key(calc.parent,5,1,231,39,*line?line:"0",EDIT,false);
    bool show_expression=calc.evaluated || calc.error[0];
    lv_obj_t *answer=lv_obj_get_child(display,0);
    lv_obj_align(answer,show_expression?LV_ALIGN_BOTTOM_MID:LV_ALIGN_CENTER,0,show_expression?-1:0);
    if(calc.error[0])lv_obj_set_style_text_color(answer,lv_color_hex(KIT_YELLOW),0);
    lv_obj_t *expression=kit_fitted(display,6,1,219,show_expression?calc.data->text:"",KIT_SMALL,KIT_SKY);
    lv_obj_set_style_text_align(expression,LV_TEXT_ALIGN_CENTER,0);
    key(calc.parent,240,1,75,39,tr("History"),SHOW_HISTORY,false);
    for(size_t i=0;i<sizeof(keys)/sizeof(keys[0]);i++){
        key(calc.parent,5+62*(i%5),45+38*(i/5),58,35,keys[i],KEY_FIRST+(int)i,i==19);
    }
}
static bool history_item(unsigned index,char expression[152],char answer[48])
{
    const char *line=calc.data->result;
    while(index-- && *line){
        line=strchr(line,'\n');
        if(!line)return false;
        ++line;
    }
    const char *equals=strstr(line," = ");
    size_t length=strcspn(line,"\n");
    if(!equals || equals>=line+length)return false;
    size_t left=(size_t)(equals-line);
    if(length<left+3)return false;
    size_t right=length-left-3;
    if(left==0 || left>150 || right==0 || right>=48)return false;
    memcpy(expression,line,left);expression[left]=0;
    memcpy(answer,equals+3,right);answer[right]=0;
    return valid_amount(answer);
}
static void draw_page(void)
{
    ft_canvas(calc.parent);
    calc.input=NULL;
    if(calc.page==MAIN_PAD){
        if(calc.id==41)keypad();else converter();
        return;
    }
    if(calc.page==EDIT_VALUE){
        calc.input=ft_keyboard(calc.parent,(keyboard_t){.title=calc.id==41?tr("Expression"):tr_at("converter","Amount"),
            .value=calc.id==41?calc.data->text:calc.amount,.limit=calc.id==41?150:38,
            .accept=calc.id==41?tr("Use"):tr("Convert"),.kind=calc.id==41?KEYS_MATH:KEYS_NUMBER},activate,SAVE,CANCEL);
        return;
    }
    if(calc.page==HISTORY){
        ft_heading(calc.parent,8,6,210,tr("Recent results"));
        key(calc.parent,237,1,75,37,tr("Done"),CANCEL,false);
        lv_obj_t *list=ft_scroll(calc.parent,46,146);
        char expression[152],answer[48];
        if(!history_item(0,expression,answer)){
            ft_text(list,6,5,290,tr("Completed calculations appear here."),true);
            return;
        }
        ft_text(list,6,0,290,tr("Tap a result to use it again"),false);
        for(unsigned i=0;history_item(i,expression,answer);i++)
            ft_row(list,17+(int)i*49,295,answer,expression,RECALL+(int)i,activate);
        return;
    }
    const char *title=calc.page==CHOOSE_FAMILY?tr("Measurement"):calc.page==CHOOSE_FROM?tr("From unit"):tr("To unit");
    ft_heading(calc.parent,8,6,202,title);
    key(calc.parent,220,0,92,37,tr("Cancel"),CANCEL,false);
    lv_obj_t *list=ft_scroll(calc.parent,42,152);
    int y=0;
    if(calc.page==CHOOSE_FAMILY){
        for(int i=1;i<=6;i++,y+=41)key(list,2,y,292,38,tr(families[i]),PICK+i,
                                        i==calculator_unit_family(calc.from));
    } else {
        for(size_t i=0;i<calculator_unit_count();i++){
            if(calculator_unit_family(i)!=calculator_unit_family(calc.from))continue;
            lv_obj_t *b=key(list,2,y,292,38,calculator_unit_name(i),PICK+(int)i,
                            i==(calc.page==CHOOSE_FROM?calc.from:calc.to));
            lv_obj_t *short_name=lv_obj_get_child(b,0);
            lv_obj_set_width(short_name,70);
            lv_obj_align(short_name,LV_ALIGN_LEFT_MID,5,0);
            ft_text(b,83,11,204,calculator_unit_fullname(i),false);
            y+=41;
        }
    }
}
static void draw(void)
{
    if(!calc.parent)return;
    kit_begin(calc.parent,calc.page==EDIT_VALUE?KIT_FRESH:kit_key(0,calc.id<<8|(unsigned)calc.page));
    draw_page();
    kit_end(calc.parent);
}
static void evaluate(void)
{
    char history[sizeof(calc.data->result)];
    memcpy(history,calc.data->result,sizeof(history));
    calculators_run(41,0,calc.data);
    char *equals=strrchr(calc.data->result,'=');
    if(!equals){
        memcpy(calc.data->result,history,sizeof(history));
        snprintf(calc.error,sizeof(calc.error),"%s",tr("Check expression"));
        calc.evaluated=false;
        return;
    }
    snprintf(calc.last_answer,sizeof(calc.last_answer),"%.45s",equals+2);
    size_t used=strlen(calc.data->result);
    size_t first=strcspn(history,"\n");
    if(history[0] && (used!=first || strncmp(history,calc.data->result,used))){
        const char *line=history;
        while(*line){
            size_t length=strcspn(line,"\n");
            if(!length || used+length+2>sizeof(calc.data->result))break;
            calc.data->result[used++]='\n';
            memcpy(calc.data->result+used,line,length);
            used+=length;calc.data->result[used]=0;
            line+=length;
            if(*line=='\n')line++;
        }
    }
    calc.evaluated=true;
    calc.persist();
}
static void type_key(const char *s)
{
    char *expression=calc.data->text;
    calc.error[0]=0;
    if(!strcmp(s,"=")){evaluate();return;}
    if(!strcmp(s,"AC"))expression[0]=0;
    else if(!strcmp(s,"DEL")){
        size_t n=strlen(expression);
        if(n)expression[n-1]=0;
    } else {
        if(calc.evaluated){
            if(strchr("+-*/",*s))snprintf(expression,sizeof(calc.data->text),"%s",calc.last_answer);
            else expression[0]=0;
        }
        size_t n=strlen(expression);
        if(n<150){expression[n]=*s;expression[n+1]=0;}
    }
    calc.evaluated=false;
}
static void activate(int cmd)
{
    if(cmd>=RECALL && calc.page==HISTORY){
        char expression[152],answer[48];
        if(history_item((unsigned)(cmd-RECALL),expression,answer)){
            snprintf(calc.data->text,sizeof(calc.data->text),"%s",expression);
            snprintf(calc.last_answer,sizeof(calc.last_answer),"%s",answer);
            calc.error[0]=0;calc.evaluated=true;calc.page=MAIN_PAD;
        }
    } else if(cmd>=PICK){
        int choice=cmd-PICK;
        if(calc.page==CHOOSE_FAMILY)select_family(choice);
        else if(calc.page==CHOOSE_FROM)calc.from=(size_t)choice;
        else if(calc.page==CHOOSE_TO)calc.to=(size_t)choice;
        calc.page=MAIN_PAD;convert();calc.persist();
    } else if(cmd>=KEY_FIRST && cmd<KEY_FIRST+20){
        type_key(keys[cmd-KEY_FIRST]);
    } else switch(cmd){
        case EDIT: calc.page=EDIT_VALUE;break;
        case CANCEL: calc.page=MAIN_PAD;break;
        case SHOW_HISTORY: calc.page=HISTORY;break;
        case FAMILY: calc.page=CHOOSE_FAMILY;break;
        case FROM: calc.page=CHOOSE_FROM;break;
        case TO: calc.page=CHOOSE_TO;break;
        case SAVE:{
            const char *s=lv_textarea_get_text(calc.input);
            if(calc.id==41){
                snprintf(calc.data->text,sizeof(calc.data->text),"%s",s);
                calc.evaluated=false;calc.error[0]=0;
            } else {
                if(!valid_amount(s)){
                    keyboard_message(tr("Enter a number"));
                    return;
                }
                snprintf(calc.amount,sizeof(calc.amount),"%s",s);convert();calc.persist();
            }
            calc.page=MAIN_PAD;
            break;
        }
        case SWAP:{
            char val[40];
            if(sscanf(calc.data->result,"%39s",val)==1 && valid_amount(val))strcpy(calc.amount,val);
            size_t temp=calc.from;calc.from=calc.to;calc.to=temp;
            convert();calc.persist();break;
        }
    }
    draw();
}
void calculator_page_open(unsigned id,lv_obj_t *parent,program_data_t *data,void (*save)(void))
{
    calc.id=id;calc.parent=parent;calc.data=data;calc.persist=save;calc.page=MAIN_PAD;
    calc.evaluated=false;calc.error[0]=0;
    if(id==42)restore_units();
    draw();
}
const char *calculator_page_source_unit(void){return calc.parent && calc.id==42?calculator_unit_name(calc.from):"";}
bool calculator_page_back(void)
{
    if(!calc.parent || calc.page==MAIN_PAD)return false;
    calc.page=MAIN_PAD;draw();return true;
}
void calculator_page_close(void)
{
    calc.parent=NULL;calc.input=NULL;calc.data=NULL;
}
