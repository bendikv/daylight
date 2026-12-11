#include "os_stage.h"
#include "lang.h"
#if DAYLIGHT_STAGE >= 4
#include "device_journeys.h"
#include "browser.h"
#include "voice_shortcut_app.h"
#include "library.h"
#include "ui.h"
#include "calculator_page.h"
#include "board.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    unsigned id;
    struct { const char *control,*result; } steps[7];
} journey_t;

/* The converter's source button is named after whichever unit was last saved. */
static const char SOURCE_UNIT[]="source unit";
/* The six original apps additionally exercise their specific controls together
   in ui_check_core. These foreground checks leave user documents untouched. */
static const journey_t journeys[]={
    {3,{{"Search apps","Find app"},{"Cancel","Favorites"}}},
    {5,{{"Power history","Live"},{"Live","Power history"}}},
    {6,{{"PSRAM","Internal RAM"},{"Internal RAM","PSRAM"}}},
    {14,{{"Splits","Totals"},{"Totals","Splits"}}},
    {15,{{"Edit timer","5 min"},{"5 min","00:05:00"},{"Cancel","Edit timer"}}},
    {21,{{"Internal","Find"},{"Find","Filter"},{"Cancel","Menu"}}},
    {22,{{"SD Trash","SD / Trash"},{"Up","CARD ONLINE"}}},
    {23,{{"Pocket Counter","Run once"},{"Run once","Count"},{"Count","1"},{"Close app","Reopen last app"},{"Reopen last app","Run once"}}},
    {24,{{"Quick note","Edit draft"},{"Cancel","Quick note"}}},
    {27,{{"Open file","Choose a file"},{"Cancel","Check a file"}}},
    {30,{{"Open file","Choose a file"},{"Cancel","Open file"}}},
    {31,{{"New","Today"},{"Today","No date"},{"No date","Due YYYY-MM-DD: -"}}},
    {32,{{"To pack","All items"},{"All items","To pack"}}},
    {33,{{"Totals","Back"},{"Back","New"}}},
    {41,{{"History","Recent results"},{"Done","="}}},
    {42,{{SOURCE_UNIT,"From unit"},{"Cancel","Swap"}}},
    {52,{{"Browse","Internal"},{"Cancel","Browse"}}},
    {53,{{"Step 5","+1 BPM"},{"Step 1","+5 BPM"}}},
    {VOICE_SHORTCUT_APP_ID,{{"Focus Timer","Hold to talk"},{"Cancel","Daily Alarm"}}},
    {58,{{"Browse","Internal"},{"Cancel","Browse"}}},
    {59,{{"Fill","Tap an area to fill"},{"Fill","Draw on the grid"}}},
    {71,{{"Add hidden network","Enter passphrase"},{"Enter passphrase","Show"},{"Show","Hide"},{"Hide","Show"},{"Cancel","Enter passphrase"}}},
    {72,{{"Link details","Local link details"},{"Back","Link details"}}},
    {73,{{"Let a phone connect","Stop being visible"},{"Stop being visible","Become visible"},{"Back","Turn Bluetooth off"},{"Turn Bluetooth off","Turn Bluetooth on"}}},
    {BROWSER_APP_ID,{{"Bookmarks","Back"},{"Back","Search or address"}}},
    {76,{{"Pick file","Internal"},{"Cancel","Private hotspot"}}},
    {80,{{"Presets","UTC+05:00"},{"Back","Presets"}}},
};
static lv_obj_t *label_named(lv_obj_t *root,const char *name)
{
    if(lv_obj_has_flag(root,LV_OBJ_FLAG_HIDDEN))return NULL;
    if(lv_obj_check_type(root,&lv_label_class) && (!strcmp(lv_label_get_text(root),name) || !strcmp(lv_label_get_text(root),tr(name))))return root;
    for(uint32_t i=0;i<lv_obj_get_child_count(root);i++){
        lv_obj_t *found=label_named(lv_obj_get_child(root,i),name);
        if(found)return found;
    }
    return NULL;
}
static bool step(const char *label,bool tap)
{
    for(unsigned attempt=0;attempt<45;attempt++) {
        if(board_display_lock(200)){
            lv_obj_t *obj=label_named(lv_screen_active(),label);
            if(tap){
                while(obj && !lv_obj_has_flag(obj,LV_OBJ_FLAG_CLICKABLE))obj=lv_obj_get_parent(obj);
                if(obj && lv_obj_has_state(obj,LV_STATE_DISABLED))obj=NULL;
            }
            bool found=obj!=NULL;
            if(found && tap)lv_obj_send_event(obj,LV_EVENT_SHORT_CLICKED,NULL);
            board_display_unlock();
            if(found)return true;
        }
        vTaskDelay(pdMS_TO_TICKS(70));
    }
    return false;
}
static bool open_program(unsigned id)
{
    if(!board_display_lock(1000))return false;
    bool ok=ui_check_launch(id);
    board_display_unlock();
    return ok;
}
bool device_journeys(char *summary,size_t capacity)
{
    char result[224]="Display busy";
    unsigned passed=0;
    if(!open_program(1) || !board_display_lock(2000)) {
        snprintf(summary,capacity,"Display or session busy");return false;
    }
    bool core=ui_check_core(result,sizeof(result));
    board_display_unlock();
    printf("DL PROGRESS original_six=%s %s\n",core?"ok":"failed",result);
    if(core)passed+=6;
    for(size_t i=0;i<sizeof(journeys)/sizeof(*journeys);i++){
        const journey_t *j=&journeys[i];
        const char *miss=open_program(j->id)?NULL:"launch";
        for(unsigned k=0;!miss && k<7 && j->steps[k].control;k++){
            const char *control=j->steps[k].control;
            if(control==SOURCE_UNIT)control=calculator_page_source_unit();
            if(!*control || !step(control,true))miss=j->steps[k].control;
            else if(!step(j->steps[k].result,false))miss=j->steps[k].result;
        }
        printf("DL PROGRESS id=%u %s %s\n",j->id,miss?"failed":"ok",miss?miss:"");
        if(!miss)passed++;
        open_program(1);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
    unsigned total = library_count();
    snprintf(summary,capacity,"device UI journeys passed=%u/%u",passed,total);
    return passed==total;
}
#endif
