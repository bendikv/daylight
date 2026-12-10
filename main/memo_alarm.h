#pragma once

#include <stdbool.h>

enum { MEMO_ALARM_MAX_PEAK = 18000, MEMO_ALARM_BURST_INTERVAL_MS = 2500 };

static inline int memo_alarm_peak(int volume, unsigned burst)
{
    static const unsigned ramp[] = {45, 65, 82, 100};
    if (volume <= 0) return 0;
    if (volume > 100) volume = 100;
    if (burst >= sizeof(ramp) / sizeof(*ramp)) burst = sizeof(ramp) / sizeof(*ramp) - 1;
    return MEMO_ALARM_MAX_PEAK * volume * (int)ramp[burst] / 10000;
}

/* The audio worker owns codecs and files. The caller serializes this mailbox
   and the recording stop request with the existing audio guard. */
typedef struct {
    bool pending, playing, canceled, stopped_recording;
} memo_alarm_t;

static inline bool memo_alarm_busy(const memo_alarm_t *alarm)
{
    return alarm->pending || alarm->playing;
}

static inline bool memo_alarm_raise(memo_alarm_t *alarm, bool recording, bool *stop)
{
    if (alarm->pending || (alarm->playing && !alarm->canceled)) return false;
    alarm->pending = true;
    if (recording && !*stop) {
        alarm->stopped_recording = true;
        *stop = true;
    }
    return true;
}

static inline bool memo_alarm_claim(memo_alarm_t *alarm, bool recording)
{
    if (!alarm->pending || alarm->playing || recording) return false;
    alarm->pending = false;
    alarm->playing = true;
    alarm->canceled = false;
    return true;
}

static inline bool memo_alarm_audible(const memo_alarm_t *alarm)
{
    return alarm->playing && !alarm->canceled;
}

static inline void memo_alarm_cancel(memo_alarm_t *alarm)
{
    alarm->pending = false;
    alarm->canceled = alarm->playing;
    /* Keep an already issued recording stop and its provenance until the
       recorder finishes saving, even when the owner dismisses the alarm. */
}

static inline void memo_alarm_finish(memo_alarm_t *alarm)
{
    alarm->playing = false;
    alarm->canceled = false;
}
