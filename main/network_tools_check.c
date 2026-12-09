#include "network_tools.h"
#include "lang.h"
#include "events.h"
#include <stdio.h>
#ifdef ESP_PLATFORM
#include "network_tools_io.h"
#include "wifi_service.h"
#include "files_app.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include <fcntl.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    uint8_t *data;
    size_t used, capacity;
    char sum[9];
    bool overflow;
} response_t;
static esp_err_t receive_http(esp_http_client_event_t *event)
{
    response_t *r = event->user_data;
    if (event->event_id == HTTP_EVENT_ON_HEADER && event->header_key &&
        !strcasecmp(event->header_key, "X-CRC32"))
        snprintf(r->sum, sizeof(r->sum), "%s", event->header_value);
    if (event->event_id == HTTP_EVENT_ON_DATA && r->data) {
        if (event->data_len < 0 || (size_t)event->data_len > r->capacity - r->used) {
            r->overflow = true;
            return ESP_FAIL;
        }
        memcpy(r->data + r->used, event->data, (size_t)event->data_len);
        r->used += (size_t)event->data_len;
    }
    return ESP_OK;
}
static int request_local(const char *url, const char *code, const uint8_t *put, int n,
                         const char *sum, response_t *response)
{
    esp_http_client_config_t cfg = {.url = url,
                                    .method = put ? HTTP_METHOD_PUT : HTTP_METHOD_GET,
                                    .timeout_ms = 3000,
                                    .disable_auto_redirect = true,
                                    .event_handler = receive_http,
                                    .user_data = response,
                                    .buffer_size = 512,
                                    .buffer_size_tx = 512};
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client)
        return -1;
    esp_err_t err = esp_http_client_set_header(client, "X-Daylight-Code", code);
    if (err == ESP_OK && put)
        err = esp_http_client_set_header(client, "X-CRC32", sum);
    if (err == ESP_OK && put)
        err = esp_http_client_set_post_field(client, (const char *)put, n);
    if (err == ESP_OK)
        err = esp_http_client_perform(client);
    int result =
        err == ESP_OK && !response->overflow ? esp_http_client_get_status_code(client) : -1;
    esp_http_client_cleanup(client);
    return result;
}
static bool wait_radio(wf_state_t expected, char ip[16])
{
    wf_view_t state;
    bool ok = false;
    for (unsigned i = 0; i < 75; i++) {
        wf_read(&state);
        if (state.state == expected && (expected != WF_AP || state.ip[0])) {
            snprintf(ip, 16, "%s", state.ip);
            ok = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    wf_wipe(&state, sizeof(state));
    return ok;
}
static bool wait_server(bool up, transfer_result_t *view)
{
    for (unsigned i = 0; i < 65; i++) {
        transfer_read(view);
        if (up ? view->active : !view->working)
            return true;
        if (up && !view->working)
            return false;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}
static void update_low(uint32_t *low, uint32_t sample)
{
    if (sample && (!*low || sample < *low))
        *low = sample;
}
bool network_tools_devicecheck(char *out, size_t cap)
{
    enum { BYTES = 1537 };
    const char *why = "busy", *root = NULL;
    char startup_detail[68]="";
    char folder[16] = "", relative[FILES_PATH] = "", absolute[272] = "", payload[272] = "";
    char ip[16], url[64], sum[9], retired[9] = {0}, wrong[9];
    bool lease = false, fixture = false, started = false, owned = false, ok = false, clean = true,
         off = false;
    unsigned stage = 0;
    uint32_t min_heap = 0, min_dma = 0, min_stack = 0;
    transfer_result_t server;
    transfer_read(&server);
    uint8_t *buf = malloc(2 * BYTES);
    if (!buf) {
        snprintf(out, cap, "local_ap=0 reason=memory");
        return false;
    }
    if (server.working || !wf_check_claim())
        goto done;
    lease = true;
    why = "internal fixture";
    if (!files_access_begin(0, 0, &root))
        goto done;
    for (unsigned i = 0; i < 6 && !fixture; i++) {
        snprintf(folder, sizeof(folder), "N%07lX", (unsigned long)(esp_random() & 0xfffffff));
        if (!files_resolve(root, folder, absolute) ||
            !files_join(relative, sizeof(relative), folder, "CHECK.BIN"))
            break;
        if (mkdir(absolute, 0700) == 0)
            fixture = true;
        else if (errno != EEXIST)
            break;
    }
    if (fixture && !files_resolve(root, relative, payload))
        why = "invalid fixture";
    files_access_end(0);
    if (!fixture || !payload[0])
        goto done;
    why = "AP start";
    if (!wf_check_radio(true))
        goto done;
    owned = true;
    if (!wait_radio(WF_AP, ip))
        goto done;
    stage = 1;
    snprintf(url, sizeof(url), "http://%s:8080/file", ip);
    uint32_t crc = ~0u;
    for (unsigned i = 0; i < BYTES; i++) {
        buf[i] = (uint8_t)(i * 29u + 17u);
        crc ^= buf[i];
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    snprintf(sum, sizeof(sum), "%08lx", (unsigned long)(crc ^ ~0u));
    why = "receive session";
    if (!transfer_start(true, 0, 0, relative)) {
        transfer_read(&server);snprintf(startup_detail,sizeof(startup_detail),"%.67s",server.status);
        goto done;
    }
    started = true;
    if (!wait_server(true, &server)) {
        snprintf(startup_detail,sizeof(startup_detail),"%.67s",server.status);
        goto done;
    }
    strcpy(retired, server.code);
    strcpy(wrong, server.code);
    wrong[0] = wrong[0] == '9' ? '0' : (char)(wrong[0] + 1);
    response_t response = {0};
    why = "invalid key accepted or no local route";
    if (request_local(url, wrong, buf, BYTES, sum, &response) != 403)
        goto done;
    stage = 2;
    why = "upload";
    if (request_local(url, server.code, buf, BYTES, sum, &response) != 200)
        goto done;
    stage = 3;
    why = "no overwrite";
    if (request_local(url, server.code, buf, BYTES, sum, &response) != 400)
        goto done;
    transfer_read(&server);
    update_low(&min_heap, server.internal_free);
    update_low(&min_dma, server.dma_block);
    update_low(&min_stack, server.http_stack);
    transfer_end();
    why = "receive shutdown";
    if (!wait_server(false, &server))
        goto done;
    started = false;
    why = "file readback";
    if (!files_access_begin(0, 0, &root))
        goto done;
    FILE *file = fopen(payload, "rb");
    bool exact = file && fread(buf + BYTES, 1, BYTES, file) == BYTES && fgetc(file) == EOF &&
                 !ferror(file) && !memcmp(buf, buf + BYTES, BYTES);
    if (file)
        fclose(file);
    files_access_end(0);
    if (!exact)
        goto done;
    stage = 4;
    why = "send session";
    if (!transfer_start(false, 0, 0, relative))
        goto done;
    started = true;
    if (!wait_server(true, &server)) {
        snprintf(startup_detail,sizeof(startup_detail),"%.67s",server.status);
        goto done;
    }
    why = "retired key";
    if (request_local(url, retired, NULL, 0, NULL, &response) != 403)
        goto done;
    stage = 5;
    why = "download";
    memset(buf + BYTES, 0, BYTES);
    response = (response_t){.data = buf + BYTES, .capacity = BYTES};
    if (request_local(url, server.code, NULL, 0, NULL, &response) != 200 ||
        response.used != BYTES || strcmp(sum, response.sum) || memcmp(buf, buf + BYTES, BYTES))
        goto done;
    stage = 6;
    ok = true;
    why = "ok";
done:
    update_low(&min_heap,heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
    update_low(&min_dma,heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA));
    if (started) {
        transfer_read(&server);
        update_low(&min_heap, server.internal_free);
        update_low(&min_dma, server.dma_block);
        update_low(&min_stack, server.http_stack);
        transfer_end();
        clean = wait_server(false, &server);
    }
    if (owned) {
        if (!wf_check_radio(false) || !wait_radio(WF_OFF, ip))
            clean = false;
        else
            off = true;
    }
    if (fixture) {
        if (files_access_begin(0, 0, &root)) {
            if (payload[0] && unlink(payload) != 0 && errno != ENOENT)
                clean = false;
            if (rmdir(absolute) != 0)
                clean = false;
            files_access_end(0);
        } else
            clean = false;
    }
    if (lease)
        wf_check_release();
    wf_wipe(&server, sizeof(server));
    wf_wipe(retired, sizeof(retired));
    wf_wipe(wrong, sizeof(wrong));
    free(buf);
    snprintf(out, cap,
             "local_ap=%u/6 reason=%s cleanup=%u off=%u internal=%lu dma_block=%lu http_stack=%lu",
             stage, startup_detail[0]?startup_detail:why, clean, off, (unsigned long)min_heap, (unsigned long)min_dma,
             (unsigned long)min_stack);
    return ok && clean && off;
}
static portMUX_TYPE phone_guard=portMUX_INITIALIZER_UNLOCKED;
static phone_view_t phone;
static bool phone_cancel;

void net_phone_read(phone_view_t *v)
{
    portENTER_CRITICAL(&phone_guard);*v=phone;portEXIT_CRITICAL(&phone_guard);
}
static void phone_phase(phone_phase_t phase,const char *detail)
{
    portENTER_CRITICAL(&phone_guard);
    phone.phase=phase;
    snprintf(phone.detail,sizeof(phone.detail),"%s",detail);
    portEXIT_CRITICAL(&phone_guard);
    events_post(EVENT_NETWORK);
}
void net_phone_end(void)
{
    portENTER_CRITICAL(&phone_guard);phone_cancel=true;portEXIT_CRITICAL(&phone_guard);
}
static bool canceled(void)
{
    portENTER_CRITICAL(&phone_guard);bool stop=phone_cancel;portEXIT_CRITICAL(&phone_guard);
    return stop;
}
void net_phone_status(char *out,size_t cap)
{
    const char *const names[]={"idle","starting","download","upload","cleanup","passed","failed"};
    phone_view_t v;net_phone_read(&v);
    snprintf(out,cap,"phone=%s joined=%d page=%d %s",names[v.phase],v.joined,v.page_opened,v.detail);
}
static bool phone_associated(void)
{
    wifi_sta_list_t stations = {0};
    return esp_wifi_ap_get_sta_list(&stations) == ESP_OK && stations.num > 0;
}
static bool await_peer(bool receive,const char *folder,uint32_t session,uint32_t crc,char *why,size_t n)
{
    transfer_result_t x;
    if(canceled()){snprintf(why,n,"%s",N_("Canceled"));return false;}
    if(!transfer_phone_start(receive,folder,session) || !wait_server(true,&x)){
        transfer_read(&x);
        snprintf(why,n,"%.60s",x.status[0]?x.status:N_("Could not start file session"));return false;
    }
    phone_phase(receive?PHONE_UPLOAD:PHONE_DOWNLOAD,receive?N_("Waiting for the phone to return the file"):N_("Join test Wi-Fi and open the address"));
    int64_t end=esp_timer_get_time()+(PHONE_PHASE_SECONDS+2)*1000000LL;
    int64_t next_probe=0;
    bool ok=false;
    for(;;){
        transfer_read(&x);
        if(canceled()){snprintf(why,n,"%s",N_("Canceled"));break;}
        int64_t now=esp_timer_get_time();
        if (now >= next_probe || x.completed) {
            bool joined = phone_associated();
            portENTER_CRITICAL(&phone_guard);
            phone.joined |= joined;
            phone.page_opened |= x.page_opened;
            portEXIT_CRITICAL(&phone_guard);
            events_post(EVENT_NETWORK);
            next_probe = now + 1000000;
            if (x.completed && x.remote_peer && joined && x.bytes == PHONE_TEST_BYTES && x.crc == crc)
                ok = true;
        }
        if(x.completed){
            if (!ok) snprintf(why,n,"%s",N_("Peer or file contents differ from the test fixture"));
            break;
        }
        if(!x.active || esp_timer_get_time()>=end){snprintf(why,n,"%s",N_("Session expired or interrupted"));break;}
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    transfer_end();
    if(!wait_server(false,&x)){snprintf(why,n,"%s",N_("Server shutdown timed out"));return false;}
    return ok;
}
static void phone_task(void *unused)
{
    (void)unused;
    bool made=false,wrote=false,opened=false,ok=false,clean=true;
    char why[128]=N_("Could not prepare a test file"),ip[16];
    char folder[16]="",dir[272]="",outgoing[FILES_PATH]="",incoming[FILES_PATH]="";
    char sent[272]="",returned[272]="";
    const char *root;
    uint32_t crc=~0u;
    uint8_t *buf=malloc(2*PHONE_TEST_BYTES);
    if(!buf || !files_access_begin(0,0,&root)) goto done;
    for(unsigned i=0;i<8;i++){
        snprintf(folder,sizeof(folder),"P%07lX",(unsigned long)(esp_random()&0x0fffffff));
        if(!files_resolve(root,folder,dir))break;
        if(!mkdir(dir,0700)){made=true;break;}
        if(errno!=EEXIST)break;
    }
    if(made && files_join(outgoing,sizeof(outgoing),folder,"DAYLIGHT.BIN") &&
       files_join(incoming,sizeof(incoming),folder,"RETURN.BIN") && files_resolve(root,outgoing,sent) &&
       files_resolve(root,incoming,returned)){
        int fd=open(sent,O_CREAT|O_EXCL|O_WRONLY,0600);
        if(fd>=0){
            wrote=true;
            for(unsigned i=0;i<PHONE_TEST_BYTES;i++){
                buf[i]=(uint8_t)(i*29u+17u);
                crc^=buf[i];for(unsigned b=0;b<8;b++)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1u)));
            }
            crc^=~0u;
            ok=write(fd,buf,PHONE_TEST_BYTES)==PHONE_TEST_BYTES && fsync(fd)==0;
            if(close(fd))ok=false;
        }
    }
    files_access_end(0);
    if(!ok)goto done;
    ok=false;
    if(canceled()){snprintf(why,sizeof(why),"%s",N_("Canceled"));goto done;}
    snprintf(why,sizeof(why),"%s",N_("Could not start the test hotspot"));
    if(!wf_check_phone_ap())goto done;
    opened=true;
    if(!wait_radio(WF_AP,ip))goto done;
    uint32_t session = esp_random();
    if(!await_peer(false,folder,session,crc,why,sizeof(why)) ||
       !await_peer(true,folder,session,crc,why,sizeof(why)))goto done;
    snprintf(why,sizeof(why),"%s",N_("Returned file differs"));
    if(files_access_begin(0,0,&root)){
        FILE *fp=fopen(returned,"rb");
        ok=fp && fread(buf+PHONE_TEST_BYTES,1,PHONE_TEST_BYTES,fp)==PHONE_TEST_BYTES && fgetc(fp)==EOF && !ferror(fp) &&
            !memcmp(buf,buf+PHONE_TEST_BYTES,PHONE_TEST_BYTES);
        if(fp)fclose(fp);
        files_access_end(0);
    }
done:
    phone_phase(PHONE_CLEANUP,N_("Stopping hotspot and removing the test files"));
    transfer_end();
    transfer_result_t snapshot;
    clean=wait_server(false,&snapshot);
    if(opened && (!wf_check_radio(false) || !wait_radio(WF_OFF,ip)))clean=false;
    if(made){
        if(files_access_begin(0,0,&root)){
            if(wrote && unlink(sent)!=0)clean=false;
            if(returned[0] && unlink(returned)!=0 && errno!=ENOENT)clean=false;
            if(rmdir(dir)!=0)clean=false;
            files_access_end(0);
        } else clean=false;
    }
    free(buf);wf_check_release();
    if(!clean)snprintf(why,sizeof(why),"%s",N_("Test folder or radio cleanup incomplete"));
    else if(ok)snprintf(why,sizeof(why),tr("1537 bytes both ways / CRC %08lx / cleanup OK"),(unsigned long)crc);
    phone_phase(ok&&clean?PHONE_PASSED:PHONE_FAILED,why);
    vTaskDelete(NULL);
}
bool net_phone_begin(char *out,size_t cap)
{
    transfer_result_t transfer;transfer_read(&transfer);
    if(transfer.working || !wf_check_claim()){
        snprintf(out,cap,"%s",N_("Turn the radio off and finish the running transfer."));return false;
    }
    portENTER_CRITICAL(&phone_guard);
    bool available=phone.phase==PHONE_IDLE || phone.phase==PHONE_PASSED || phone.phase==PHONE_FAILED;
    if(available){
        phone.phase=PHONE_STARTING;phone.serial++;
        phone.joined=phone.page_opened=false;
        snprintf(phone.detail,sizeof(phone.detail),"%s",N_("Preparing the file and private hotspot"));
        phone_cancel=false;
    }
    portEXIT_CRITICAL(&phone_guard);
    events_post(EVENT_NETWORK);
    if(!available){wf_check_release();snprintf(out,cap,"%s",N_("Phone check already running"));return false;}
    if(xTaskCreate(phone_task,"phone-check",6656,NULL,4,NULL)!=pdPASS){
        wf_check_release();phone_phase(PHONE_FAILED,N_("Test worker memory unavailable"));return false;
    }
    net_phone_status(out,cap);return true;
}
#else
void net_phone_read(phone_view_t *v){*v=(phone_view_t){0};}
void net_phone_end(void){}
void net_phone_status(char *out,size_t cap){snprintf(out,cap,"phone=idle");}
bool net_phone_begin(char *out,size_t cap){snprintf(out,cap,"%s",N_("Requires CoreS3"));return false;}
bool network_tools_devicecheck(char *out, size_t cap)
{
    snprintf(out, cap, "Requires CoreS3 Wi-Fi and internal storage");
    return false;
}
#endif
