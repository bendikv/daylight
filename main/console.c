#include "console.h"
#include "model.h"
#include "lang.h"
#include "netupdate.h"
#include "esp_system.h"
#include "update.h"
#include "crashlog.h"
#include "pixel_font.h"
#include "toast.h"
#include "standby.h"
#include "settings.h"
#include "worker.h"
#include "events.h"
#include "kit.h"
#include "diagnostics.h"
#include "memos.h"
#include "memo_capture.h"
#include "os_stage.h"
#include "tls_clock.h"
#if DAYLIGHT_STAGE >= 4
#include "programs.h"
#include "apps.h"
#include "home_launcher.h"
#include "app_icons.h"
#include "device_journeys.h"
#include "library.h"
#include "file_tools.h"
#include "network_tools.h"
#include "ble_service.h"
#include "browser.h"
#include "instruments.h"
#include "organizer.h"
#include "keyboard.h"
#include "lock.h"
#include "cat.h"
#include "cat_voice.h"
#include "status_icons.h"
#include "ui.h"
#include "board.h"
#endif
#include "sd_card.h"
#include "files_app.h"
#include "files_store.h"
#if DAYLIGHT_STAGE >= 2
#include "wifi_app.h"
#endif
#if DAYLIGHT_STAGE >= 3
#include "guest_app.h"
#endif
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void (*command)(int, int);
static bool memo_name(const char *name)
{
    if (strlen(name) != 12 || name[0] != 'N' || strcasecmp(name + 8, ".WAV")) return false;
    for (int i = 1; i <= 7; ++i) if (!isdigit((unsigned char)name[i])) return false;
    return true;
}

static void list_notes(void)
{
    if (!memos_internal_ready()) { puts("DL ERR storage unavailable"); return; }
    DIR *dir = opendir("/notes/DAYLIGHT");
    if (!dir && errno == ENOENT) { puts("DL END files"); return; }
    if (!dir) { puts("DL ERR storage unavailable"); return; }
    struct dirent *e;
    while ((e = readdir(dir))) if (memo_name(e->d_name)) printf("DL FILE %s\n", e->d_name);
    closedir(dir);
    puts("DL END files");
}

static FILE *open_note(const char *name)
{
    if (!memo_name(name) || !memos_internal_ready()) { puts("DL ERR invalid or unavailable memo"); return NULL; }
    char path[40];
    snprintf(path, sizeof(path), "/notes/DAYLIGHT/%s", name);
    FILE *fp = fopen(path, "rb");
    if (!fp) puts("DL ERR could not open memo");
    return fp;
}

static void measure_note(const char *name)
{
    FILE *fp = open_note(name);
    if (!fp) return;
    uint32_t duration_ms;
    unsigned peak, rms;
    bool ok = memos_measure_file(fp, &duration_ms, &peak, &rms);
    fclose(fp);
    if (ok) printf("DL LEVEL duration_ms=%lu peak=%u rms=%u\n", (unsigned long)duration_ms, peak, rms);
    else puts("DL ERR cannot measure PCM recording");
}

static void export_note(const char *name)
{
    FILE *fp = open_note(name);
    if (!fp) return;
    printf("DL BEGIN %s\n", name);
    uint8_t raw[384], encoded[520];
    unsigned total = 0;
    uint32_t crc = 0;
    size_t count, out_length;
    bool failed = false;
    while ((count = fread(raw, 1, sizeof(raw), fp)) != 0) {
        if (!usb_serial_jtag_is_connected() ||
            mbedtls_base64_encode(encoded, sizeof(encoded), &out_length, raw, count) != 0) {
            failed = true; break;
        }
        printf("DL DATA %.*s\n", (int)out_length, encoded);
        crc = esp_rom_crc32_le(crc, raw, count);
        total += count;
    }
    failed |= ferror(fp) != 0;
    fclose(fp);
    if (failed) puts("DL ERR transfer interrupted");
    else printf("DL END %u %08lx\n", total, (unsigned long)crc);
}

/* Receives new firmware. After "ready" the bytes come in frames of FRAME,
   the last one shorter, each followed by its CRC-32; every frame is answered
   before the next is sent, so nothing is lost in the USB buffer. */
enum { FRAME = 256 };
static void receive_update(size_t size)
{
    static uint8_t frame[FRAME + 4];
    char why[120] = "";
    if (!update_begin(size, why, sizeof(why))) { printf("DL ERR %s\n", why); return; }
    if (board_display_lock(500)) { toast_show(TOAST_NOTE, tr("Receiving new firmware")); board_display_unlock(); }
    printf("DL UPDATE ready frame=%d\n", FRAME);
    fflush(stdout);
    size_t done = 0;
    unsigned damaged = 0;
    while (done < size) {
        size_t want = (size - done < FRAME ? size - done : FRAME) + 4, got = 0;
        while (got < want) {
            int n = usb_serial_jtag_read_bytes(frame + got, want - got, pdMS_TO_TICKS(5000));
            if (n <= 0) break;
            got += (size_t)n;
        }
        if (got < want) { update_abort(); puts("DL ERR The update stopped arriving"); return; }
        uint32_t sum;
        memcpy(&sum, frame + want - 4, 4);
        if (sum != esp_rom_crc32_le(0, frame, want - 4)) {
            if (++damaged > 20) { update_abort(); puts("DL ERR The update arrives damaged"); return; }
            printf("DL UPDATE again %u\n", (unsigned)done);
            fflush(stdout);
            continue;
        }
        if (!update_write(frame, want - 4)) { update_abort(); puts("DL ERR The flash refused the update"); return; }
        done += want - 4;
        printf("DL UPDATE got %u\n", (unsigned)done);
        fflush(stdout);
    }
    bool ok = update_finish(why, sizeof(why));
    if (board_display_lock(500)) {
        toast_show(ok ? TOAST_NOTE : TOAST_WARN, ok ? tr("New firmware is ready: restart to try it") : tr("The update was not accepted"));
        board_display_unlock();
    }
    printf(ok ? "DL UPDATE done %s\n" : "DL ERR %s\n", why);
}

static atomic_bool busy;
bool console_busy(void) { return atomic_load(&busy); }

/* What the USB port still answers while the device is locked: nothing that
   shows what is on the device or acts on it. */
static bool open_while_locked(const char *line)
{
    return !*line || !strcmp(line, "status") || !strcmp(line, "update") || !strcmp(line, "crashes") ||
           !strcmp(line, "lock") || !strncmp(line, "unlock ", 7);
}

static void interpret_line(const char *line);
/* The checks and the timings were written for the Home of cards. They get it,
   and the owner's Home is back when they are over. */
static void interpret(const char *line)
{
    bool cards = false;
#if DAYLIGHT_STAGE >= 4
    if ((!strncmp(line, "check ", 6) || !strncmp(line, "perf", 4)) && !lock_locked() && board_display_lock(2000)) {
        cards = home_launcher_style() == HOME_SCENIC;
        if (!strcmp(line, "check home")) cards = true;
#ifdef CONFIG_DAYLIGHT_EMODOT
        // Measure the extended wallpaper and curved margins on the actual Home.
        if (!strcmp(line, "perf swipe")) cards = false;
#endif
        if (cards) ui_home_for_checks(true);
        board_display_unlock();
    }
#endif
    interpret_line(line);
#if DAYLIGHT_STAGE >= 4
    if (cards) {
        /* The lock is needed to put it back: wait for it as long as it takes. */
        while (!board_display_lock(2000)) vTaskDelay(pdMS_TO_TICKS(50));
        ui_home_for_checks(false);
        board_display_unlock();
    }
#else
    (void)cards;
#endif
}
static void interpret_line(const char *line)
{
    if (lock_locked() && !open_while_locked(line)) {
        puts("DL ERR locked: enter the PIN on the device, or send: unlock PIN");
        return;
    }
    if (!strcmp(line, "lock") || !strcmp(line, "lock now")) {
        /* "lock": is a PIN set, is the device locked. "lock now": as Lock in Quick controls. */
        if (line[4] && board_display_lock(2000)) {
            ui_lock();
            board_display_unlock();
        }
        printf("DL LOCK enabled=%d locked=%d wait_s=%u\n", lock_enabled(), lock_locked(), lock_wait_s());
        return;
    }
    if (!strncmp(line, "unlock ", 7)) {
        /* Counted like a try on the screen, and it waits like one. */
        lock_answer_t answer = LOCK_WAIT;
        if (!board_display_lock(2000)) { puts("DL ERR Display busy"); return; }
        answer = lock_open(line + 7);
        board_display_unlock();
        if (answer == LOCK_RIGHT) puts("DL LOCK open");
        else if (lock_wait_s()) printf("DL ERR wrong PIN: wait %u s\n", lock_wait_s());
        else puts("DL ERR wrong PIN");
        return;
    }
#if DAYLIGHT_STAGE >= 2
    if (!strcmp(line, "tls-clock") || !strncmp(line, "tls-clock set ", 14)) {
        if (line[9]) {
            const char *text = line + 14;
            char *end;
            errno = 0;
            long long epoch = strtoll(text, &end, 10);
            if (!isdigit((unsigned char)*text) || errno || *end || !tls_clock_set_utc(epoch)) {
                puts("DL ERR Invalid UTC timestamp");
                return;
            }
        }
        char report[128];
        tls_clock_report(report, sizeof(report));
        printf("DL TLS CLOCK %s\n", report);
        return;
    }
#endif
    if (!strcmp(line, "check netupdate")) {
        /* The rules for updates over Wi-Fi, against releases signed for the
           test. Nothing is fetched, written or kept. */
        char msg[160];
        bool ok = netupdate_selftest(msg, sizeof(msg));
        printf("DL CHECK %s %s\n", ok ? "ok" : "failed", msg);
        return;
    }
    if (!strcmp(line, "netupdate") || !strncmp(line, "netupdate ", 10)) {
        /* Where updates over Wi-Fi come from, and asking for one. The token is
           taken here and never said back. */
        const char *word = line[9] ? line + 10 : "";
        char why[120] = "", text[260];
        bool ok = true;
        if (!strncmp(word, "source ", 7)) ok = netupdate_set_source(strcmp(word + 7, "none") ? word + 7 : "", why, sizeof(why));
        else if (!strncmp(word, "token ", 6)) ok = netupdate_set_token(strcmp(word + 6, "none") ? word + 6 : "", why, sizeof(why));
        else if (!strcmp(word, "check")) netupdate_check();
        else if (!strcmp(word, "install") || !strcmp(word, "reinstall")) {
            power_state_t power = board_get_power();
#ifdef CONFIG_DAYLIGHT_EMODOT
            bool power_ok = power.source == POWER_USB || power.source == POWER_EXTERNAL || power.battery_pct >= 30;
#else
            bool power_ok = power.source != POWER_BATTERY || power.battery_pct >= 30;
#endif
            if (word[0] == 'r') netupdate_reinstall(power_ok); else netupdate_install(power_ok);
        } else if (!strcmp(word, "cancel")) netupdate_cancel();
        else if (*word) ok = false;
        if (!ok) {
            printf("DL ERR %s\n", why[0] ? why : "Use: netupdate [check | install | reinstall | cancel | source URL | token TOKEN]");
            return;
        }
        netupdate_report(text, sizeof(text));
        printf("DL NETUPDATE %s\n", text);
        return;
    }
#if DAYLIGHT_STAGE >= 4
    if (!strncmp(line, "home style", 10) && (!line[10] || line[10] == ' ')) {
        /* Which Home: "home style" tells, "home style scenic" and "home style cards" choose. */
        const char *want = line + 10;
        while (*want == ' ') ++want;
        int style = !strcmp(want, "scenic") ? HOME_SCENIC : !strcmp(want, "cards") ? HOME_CARDS : -1;
        if (*want && style < 0) {
            puts("DL ERR Use: home style [scenic | cards]");
            return;
        }
        bool ok = board_display_lock(2000);
        if (ok) {
            if (style >= 0) ok = ui_home_style(style);
            style = home_launcher_style();
            board_display_unlock();
        }
        if (ok) printf("DL HOME style=%s\n", style == HOME_CARDS ? "cards" : "scenic");
        else puts("DL ERR The choice could not be kept");
        return;
    }
#endif
    if (!strcmp(line, "pmu")) {
        /* Read only, for when a light or the charger does something odd. The
           power chip's registers that say what it is doing: status (00 01),
           charger (18 62 64), the battery sensor pin (30 50), the battery
           detector (68) and its own light (69: 05 is off). Then pin 0. */
        static const uint8_t wanted[] = {0x00, 0x01, 0x18, 0x30, 0x50, 0x62, 0x64, 0x68, 0x69};
        char msg[160];
        size_t used = 0;
        for (size_t i = 0; i < sizeof(wanted) && used < sizeof(msg); ++i)
            used += (size_t)snprintf(msg + used, sizeof(msg) - used, "%02x=%02x ", wanted[i], (unsigned)board_pmic_register(wanted[i]) & 0xFF);
        used += (size_t)snprintf(msg + used, sizeof(msg) - used, "pin0 ");
        board_pin0_probe(msg + used, sizeof(msg) - used);
        printf("DL PMU %s\n", msg);
        return;
    }
    if (!strncmp(line, "cat say ", 8)) {
        /* One of the cat's sounds now, to hear it: meow trill purr sneeze crunch
           scratch. played=1 when the speaker took it to the end. */
        unsigned before = memos_short_sounds();
        bool ok = board_display_lock(2000);
        if (ok) {
            ok = cat_say(line + 8);
            board_display_unlock();
        }
        for (int i = 0; ok && i < 50 && memos_short_sounds() == before; ++i) vTaskDelay(pdMS_TO_TICKS(100));
        if (ok) printf("DL CAT said=%s played=%d\n", line + 8, memos_short_sounds() != before);
        else puts("DL ERR Not one of the cat's sounds, or the display is busy");
        return;
    }
    if (!strcmp(line, "cat") || !strncmp(line, "cat do ", 7)) {
        /* "cat": how the cat on the clock card is. "cat do NAME": an activity
           (swish wash tummy eat poop claws peek sneeze rub sleep yarn down),
           or hungry, bored, lonely to make it ask. */
        char msg[260] = "Display busy";
        bool ok = board_display_lock(2000);
        if (ok) {
            ok = !line[3] || cat_do(line + 7);
            if (ok) cat_report(msg, sizeof(msg));
            else snprintf(msg, sizeof(msg), "The cat is off or dozing, or does not know that");
            board_display_unlock();
        }
        printf("DL %s %s\n", ok ? "CAT" : "ERR", msg);
        return;
    }
    if (!strcmp(line, "check cat")) {
        /* Its rules and its sounds, then on the first Home page: a tap through
           the touch path pets it, a touch beside it is the clock's, and how
           long its frames take. Its needs are put back; nothing is written. */
        char msg[200] = "Display busy", voice[80] = "";
        bool ok = cat_voice_selftest(voice, sizeof(voice));
        if (!ok) snprintf(msg, sizeof(msg), "%s", voice);
        if (ok && (ok = board_display_lock(2000))) {
            ok = cat_selftest(msg, sizeof(msg));
            if (ok) ok = ui_check_launch(1) && cat_devicecheck(msg, sizeof(msg));
            board_display_unlock();
        }
        printf("DL CHECK %s %s\n", ok ? "ok" : "failed", msg);
        return;
    }
    if (!strcmp(line, "check lock hold")) {
        /* For trying the port against a locked device: locks with the check's
           PIN, 2580, kept in memory only, until "unlock 2580" or a restart.
           Does nothing when the owner has set a PIN. */
        char msg[160] = "Display busy";
        bool held = false;
        if (board_display_lock(2000)) {
            held = lock_devicecheck_begin(msg, sizeof(msg));
            if (held) ui_lock();
            board_display_unlock();
        }
        if (held) snprintf(msg, sizeof(msg), "lock held with PIN 2580 until unlock or restart");
        printf("DL CHECK %s %s\n", held && lock_locked() ? "ok" : "failed", msg);
        return;
    }
    if (!strcmp(line, "check lock")) {
        /* The rules, then on the device with a PIN that lives in memory only:
           the display goes dark as it does after five minutes and must come
           back locked; the port must refuse; a wrong PIN and the right one
           are typed through the touch path. A PIN the owner has set is left
           alone and nothing is tested on the screen. */
        char msg[160] = "Display busy";
        bool ok = lock_selftest(msg, sizeof(msg)), begun = false, dark = false, shut = false;
        if (ok && board_display_lock(2000)) {
            begun = lock_devicecheck_begin(msg, sizeof(msg));
            board_display_unlock();
            if (!begun) { printf("DL CHECK %s %s\n", lock_enabled() ? "ok" : "failed", msg); return; }
            standby_test(3, false);
            for (int i = 0; i < 40 && !dark; ++i) {
                vTaskDelay(pdMS_TO_TICKS(100));
                dark = standby_screen() == SCREEN_OFF && lock_locked();
            }
            for (int i = 0; i < 80 && standby_test_until(); ++i) vTaskDelay(pdMS_TO_TICKS(100));
            vTaskDelay(pdMS_TO_TICKS(400));
            shut = lock_locked() && !open_while_locked("screenshot") && !open_while_locked("get N0000002.WAV") &&
                   !open_while_locked("check home") && open_while_locked("status") && open_while_locked("update") &&
                   !open_while_locked("update begin 65536") && !open_while_locked("update back") &&
                   !open_while_locked("update restart");
            ok = false;
            for (int i = 0; i < 5 && !ok; ++i)
                if (board_display_lock(2000)) {
                    ok = lock_devicecheck_finish(msg, sizeof(msg));
                    board_display_unlock();
                    break;
                }
            if (lock_locked()) snprintf(msg, sizeof(msg), "The check could not finish: restart the device to remove its PIN");
        } else ok = false;
        printf("DL CHECK %s %s dark=%d port_shut=%d\n", ok && dark && shut ? "ok" : "failed", msg, dark, shut);
        return;
    }
    /* A check uses the apps directly: one waiting out of sight is closed first. */
    if (!strncmp(line, "check ", 6) && board_display_lock(2000)) {
        ui_release_kept();
        board_display_unlock();
    }
    if (diagnostics_command(line)) return;
    if (!strcmp(line, "status")) command(-1, 0);
    /* Settings > Stay awake: what it is, or setting it. */
    else if (!strcmp(line, "awake")) command(-2, -1);
    else if (!strcmp(line, "awake on")) command(-2, 1);
    else if (!strcmp(line, "awake off")) command(-2, 0);
    /* Settings > Language: what it is, or setting it. */
    else if (!strcmp(line, "lang")) command(-3, -1);
    else if (!strcmp(line, "lang en")) command(-3, 0);
    else if (!strcmp(line, "lang ru")) command(-3, 1);
    else if (!strcmp(line, "check card") || !strcmp(line,"check sd")) {
        sd_info_t sd;
        sd_card_status(&sd);
        bool test = !strcmp(line,"check sd");
        esp_err_t err = test ? sd_card_selftest(sd.generation) : ESP_OK;
        printf("DL CHECK %s state=%u generation=%lu capacity=%llu detail=%s test=%s\n",
               err==ESP_OK ? "ok" : "failed", sd.state, (unsigned long)sd.generation,
               (unsigned long long)sd.capacity_bytes, sd.detail, test ? esp_err_to_name(err) : "read-only");
    } else if (!strcmp(line,"check memo-mix")) {
        printf("DL CHECK %s synthetic PCM: balanced, intermittent and sustained overload on both inputs\n",
               memo_recording_selftest() ? "ok" : "failed");
    } else if (!strcmp(line,"check sd-index")) {
        char result[150];
        bool ok = files_app_check_index(result, sizeof(result));
        printf("DL CHECK %s %s\n", ok ? "ok" : "failed", result);
    } else if (!strcmp(line,"check sd-rate")) {
        sd_info_t sd;
        sd_card_status(&sd);
        char result[180];
        esp_err_t err = sd_card_check_rate(sd.generation, result, sizeof(result));
        printf("DL CHECK %s %s\n", err == ESP_OK ? "ok" : "failed", result);
    } else if (!strcmp(line,"check sd-files")) {
        char msg[128]="Card unavailable";
        uint32_t gen=files_app_card_generation(NULL);
        const char *root=NULL;
        bool ok=files_access_begin(1,gen,&root);
        if(ok) {ok=files_store_selftest(root,msg,sizeof(msg)); files_access_end(1);}
        printf("DL CHECK %s %s\n",ok?"ok":"failed",msg);
    } else if (!strcmp(line,"check files")) {
        char msg[128];
        bool ok=files_app_selftest(msg,sizeof(msg));
        printf("DL CHECK %s %s\n",ok ? "ok" : "failed",msg);
    }
#if DAYLIGHT_STAGE >= 2
    else if (!strcmp(line,"check radio")) {
        bool ok=wifi_app_probe_start();
        char msg[192]="";
        for(int i=0; ok && i<100; i++) {
            vTaskDelay(pdMS_TO_TICKS(150));
            wifi_app_status(msg,sizeof(msg));
            if(strstr(msg,"probe=2 ") || strstr(msg,"probe=-1 ")) break;
        }
        printf("DL CHECK %s %s\n",ok && strstr(msg,"probe=2 ")?"ok":"failed",msg);
    }
    else if (!strcmp(line,"check wifi")) {
        char msg[160];
        bool ok=wifi_app_selftest();
        wifi_app_status(msg,sizeof(msg));
        printf("DL CHECK %s %s\n",ok ? "ok" : "failed",msg);
    }
#endif
#if DAYLIGHT_STAGE >= 3
    else if (!strcmp(line,"install counter")) {
        char msg[160];
        bool ok=guest_install_example(msg,sizeof(msg));
        printf("DL INSTALL %s %s\n",ok ? "ok" : "failed",msg);
    }
    else if (!strcmp(line,"check guest")) {
        char msg[160];
        bool ok=guest_app_selftest(msg,sizeof(msg));
        printf("DL CHECK %s %s\n",ok ? "ok" : "failed",msg);
    }
#endif
#if DAYLIGHT_STAGE >= 4
    else if (!strcmp(line,"check journeys") || !strcmp(line,"check core")) {
        char msg[224]="Display busy";
        bool ok=false;
        if(!strcmp(line,"check journeys"))ok=device_journeys(msg,sizeof(msg));
        else if(board_display_lock(2000)){ok=ui_check_core(msg,sizeof(msg));board_display_unlock();}
        printf("DL CHECK %s %s\n",ok ? "ok" : "failed",msg);
    } else if (!strcmp(line,"phone start") || !strcmp(line,"phone status") || !strcmp(line,"phone stop")) {
        char msg[180]="File Transfer unavailable";
        bool ok=true;
        if(!strcmp(line,"phone start")){
            ok=board_display_lock(2000);
            if(ok){ok=ui_check_launch(76);board_display_unlock();}
            if(ok)ok=net_phone_begin(msg,sizeof(msg));
        } else {
            if(!strcmp(line,"phone stop"))net_phone_end();
            net_phone_status(msg,sizeof(msg));
        }
        printf("DL PHONE %s %s\n",ok?"ok":"failed",msg);
    }
    else if (!strcmp(line,"check network")) {
        char msg[240];
        bool ok=network_tools_devicecheck(msg,sizeof(msg));
        printf("DL CHECK %s %s\n",ok ? "ok" : "failed",msg);
    }
    else if (!strcmp(line,"check programs")) {
        char msg[180]="";
        bool ok=programs_selftest(msg,sizeof(msg)) && file_tools_selftest(msg,sizeof(msg))
             && organizer_selftest(msg,sizeof(msg)) && instruments_selftest(msg,sizeof(msg))
             && network_tools_selftest(msg,sizeof(msg)) && ble_selftest(msg,sizeof(msg))
             && keyboard_selftest(msg,sizeof(msg)) && apps_selftest(msg,sizeof(msg));
        printf("DL CHECK %s %s\n",ok ? "ok" : "failed",ok?"App catalog, calculator, file tools, organizer, media, network and Bluetooth fixtures passed":msg);
    } else if (!strcmp(line,"check browser-scroll")) {
        char msg[180] = "Display busy";
        bool ok = board_display_lock(2000);
        if (ok) {
            snprintf(msg, sizeof(msg), "Browser could not open");
            ok = ui_check_launch(BROWSER_APP_ID) && browser_check_scroll(msg, sizeof(msg));
            board_display_unlock();
        }
        printf("DL CHECK %s %s\n", ok ? "ok" : "failed", msg);
    } else if (!strcmp(line, "check browser-viewer") || !strcmp(line, "check browser-slide")) {
        char msg[180] = "Display busy";
        bool ok = board_display_lock(2000);
        if (ok) {
            snprintf(msg, sizeof(msg), "Could not exercise image controls");
            ok = !strcmp(line, "check browser-slide") ? browser_check_slide(msg, sizeof(msg)) :
                 browser_check_viewer(msg, sizeof(msg));
            board_display_unlock();
        }
        printf("DL CHECK %s %s\n", ok ? "ok" : "failed", msg);
    } else if (!strcmp(line,"check sd-pin")) {
        char msg[144]="Package unavailable";
        bool ok=guest_check_pinned("org.example.counter",msg,sizeof(msg));
        printf("DL CHECK %s %s\n",ok?"ok":"failed",msg);
    } else if (!strcmp(line,"check home")) {
        char msg[200]="Display busy";
        bool ok=false;
        unsigned icons=0, doubled=0;
        if(board_display_lock(2000)) {
            ok=ui_check_launch(1) && home_launcher_check(msg,sizeof(msg));
            for(unsigned id=1;id<=100;id++) {
                if(!library_available(id))continue;
                const lv_image_dsc_t *icon=app_icon_source(id);
                if(!icon) {ok=false;continue;}
                bool unique=true;
                for(unsigned j=1;j<id;j++) {
                    const lv_image_dsc_t *prev=app_icon_source(j);
                    if(prev && prev->data_size==icon->data_size && !memcmp(prev->data,icon->data,icon->data_size)) unique=false;
                }
                if(unique)icons++;
                if(app_icon_doubles(id))doubled++;
            }
            board_display_unlock();
        }
        printf("DL CHECK %s icons=%u double_size=%u %s\n",
               ok && icons==library_count() && doubled==library_count()?"ok":"failed",icons,doubled,msg);
    } else if (!strcmp(line,"check lang")) {
        /* The test reads in each language in turn, so the display waits for it. */
        char msg[160]="Display busy";
        bool ok=board_display_lock(2000);
        if(ok){ok=lang_selftest(msg,sizeof(msg));board_display_unlock();}
        printf("DL CHECK %s %s\n",ok?"ok":"failed",msg);
    } else if (!strcmp(line,"check keyboard")) {
        /* Types on a plain app page, so Home's page swipe cannot see the strokes. */
        char msg[160]="Display busy";
        bool ok=keyboard_selftest(msg,sizeof(msg));
        if(ok && (ok=board_display_lock(2000))) {
            ok=ui_check_launch(6) && keyboard_devicecheck(msg,sizeof(msg));
            ui_check_launch(1);
            board_display_unlock();
        }
        printf("DL CHECK %s %s\n",ok?"ok":"failed",msg);
    } else if (!strncmp(line,"standby",7) && (!line[7] || line[7]==' ')) {
        /* "standby": what the display and the processor have been doing.
           "standby N": display off for N seconds. "standby N sleep": and let
           the processor sleep although USB is connected, which drops the
           connection until the test is over. */
        char msg[220];unsigned seconds=0;char word[8]="";
        int given=sscanf(line+7,"%u %7s",&seconds,word);
        if(given>=1 && !standby_test(seconds,!strcmp(word,"sleep")))puts("DL ERR Use: standby, standby N or standby N sleep (1 to 120 s)");
        else{standby_report(msg,sizeof(msg));printf("DL STANDBY %s\n",msg);}
    } else if (!strcmp(line,"update")) {
        /* Which copy of the firmware runs, and what the other holds. */
        char text[160];update_report(text,sizeof(text));printf("DL UPDATE %s\n",text);
    } else if (!strncmp(line,"update begin ",13)) {
        receive_update((size_t)strtoul(line+13,NULL,10));
    } else if (!strcmp(line,"update back")) {
        char text[120];
        if(update_back(text,sizeof(text)))printf("DL UPDATE chosen %s\n",text);else printf("DL ERR %s\n",text);
    } else if (!strcmp(line,"update restart")) {
        puts("DL UPDATE restarting");fflush(stdout);
        settings_flush();vTaskDelay(pdMS_TO_TICKS(150));esp_restart();
    } else if (!strcmp(line,"crashes") || !strcmp(line,"crashes clear")) {
        /* What ended the last starts that ended in a fault, newest first. */
        static char text[260];
        if(line[7])crashlog_clear();
        crashlog_report(text,sizeof(text));printf("DL CRASHES %s\n",text);
        crash_t record;
        for(unsigned n=0;crashlog_get(n,&record);n++){crashlog_line(&record,text,sizeof(text));printf("DL CRASH %s\n",text);}
        puts("DL END crashes");
    } else if (!strncmp(line,"crash test ",11)) {
        /* Ends this start in a fault on purpose: null, assert or hang. */
        const char *kind=line+11;
        if(strcmp(kind,"null") && strcmp(kind,"assert") && strcmp(kind,"hang"))puts("DL ERR Use: crash test null, assert or hang");
        else{puts("DL CRASH test");fflush(stdout);crashlog_test(kind);}
    } else if (!strncmp(line,"notice ",7) && line[7]) {
        /* Shows a line of news as the system would, to see how it looks. */
        char clean[64];const char *text=line+7+(line[7]=='!');
        pixel_font_clean((const uint8_t *)text,strlen(text),clean,sizeof(clean));
        if(board_display_lock(2000)){toast_show(line[7]=='!'?TOAST_WARN:TOAST_NOTE,clean);board_display_unlock();puts("DL NOTICE shown");}
        else puts("DL ERR Display busy");
    } else if (!strcmp(line,"check system")) {
        /* The shared parts: UI kit, events, worker and settings store. The
           display lock keeps the UI thread out while their callbacks run. */
        char msg[200]="Display busy", part[160];
        bool ok=board_display_lock(3000);
        if(ok) {
            ok=ui_check_launch(6) && kit_selftest(part,sizeof(part)) && events_selftest(part,sizeof(part)) &&
               worker_selftest(part,sizeof(part)) && settings_selftest(part,sizeof(part)) && apps_selftest(part,sizeof(part)) &&
               crashlog_selftest(part,sizeof(part));
            ui_check_launch(1);
            board_display_unlock();
            if(ok)ok=settings_devicecheck(part,sizeof(part));
            snprintf(msg,sizeof(msg),"%s%s",ok?"kit, events, worker, registry and ":"",part);
        }
        printf("DL CHECK %s %s\n",ok?"ok":"failed",msg);
    } else if (!strcmp(line,"check statusbar")) {
        char msg[200]="Display busy";
        bool ok=board_display_lock(2000);
        if(ok){ok=ui_check_launch(1);board_display_unlock();}
        if(ok)ok=status_icons_devicecheck(msg,sizeof(msg));
        printf("DL CHECK %s %s\n",ok?"ok":"failed",msg);
    } else if (!strcmp(line,"check launcher")) {
        unsigned opened=0, failure=0;
        for(unsigned id=1;id<=100;id++) {
            if(!library_available(id))continue;
            if(!board_display_lock(2000)) {failure=id;break;}
            bool ok=ui_check_launch(id);
            board_display_unlock();
            if(!ok){failure=id;break;}
            opened++;
            vTaskDelay(pdMS_TO_TICKS(200));
        }
        if(board_display_lock(2000)){ui_check_launch(1);board_display_unlock();}
        printf("DL CHECK %s opened=%u first_failure=%u\n",opened==library_count()?"ok":"failed",opened,failure);
    } else if (!strcmp(line,"check ble")) {
        char msg[200]="";
        bool ok=ble_devicecheck(msg,sizeof(msg));
        printf("DL CHECK %s %s\n",ok ? "ok" : "failed",msg);
    } else if (!strncmp(line,"ble ",4)) {
        static char reply[720];
        ble_console(line+4,reply,sizeof(reply));
        printf("DL BLE %s\n",reply);
    } else if (!strcmp(line, "browser") || !strncmp(line, "browser ", 8)) {
        if (!board_display_lock(2000)) {
            puts("DL ERR Display busy");
            return;
        }
        const char *word = line + (line[7] ? 8 : 7);
        bool ok = !*word;
        if (!strncmp(word, "open ", 5)) ok = ui_check_launch(BROWSER_APP_ID) && browser_open_address(word + 5);
        else if (!strncmp(word, "query ", 6)) ok = ui_check_launch(BROWSER_APP_ID) && browser_submit_address(word + 6);
        else if (!strcmp(word, "sample")) ok = ui_check_launch(BROWSER_APP_ID) && browser_open_sample();
        else if (!strcmp(word, "mark")) ok = browser_toggle_bookmark();
        else if (!strcmp(word, "save")) ok = browser_save_current();
        else if (!strncmp(word, "saved ", 6)) ok = browser_open_saved(word + 6);
        else if (!strcmp(word, "view back")) ok = browser_check_close_viewer();
        else if (!strcmp(word, "swipe left")) ok = browser_check_swipe_viewer(1);
        else if (!strcmp(word, "swipe right")) ok = browser_check_swipe_viewer(-1);
        else if (!strncmp(word, "reveal ", 7) || !strncmp(word, "view ", 5)) {
            bool viewing = word[0] == 'v';
            const char *ordinal = word + (viewing ? 5 : 7);
            size_t digits = strspn(ordinal, "0123456789");
            if (digits && digits <= 2 && !ordinal[digits]) {
                unsigned image = (unsigned)atoi(ordinal);
                ok = viewing ? browser_check_open_viewer(image) : browser_reveal_image(image);
            }
        }
        char reply[384];
        browser_report(reply, sizeof(reply));
        board_display_unlock();
        for (char *at = reply; *at; ++at)
            if ((unsigned char)*at < 32 || (unsigned char)*at > 126) *at = '?';
        printf(ok ? "DL BROWSER %s\n" : "DL ERR Browser request refused. %s\n", reply);
    }
#endif
    else if (!strcmp(line, "audio-test")) memos_test_audio();
    else if (!strcmp(line, "files")) list_notes();
    else if (!strncmp(line, "level ", 6)) measure_note(line + 6);
    else if (!strncmp(line, "get ", 4)) export_note(line + 4);
    else if (strlen(line) == 11 && !strncmp(line, "clock ", 6) && line[8] == ':' &&
             isdigit((unsigned char)line[6]) && isdigit((unsigned char)line[7]) &&
             isdigit((unsigned char)line[9]) && isdigit((unsigned char)line[10])) {
        int h = (line[6]-'0') * 10 + line[7]-'0';
        int m = (line[9]-'0') * 10 + line[10]-'0';
        if (h < 24 && m < 60) command(h, m); else puts("DL ERR invalid time");
    } else if (strlen(line) == 25 && !strncmp(line, "clock ", 6)) {
        /* With the date: clock YYYY-MM-DD HH:MM:SS, local time, 2000 to 2067. */
        int year, month, day, h, m, s;
        char end;
        if (sscanf(line + 6, "%4d-%2d-%2d %2d:%2d:%2d%c", &year, &month, &day, &h, &m, &s, &end) != 6 ||
            year > 2067 || h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59) {
            puts("DL ERR invalid date or time");
            return;
        }
        const int days = model_calendar_days(year, month, day);
        if (days < 0) {
            puts("DL ERR invalid date or time");
            return;
        }
        command(-4, days * 86400 + h * 3600 + m * 60 + s);
    } else if (*line) puts("DL ERR commands: status, clock HH:MM, clock YYYY-MM-DD HH:MM:SS, audio-test, files, level NAME, get NAME");
}

static void run(void *unused)
{
    static char line[416]; /* Room for browser open/query and a 383-byte address. */
    size_t length = 0;
    bool overflow = false;
    for (;;) {
        uint8_t bytes[32];
        int n = usb_serial_jtag_read_bytes(bytes, sizeof(bytes), portMAX_DELAY);
        for (int i = 0; i < n; ++i) {
            if (bytes[i] == '\r' || bytes[i] == '\n') {
                line[length] = 0;
                if (!overflow) {
                    atomic_store(&busy, true);
                    interpret(line);
                    atomic_store(&busy, false);
                }
                length = 0;
                overflow = false;
            } else if (length < sizeof(line)-1) line[length++] = (char)bytes[i];
            else overflow = true;
        }
    }
}

void console_start(void (*request)(int, int))
{
    command = request;
    usb_serial_jtag_driver_config_t cfg = {.rx_buffer_size = 512, .tx_buffer_size = 2048};
    if (usb_serial_jtag_driver_install(&cfg) != ESP_OK) return;
    usb_serial_jtag_vfs_use_driver();
    xTaskCreate(run, "usb-console", 14336, NULL, 3, NULL);
}
