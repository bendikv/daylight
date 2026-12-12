#include "network_tools_io.h"
#include "lang.h"
#include "events.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define TRANSFER_LIMIT (4U * 1024U * 1024U)
static uint32_t checksum(uint32_t crc, const unsigned char *p, size_t n)
{
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc;
}
bool transfer_selftest(void)
{
    char path[FILES_PATH];
    return (checksum(~0u, (const unsigned char *)"123456789", 9) ^ ~0u) == 0xcbf43926u &&
           !files_join(path, sizeof(path), "", "../x") &&
           files_join(path, sizeof(path), "folder", "data.bin") && !strcmp(path, "folder/data.bin");
}
#ifdef ESP_PLATFORM
#include "esp_http_server.h"
#include "phone_test_page.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "wifi_service.h"
#include "files_app.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "lwip/sockets.h"
#include <fcntl.h>
#include <stdlib.h>
static portMUX_TYPE guard = portMUX_INITIALIZER_UNLOCKED;
static struct {
    transfer_result_t ui;
    unsigned volume, attempts;
    uint32_t generation;
    char path[FILES_PATH];
    int64_t until;
    bool canceled, phone_test;
    uint32_t phone_session;
} host;
static void say(const char *s)
{
    portENTER_CRITICAL(&guard);
    snprintf(host.ui.status, sizeof(host.ui.status), "%s", s);
    ++host.ui.revision;
    portEXIT_CRITICAL(&guard);
    events_post(EVENT_NETWORK);
}
/* IDF's HTTP server listens on a dual-stack socket when IPv6 is enabled.
   A TCP connection to our literal AP IPv4 then has an IPv4-mapped IPv6 name. */
static bool socket_ipv4(int fd,bool peer,uint32_t *address)
{
    struct sockaddr_storage endpoint={0};
    socklen_t n=sizeof(endpoint);
    struct sockaddr *sa=(struct sockaddr *)&endpoint;
    int rc=peer?lwip_getpeername(fd,sa,&n):lwip_getsockname(fd,sa,&n);
    if(rc!=0) return false;
    if(sa->sa_family==AF_INET && n>=sizeof(struct sockaddr_in)) {
        *address=((struct sockaddr_in *)&endpoint)->sin_addr.s_addr;
        return true;
    }
#if LWIP_IPV6
    if(sa->sa_family==AF_INET6 && n>=sizeof(struct sockaddr_in6)) {
        const uint8_t *raw=((struct sockaddr_in6 *)&endpoint)->sin6_addr.s6_addr;
        static const uint8_t mapped[12]={0,0,0,0,0,0,0,0,0,0,255,255};
        if(memcmp(raw,mapped,sizeof(mapped))==0) {memcpy(address,raw+12,4);return true;}
    }
#endif
    return false;
}
static void receipt(httpd_req_t *r,const char *action, size_t bytes, uint32_t crc)
{
    uint32_t peer,local;
    const int fd=httpd_req_to_sockfd(r);
    bool remote=socket_ipv4(fd,true,&peer) && socket_ipv4(fd,false,&local) &&
        peer!=local && (ntohl(peer)>>24)!=127;
    portENTER_CRITICAL(&guard);
    host.ui.completed=true;
    host.ui.bytes=bytes;
    host.ui.crc=crc;
    host.ui.remote_peer=remote;
    portEXIT_CRITICAL(&guard);
    char status[128];
    snprintf(status,sizeof(status),tr("%s %lu bytes / CRC %08lx"),tr(action),(unsigned long)bytes,(unsigned long)crc);
    say(status);
}
static void measure_handler(void)
{
    uint32_t internal = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint32_t dma = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    uint32_t stack = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    portENTER_CRITICAL(&guard);
    if (!host.ui.internal_free || host.ui.internal_free > internal)
        host.ui.internal_free = internal;
    if (!host.ui.dma_block || host.ui.dma_block > dma)
        host.ui.dma_block = dma;
    if (!host.ui.http_stack || host.ui.http_stack > stack)
        host.ui.http_stack = stack;
    portEXIT_CRITICAL(&guard);
}
static bool live(void)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&guard);
    bool ok = !host.canceled && host.ui.active && now < host.until;
    portEXIT_CRITICAL(&guard);
    return ok;
}
void transfer_read(transfer_result_t *out)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&guard);
    *out = host.ui;
    out->left =
        out->active && host.until > now ? (unsigned)((host.until - now + 999999) / 1000000) : 0;
    portEXIT_CRITICAL(&guard);
}
void transfer_end(void)
{
    portENTER_CRITICAL(&guard);
    host.canceled = true;
    host.ui.active = false;
    memset(host.ui.code, 0, sizeof(host.ui.code));
    ++host.ui.revision;
    portEXIT_CRITICAL(&guard);
    events_post(EVENT_NETWORK);
}
static bool local_request(httpd_req_t *req)
{
    if (!live())
        return false;
    wf_view_t wifi;
    wf_read(&wifi);
    uint32_t addr=0;
    bool ok=wifi.state==WF_AP && socket_ipv4(httpd_req_to_sockfd(req),false,&addr) && addr==ipaddr_addr(wifi.ip);
    wf_wipe(&wifi, sizeof(wifi));
    return ok;
}
static bool authorized(httpd_req_t *req)
{
    if (!local_request(req))
        return false;
    char value[10] = {0};
    if (httpd_req_get_hdr_value_str(req, "X-Daylight-Code", value, sizeof(value)) != ESP_OK)
        return false;
    portENTER_CRITICAL(&guard);
    unsigned diff = 0;
    for (unsigned i = 0; i < 8; ++i)
        diff |= (unsigned)(value[i] ^ host.ui.code[i]);
    bool ok = diff == 0 && value[8] == 0;
    if (!ok && ++host.attempts >= 5) {
        host.canceled = true;
        host.ui.active = false;
        memset(host.ui.code, 0, 9);
    }
    portEXIT_CRITICAL(&guard);
    return ok;
}
static const char page_header[] =
    "<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Daylight file transfer</title><style>"
    ":root{color-scheme:dark}*{box-sizing:border-box}body{margin:7vh auto;max-width:29rem;padding:1rem;"
    "background:#060810;color:#fcffff;font:17px system-ui}h1{font:700 1.8rem monospace;color:white}"
    "input,button{display:block;font:inherit;margin:.5rem 0 1.2rem;padding:.65rem;width:100%;min-height:44px}"
    "input{background:#111931;color:white;border:1px solid #5574a8}#k{font:1.35rem monospace;letter-spacing:.25em}"
    "button{background:#2848f5;color:white;border:0}button:disabled{opacity:.55}#m{color:#ffeb58;overflow-wrap:anywhere}"
    "</style><main><h1>Daylight file transfer</h1><label>Pairing code from the CoreS3"
    "<input id=k inputmode=numeric autocomplete=off maxlength=8 pattern='[0-9]{8}'></label>";
static const char page_script[] =
    "<p id=m role=status aria-live=polite></p></main><script>"
    "const el=id=>document.getElementById(id),btn=el('u')||el('d'),status=s=>el('m').textContent=s;"
    "function crc(a){let c=0xffffffff;for(const b of a){c^=b;for(let i=0;i<8;i++)c=(c>>>1)^((c&1)?0xedb88320:0)}"
    "return ((c^0xffffffff)>>>0).toString(16).padStart(8,'0')}"
    "btn.onclick=async()=>{const key=el('k').value.trim();if(!/^[0-9]{8}$/.test(key)){"
    "status('Enter the eight digits on the device.');el('k').focus();return}btn.disabled=true;"
    "try{const headers={'X-Daylight-Code':key};let bytes,sum,action;"
    "if(el('f')){const f=el('f').files[0];if(!f||f.size>4194304)throw Error('Choose a file up to 4 MiB.');"
    "const a=new Uint8Array(await f.arrayBuffer());bytes=a.length;sum=crc(a);headers['X-CRC32']=sum;"
    "status('Sending '+f.name+'...');const r=await fetch('/file',{method:'PUT',headers,body:a});"
    "if(!r.ok)throw Error(await r.text());action='Saved and verified on CoreS3'}else{status('Receiving file...');"
    "const r=await fetch('/file',{headers});if(!r.ok)throw Error(await r.text());const b=await r.blob();"
    "sum=crc(new Uint8Array(await b.arrayBuffer()));if(sum!==r.headers.get('X-CRC32'))throw Error('Checksum mismatch');"
    "bytes=b.size;const a=document.createElement('a');a.href=URL.createObjectURL(b);"
    "a.download=r.headers.get('X-File-Name')||'daylight.bin';a.click();setTimeout(()=>URL.revokeObjectURL(a.href),2000);"
    "action='Download verified'}status(action+' / '+bytes+' bytes / CRC '+sum)}"
    "catch(e){status(e.message)}finally{btn.disabled=false}};</script></html>";
static esp_err_t landing(httpd_req_t *r)
{
    if (!local_request(r))
        return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, tr("Session closed"));
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "Referrer-Policy", "no-referrer");
    if (host.phone_test) {
        char purpose[8] = "";
        if (httpd_req_get_hdr_value_str(r, "X-Daylight-Test", purpose, sizeof(purpose)) == ESP_OK &&
            strcmp(purpose, "ready") == 0) {
            transfer_result_t session;
            transfer_read(&session);
            char info[88];
            snprintf(info, sizeof(info),
                     "{\"phase\":\"%s\",\"code\":\"%s\",\"session\":\"%08lx\"}",
                     session.receive ? "upload" : "download", session.code,
                     (unsigned long)host.phone_session);
            httpd_resp_set_type(r, "application/json");
            return httpd_resp_sendstr(r, info);
        }
        portENTER_CRITICAL(&guard);
        host.ui.page_opened = true;
        portEXIT_CRITICAL(&guard);
        httpd_resp_set_type(r, "text/html; charset=utf-8");
        esp_err_t err = httpd_resp_sendstr_chunk(r, phone_test_header);
        if (err == ESP_OK)
            err = httpd_resp_sendstr_chunk(r, phone_test_script);
        if (err == ESP_OK)
            err = httpd_resp_send_chunk(r, NULL, 0);
        return err;
    }
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    const char *form=host.ui.receive
        ? "<label>File to send (up to 4 MiB)<input id=f type=file></label><button id=u>Send to CoreS3</button>"
        : "<button id=d>Download from CoreS3</button>";
    esp_err_t err=httpd_resp_sendstr_chunk(r,page_header);
    if(err==ESP_OK) err=httpd_resp_sendstr_chunk(r,form);
    if(err==ESP_OK) err=httpd_resp_sendstr_chunk(r,page_script);
    if(err==ESP_OK) err=httpd_resp_send_chunk(r,NULL,0);
    return err;
}
static bool file_crc(FILE *file, uint32_t *crc, size_t *size)
{
    unsigned char buf[768];
    size_t n;
    *crc = ~0u;
    *size = 0;
    while ((n = fread(buf, 1, sizeof(buf), file)) > 0) {
        if (!live() || *size + n > TRANSFER_LIMIT)
            return false;
        *size += n;
        *crc = checksum(*crc, buf, n);
    }
    *crc ^= ~0u;
    return !ferror(file);
}
static esp_err_t download(httpd_req_t *r, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, tr("Selected file unavailable"));
    uint32_t crc;
    size_t size;
    char value[16], filename[96];
    if (!file_crc(f, &crc, &size) || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, tr("File exceeds limit or changed"));
    }
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    size_t len = 0;
    for (; name[len] && len < sizeof(filename) - 1; len++) {
        char c = name[len];
        filename[len] = c >= 32 && c <= 126 ? c : '_';
    }
    filename[len] = 0;
    snprintf(value, sizeof(value), "%08lx", (unsigned long)crc);
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    httpd_resp_set_hdr(r, "X-CRC32", value);
    httpd_resp_set_hdr(r, "X-File-Name", filename);
    httpd_resp_set_type(r, "application/octet-stream");
    unsigned char buf[768];
    size_t n, total = 0;
    esp_err_t err = ESP_OK;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (!live() || (err = httpd_resp_send_chunk(r, (const char *)buf, n)) != ESP_OK) {
            err = ESP_FAIL;
            break;
        }
        total += n;
    }
    if (total != size || ferror(f))
        err = ESP_FAIL;
    fclose(f);
    if (err == ESP_OK)
        err = httpd_resp_send_chunk(r, NULL, 0);
    if (err == ESP_OK)
        receipt(r,N_("Sent"),size,crc);
    return err;
}
static bool crc_header(const char *s, uint32_t *v)
{
    if (strlen(s) != 8)
        return false;
    *v = 0;
    for (int i = 0; i < 8; i++) {
        unsigned char c = s[i];
        unsigned n = c >= '0' && c <= '9'   ? c - '0'
                     : c >= 'a' && c <= 'f' ? c - 'a' + 10
                     : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                            : 16;
        if (n > 15)
            return false;
        *v = (*v << 4) | n;
    }
    return true;
}
static esp_err_t upload(httpd_req_t *r, const char *path)
{
    char sum[10], tmp[272];
    uint32_t expected;
    if ((host.phone_test && r->content_len != PHONE_TEST_BYTES) || r->content_len > TRANSFER_LIMIT ||
        httpd_req_get_hdr_value_str(r, "X-CRC32", sum, sizeof(sum)) != ESP_OK ||
        !crc_header(sum, &expected))
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, tr("Invalid size or checksum"));
    struct stat st;
    if (stat(path, &st) == 0 || errno != ENOENT)
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST,
                                   tr("Destination already exists or is inaccessible"));
    const char *slash = strrchr(path,'/');
    if (!slash || (size_t)(slash-path)+14>=sizeof(tmp))
        return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,tr("Destination path too long"));
    int fd=-1;
    for (unsigned attempt=0;attempt<8 && fd<0;attempt++) {
        snprintf(tmp,sizeof(tmp),"%.*s/DL%06lX.TMP",(int)(slash-path),path,(unsigned long)(esp_random() & 0xffffff));
        if (!strcasecmp(tmp,path)) continue;
        fd=open(tmp,O_CREAT|O_EXCL|O_WRONLY,0600);
        if (fd<0 && errno!=EEXIST) break;
    }
    if (fd < 0)
        return httpd_resp_send_err(r, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   tr("Cannot create staging file"));
    unsigned char buf[768];
    bool ok = true;
    size_t total = 0;
    uint32_t crc = ~0u;
    while (total < r->content_len && ok) {
        size_t chunk = r->content_len - total;
        if (chunk > sizeof(buf))
            chunk = sizeof(buf);
        int n = live() ? httpd_req_recv(r, (char *)buf, chunk) : -1;
        if (n <= 0 || write(fd, buf, (size_t)n) != n) {
            ok = false;
            break;
        }
        total += (size_t)n;
        crc = checksum(crc, buf, (size_t)n);
    }
    ok = ok && total == r->content_len && (crc ^ ~0u) == expected;
    if (ok && fsync(fd) != 0)
        ok = false;
    if (close(fd) != 0)
        ok = false;
    if (ok) {
        FILE *f = fopen(tmp, "rb");
        uint32_t disk;
        size_t bytes;
        ok = f && file_crc(f, &disk, &bytes) && disk == expected && bytes == total;
        if (f)
            fclose(f);
    }
    if (ok)
        ok = live() && stat(path, &st) != 0 && errno == ENOENT && rename(tmp, path) == 0;
    if (!ok) {
        unlink(tmp);
        say(N_("Upload interrupted / original preserved"));
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, tr("File was not saved"));
    }
    receipt(r,N_("Saved"),total,expected);
    return httpd_resp_sendstr(r, "Saved");
}
static esp_err_t file_request(httpd_req_t *r)
{
    if (!authorized(r))
        return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, tr("Code invalid or session closed"));
    if ((r->method == HTTP_PUT) != host.ui.receive)
        return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN,
                                   tr("Direction differs from device selection"));
    const char *root;
    if (!files_access_begin(host.volume, host.generation, &root))
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, tr("Storage busy or removed"));
    char path[272];
    esp_err_t err;
    if (!files_resolve(root, host.path, path))
        err = httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, tr("Selected path unavailable"));
    else
        err = r->method == HTTP_PUT ? upload(r, path) : download(r, path);
    files_access_end(host.volume);
    measure_handler();
    return err;
}
static void server_task(void *unused)
{
    (void)unused;
    httpd_handle_t server = NULL;
    wf_view_t wifi;
    wf_read(&wifi);
    bool ap = wifi.state == WF_AP;
    wf_wipe(&wifi, sizeof(wifi));
    esp_err_t start_error = ESP_OK;
    if (ap) {
        httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
        cfg.server_port = 8080;
        cfg.stack_size = 7168;
        cfg.max_open_sockets = 2;
        cfg.lru_purge_enable = true;
        cfg.recv_wait_timeout = 3;
        cfg.send_wait_timeout = 3;
        start_error=httpd_start(&server,&cfg);
        if (start_error!=ESP_OK)
            server = NULL;
    }
    if (server) {
        httpd_uri_t front = {.uri = "/", .method = HTTP_GET, .handler = landing},
                    get = {.uri = "/file", .method = HTTP_GET, .handler = file_request},
                    put = {.uri = "/file", .method = HTTP_PUT, .handler = file_request};
        if (httpd_register_uri_handler(server, &front) != ESP_OK ||
            httpd_register_uri_handler(server, &get) != ESP_OK ||
            httpd_register_uri_handler(server, &put) != ESP_OK) {
            httpd_stop(server);
            server = NULL;
        }
    }
    if (server) {
        static uint32_t previous = UINT32_MAX;
        uint32_t code = esp_random() % 100000000u;
        if (code == previous)
            code = (code + 1) % 100000000u;
        previous = code;
        int64_t until = esp_timer_get_time() + (host.phone_test ? PHONE_PHASE_SECONDS : 180) * 1000000LL;
        portENTER_CRITICAL(&guard);
        if (!host.canceled) {
            snprintf(host.ui.code, sizeof(host.ui.code), "%08lu", (unsigned long)code);
            host.ui.active = true;
            host.until = until;
        }
        ++host.ui.revision;
        portEXIT_CRITICAL(&guard);
        events_post(EVENT_NETWORK);
        say(host.ui.receive ? N_("Receive here") : N_("Send to phone"));
        while (live()) {
            vTaskDelay(pdMS_TO_TICKS(400));
            wf_read(&wifi);
            ap = wifi.state == WF_AP;
            wf_wipe(&wifi, sizeof(wifi));
            if (!ap)
                break;
        }
        transfer_end();
        httpd_stop(server);
        say(N_("Session ended / code expired"));
    } else {
        char status[128];
        snprintf(status,sizeof(status),tr("HTTP server: %.40s"),esp_err_to_name(start_error));
        say(ap ? status : N_("Start the local access point first"));
    }
    portENTER_CRITICAL(&guard);
    host.ui.working = false;
    ++host.ui.revision;
    portEXIT_CRITICAL(&guard);
    events_post(EVENT_NETWORK);
    vTaskDeleteWithCaps(NULL);
}
static bool start_session(bool receive, unsigned volume, uint32_t generation, const char *relative,
                          bool phone_test, uint32_t session)
{
    if (volume > 1 || !relative || !*relative || strnlen(relative, FILES_PATH) >= FILES_PATH)
        return false;
    portENTER_CRITICAL(&guard);
    if (host.ui.working) {
        portEXIT_CRITICAL(&guard);
        return false;
    }
    host.ui.working = true;
    host.ui.active = false;
    host.ui.receive = receive;
    host.ui.completed = host.ui.remote_peer = host.ui.page_opened = false;
    host.phone_test = phone_test;
    host.phone_session = session;
    host.ui.bytes=host.ui.crc=0;
    host.ui.internal_free = host.ui.dma_block = host.ui.http_stack = 0;
    host.canceled = false;
    host.attempts = 0;
    host.volume = volume;
    host.generation = generation;
    snprintf(host.path, sizeof(host.path), "%s", relative);
    ++host.ui.revision;
    portEXIT_CRITICAL(&guard);
    events_post(EVENT_NETWORK);
    // File I/O stays on the HTTP server's internal stack. Its coordinator
    // waits for expiry and can use the board's external byte-addressable RAM.
    if (xTaskCreateWithCaps(server_task,"day_share",5200,NULL,4,NULL,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)==pdPASS)
        return true;
    portENTER_CRITICAL(&guard);
    host.ui.working = false;
    snprintf(host.ui.status,sizeof(host.ui.status),"%s",N_("Transfer worker memory unavailable"));
    ++host.ui.revision;
    portEXIT_CRITICAL(&guard);
    events_post(EVENT_NETWORK);
    return false;
}
bool transfer_start(bool receive, unsigned volume, uint32_t generation, const char *relative)
{
    return start_session(receive, volume, generation, relative, false, 0);
}
bool transfer_phone_start(bool receive, const char *folder, uint32_t session)
{
    char path[FILES_PATH];
    if (!folder || strlen(folder) != 8 || folder[0] != 'P' ||
        strspn(folder + 1, "0123456789ABCDEF") != 7 ||
        !files_join(path, sizeof(path), folder, receive ? "RETURN.BIN" : "DAYLIGHT.BIN"))
        return false;
    return start_session(receive, 0, 0, path, true, session);
}
#else
static transfer_result_t sim;
void transfer_simulate_result(const transfer_result_t *result)
{
    uint32_t next = sim.revision + 1;
    sim = *result;
    sim.revision = next;
    events_post(EVENT_NETWORK);
}
bool transfer_start(bool receive, unsigned volume, uint32_t generation, const char *path)
{
    (void)receive;
    (void)volume;
    (void)generation;
    (void)path;
    strcpy(sim.status, N_("Hotspot needs the CoreS3"));
    ++sim.revision;
    events_post(EVENT_NETWORK);
    return false;
}
void transfer_end(void) {}
void transfer_read(transfer_result_t *out)
{
    *out = sim;
}
#endif
