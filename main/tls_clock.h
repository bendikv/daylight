#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The TLS clock is UTC. The board RTC is a separate local clock used for the
   display and alarms. All network time is kept in the ESP system clock. */
void tls_clock_link(bool station_ready);
bool tls_clock_ready(void);

/* Call from a background task before opening HTTPS. Wait at most 12 seconds
   for a credible date, and fail promptly if the station goes offline. */
bool tls_clock_wait(void);
bool tls_clock_set_utc(int64_t epoch);
bool tls_clock_set_compared_utc(int64_t epoch);
void tls_clock_report(char *out, size_t capacity);
