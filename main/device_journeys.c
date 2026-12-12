#include "os_stage.h"
#include "lang.h"
#if DAYLIGHT_STAGE >= 4
#include "device_journeys.h"
#include "browser.h"
#include "voice_shortcut_app.h"
#include "library.h"
#include "ui.h"
#include "calculator_page.h"
#include "ble_service.h"
#include "wifi_service.h"
#include "network_tools.h"
#include "network_tools_io.h"
#include "touch_input.h"
#include "board.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

typedef struct { const char *control, *result; } step_t;
typedef struct {
    unsigned id;
    step_t steps[9];
} journey_t;

/* The converter's source button is named after whichever unit was last saved. */
static const char SOURCE_UNIT[]="source unit";
static const char PAIRED_DEVICES[]="paired device count";
/* The six original apps additionally exercise their specific controls together
   in ui_check_core. These foreground checks leave user documents untouched. */
static const journey_t journeys[]={
    {3,{{"Search apps","Find app"},{"Cancel","Favorites"}}},
    {5,{{"Power history","Live"},{"Live","Power history"}}},
    {6,{{"PSRAM","Internal RAM"},{"Internal RAM","PSRAM"}}},
    {14,{{"Splits","Totals"},{"Totals","Splits"}}},
    {15,{{"Edit timer","5 min"},{"5 min","00:05:00"},{"Cancel","Edit timer"}}},
    {21,{{"Internal","Find"},{"Find","Filter"},{"Cancel","Menu"}}},
    {22,{{"Browse","Find"},{"Up","CARD ONLINE"},{"SD Trash","SD / Trash"},{"Up","CARD ONLINE"}}},
    {23,{{"Pocket Counter","org.example.counter"},{NULL,"SHA-256   5294c7434f777f14..."},{"Details","SHA-256"},{"Back","Run once"},{"Run once","Count"},{"Count","1"},{"Close app","Reopen last app"},{"Reopen last app","Run once"}}},
    {24,{{"Quick note","Edit draft"},{"Cancel","Quick note"}}},
    {27,{{"Open file","Choose a file"},{"Cancel","Check a file"}}},
    {30,{{"Open file","Choose a file"},{"Cancel","Open file"}}},
    {31,{{"Find task","Find"},{"Cancel","New"},{"New","Today"},{"Today","No date"},{"No date","Due YYYY-MM-DD: -"}}},
    {32,{{"Choose kit","All kits"},{"All kits","New"},{"To pack","All items"},{"All items","To pack"}}},
    {33,{{"Category","All categories"},{"All categories","New"},{"Totals","Back"},{"Back","New"}}},
    {41,{{"History","Recent results"},{"Done","="}}},
    {42,{{SOURCE_UNIT,"From unit"},{"Cancel","Swap"}}},
    {52,{{"Browse","Internal"},{"Cancel","Browse"}}},
    {53,{{"Step 5","+1 BPM"},{"Step 1","+5 BPM"}}},
    {VOICE_SHORTCUT_APP_ID,{{"Focus Timer","Hold to talk"},{"Cancel","Daily Alarm"}}},
    {58,{{"Browse","Internal"},{"Cancel","Browse"}}},
    {59,{{"Fill","Tap an area to fill"},{"Fill","Draw on the grid"}}},
    {71,{{"Add hidden network","Enter passphrase"},{"Enter passphrase","Show"},{"Show","Hide"},{"Hide","Show"},{"Cancel","Enter passphrase"}}},
    {72,{{"Link details","Local link details"},{"Back","Link details"}}},
    {73,{{"Turn Bluetooth on",PAIRED_DEVICES},{PAIRED_DEVICES,"Paired devices"},{"Back","Turn Bluetooth off"}}},
    {BROWSER_APP_ID,{{"Bookmarks","Back"},{"Back","Search or address"}}},
    {76,{{"Pick file","Internal"},{"Cancel","Private hotspot"}}},
    {80,{{"Presets","UTC+05:00"},{"Back","Presets"}}},
};
/* These paths inspect the current configuration; they never join, forget, or
   disconnect a network. The radio-off Bluetooth menu has no read-only subpage
   while Wi-Fi owns the radio, so check the warning and leave through Back. */
static const step_t saved_networks[]={{"Saved networks","Back"},{"Back","IP and DNS"},{"IP and DNS","Back"},{"Back","Saved networks"},{0}};
static const step_t bluetooth_with_wifi[]={{NULL,"Turn Wi-Fi off"},{"<","Library"},{0}};
static const step_t bluetooth_running[]={{PAIRED_DEVICES,"Paired devices"},{"Back","Turn Bluetooth off"},{0}};
static const step_t transfer_with_wifi[]={{"Wi-Fi Manager","Done"},{"Done","Private hotspot"},{0}};
static const step_t transfer_on_hotspot[]={{"Pick file","Internal"},{"Cancel","Send to phone"},{0}};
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
            if(label==PAIRED_DEVICES){
                for(unsigned i=0;!obj && i<=BLE_BOND_MAX;i++){
                    char count[64];
                    snprintf(count,sizeof(count),tr("Paired devices / %u"),i);
                    obj=label_named(lv_screen_active(),count);
                }
            }
            bool found=obj!=NULL;
            if(tap && found){
                while(obj && !lv_obj_has_flag(obj,LV_OBJ_FLAG_CLICKABLE))obj=lv_obj_get_parent(obj);
                found=obj && !lv_obj_has_state(obj,LV_STATE_DISABLED);
                if(found){
                    lv_obj_scroll_to_view_recursive(obj,LV_ANIM_OFF);
                    lv_obj_update_layout(lv_screen_active());
                    lv_area_t bounds;lv_obj_get_coords(obj,&bounds);
                    lv_point_t at={(bounds.x1+bounds.x2)/2,(bounds.y1+bounds.y2)/2};
                    lv_indev_t *input=lv_indev_get_next(NULL);
                    while(input && lv_indev_get_type(input)!=LV_INDEV_TYPE_POINTER)input=lv_indev_get_next(input);
                    found=lv_indev_search_obj(lv_screen_active(),&at)==obj &&
                          !lv_indev_search_obj(lv_layer_top(),&at) && ui_check_pointer_stroke(input,at,at);
                }
            }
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
    transfer_result_t transfer; transfer_read(&transfer);
    phone_view_t phone; net_phone_read(&phone);
    if(transfer.working || transfer.active || (phone.phase>=PHONE_STARTING && phone.phase<=PHONE_CLEANUP)){
        snprintf(summary,capacity,"Finish the file transfer before running UI checks");return false;
    }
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
        const step_t *steps=j->steps;
        bool power_down=false;
        if(j->id==71 || j->id==73 || j->id==76){
            wf_state_t wifi;int8_t signal;wf_glance(&wifi,&signal);
            if(j->id==71 && wifi!=WF_OFF && wifi!=WF_IDLE)steps=saved_networks;
            if(j->id==73){
                if(dl_ble_glance()!=DL_BLE_OFF)steps=bluetooth_running;
                else if(dl_radio_owner() & DL_RADIO_WIFI)steps=bluetooth_with_wifi;
                else power_down=true;
            }
            if(j->id==76 && wifi!=WF_OFF && wifi!=WF_IDLE)
                steps=wifi==WF_AP?transfer_on_hotspot:transfer_with_wifi;
        }
        for(unsigned k=0;!miss && k<sizeof(j->steps)/sizeof(j->steps[0]) && steps[k].result;k++){
            const char *control=steps[k].control;
            if(control==SOURCE_UNIT)control=calculator_page_source_unit();
            if(control && (!*control || !step(control,true)))miss=steps[k].control;
            else if(!step(steps[k].result,false))miss=steps[k].result;
        }
        if(power_down && dl_ble_glance()!=DL_BLE_OFF){
            /* Restore only the radio started by this check, even if a UI assertion failed. */
            if(miss)open_program(73);
            if(!step("Turn Bluetooth off",true) || !step("Turn Bluetooth on",false))miss="Bluetooth cleanup";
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
