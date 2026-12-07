#include "guest_app.h"
#include <stdio.h>
#include "file_tools_ui.h"

static bool pinned;
void guest_service_init(void) {}
void guest_app_open(lv_obj_t *parent)
{
    ft_canvas(parent);
    ft_text(parent,10,42,296,pinned?"Open this shortcut with its SD card on the CoreS3.":
            "SD packages run on the CoreS3. The desktop simulator has no card or guest runtime.",true);
    pinned=false;
}
bool guest_app_back(void){return false;}
void guest_app_close(void) {}
bool guest_app_selftest(char *out,size_t cap)
{
    if(cap)snprintf(out,cap,"Guest execution requires the CoreS3 runtime");
    return false;
}
bool guest_install_example(char *out,size_t cap){return guest_app_selftest(out,cap);}
size_t guest_search(const char *query,char titles[][49],char ids[][64],size_t limit)
{
    (void)query;(void)titles;(void)ids;(void)limit;return 0;
}
void guest_select_on_open(const char *id){(void)id;}
void guest_select_pinned(const char *id,const char *hash){pinned=id && *id && hash && *hash;}
bool guest_check_pinned(const char *id,char *out,size_t cap){(void)id;return guest_app_selftest(out,cap);}

#include "apps.h"
static bool guest_serves(unsigned id) { return id == 23; }
static void guest_host_open(unsigned id, lv_obj_t *content, void (*launch)(uint8_t))
{
    (void)id; (void)launch;
    guest_app_open(content);
}
const app_host_t guest_host = {guest_serves, guest_host_open, guest_app_close, guest_app_back};
