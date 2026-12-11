#include "apps.h"
#include "library.h"
#include "os_stage.h"
#include <stdio.h>

extern const app_host_t files_host;
#if DAYLIGHT_STAGE >= 2
extern const app_host_t wifi_host;
#endif
#if DAYLIGHT_STAGE >= 3
extern const app_host_t guest_host;
#endif
#if DAYLIGHT_STAGE >= 4
#include "voice_shortcut_app.h"
extern const app_host_t ble_host, programs_host, file_tools_host, organizer_host, instruments_host, network_tools_host;
extern const app_host_t browser_host;
#endif

static const app_host_t *const hosts[] = {
    &files_host,
#if DAYLIGHT_STAGE >= 2
    &wifi_host,
#endif
#if DAYLIGHT_STAGE >= 3
    &guest_host,
#endif
#if DAYLIGHT_STAGE >= 4
    &ble_host, &programs_host, &file_tools_host, &organizer_host, &instruments_host, &network_tools_host, &browser_host, &voice_shortcut_host,
#endif
};
enum { HOSTS = sizeof(hosts) / sizeof(hosts[0]) };

const app_host_t *apps_host(unsigned id)
{
    for (int i = 0; i < HOSTS; ++i)
        if (hosts[i]->serves(id)) return hosts[i];
    return NULL;
}

/* The pages the shell draws itself. */
static bool shell_page(unsigned id)
{
    return id == 1 || id == 2 || id == 11 || id == 12 || id == 13 || id == 51;
}
bool apps_selftest(char *message, size_t capacity)
{
    for (unsigned id = 0; id <= 100; ++id) {
        int claims = 0;
        for (int i = 0; i < HOSTS; ++i) claims += hosts[i]->serves(id);
        bool wanted = library_available(id) && !shell_page(id);
        if (claims != (wanted ? 1 : 0)) {
            snprintf(message, capacity, "App %u has %d hosts", id, claims);
            return false;
        }
    }
    for (int i = 0; i < HOSTS; ++i)
        if (!hosts[i]->open || !hosts[i]->close || !hosts[i]->back) {
            snprintf(message, capacity, "Host %d is incomplete", i);
            return false;
        }
    return true;
}
