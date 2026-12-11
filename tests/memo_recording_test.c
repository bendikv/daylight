#include "memo_archive.h"
#include "memo_alarm.h"
#include "memo_capture.h"

#include <assert.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void alarm_priority(void)
{
    memo_alarm_t alarm = {0};
    bool stop = false;
    assert(memo_alarm_peak(0, 5) == 0);
    assert(memo_alarm_peak(-1, 3) == 0);
    assert(memo_alarm_peak(80, 0) == 6480);
    assert(memo_alarm_peak(80, 1) == 9360);
    assert(memo_alarm_peak(80, 2) == 11808);
    assert(memo_alarm_peak(80, 3) == 14400);
    assert(memo_alarm_peak(100, 3) == MEMO_ALARM_MAX_PEAK);
    assert(memo_alarm_peak(INT_MAX, UINT_MAX) == MEMO_ALARM_MAX_PEAK);
    assert(!memo_alarm_busy(&alarm) && !memo_alarm_claim(&alarm, false));
    assert(memo_alarm_raise(&alarm, true, &stop) && stop && alarm.stopped_recording);
    assert(!memo_alarm_raise(&alarm, true, &stop));
    assert(!memo_alarm_claim(&alarm, true)); /* The recording still owns its file and codec. */
    memo_alarm_cancel(&alarm);
    assert(!memo_alarm_claim(&alarm, false) && stop && alarm.stopped_recording);

    alarm = (memo_alarm_t){0};
    assert(memo_alarm_raise(&alarm, true, &stop)); /* The owner was already stopping. */
    assert(!alarm.stopped_recording && !memo_alarm_claim(&alarm, true));
    assert(memo_alarm_claim(&alarm, false) && memo_alarm_audible(&alarm));
    assert(!memo_alarm_raise(&alarm, false, &stop));
    memo_alarm_cancel(&alarm);
    assert(!memo_alarm_audible(&alarm) && memo_alarm_busy(&alarm));
    stop = false;
    assert(memo_alarm_raise(&alarm, false, &stop) && !stop); /* Playback can resume. */
    assert(!memo_alarm_claim(&alarm, false)); /* A dismissed chime is still closing its codec. */
    memo_alarm_finish(&alarm);
    assert(memo_alarm_claim(&alarm, false) && memo_alarm_audible(&alarm));
    memo_alarm_finish(&alarm);
    assert(!memo_alarm_busy(&alarm));
}

static void mix_inputs(void)
{
    int16_t left[80], right[80];
    memo_mix_t mix = {0};
    for (size_t i = 0; i < 80; ++i) {
        left[i] = i % 2 ? -4000 : 4000;
        right[i] = left[i];
    }
    memo_meter_t level = memo_capture_mix(&mix, left, right, 80);
    assert(level.level > 50 && !level.clipping && mix.right_weight == 128);
    for (size_t i = 0; i < 80; ++i) assert(left[i] == right[i]);

    mix = (memo_mix_t){0};
    for (size_t i = 0; i < 80; ++i) left[i] = -right[i];
    level = memo_capture_mix(&mix, left, right, 80);
    assert(level.level > 50 && !level.clipping && mix.right_weight == 0);
    for (size_t i = 0; i < 80; ++i) assert(left[i] == -right[i]);

    mix = (memo_mix_t){0};
    for (size_t i = 0; i < 80; ++i) left[i] = i % 2 ? INT16_MIN : INT16_MAX;
    level = memo_capture_mix(&mix, left, right, 80);
    assert(level.clipping && mix.right_weight == 256);
    for (size_t i = 0; i < 80; ++i) assert(left[i] == right[i]);

    memset(left, 0, sizeof(left));
    level = memo_capture_mix(&mix, left, right, 80);
    assert(level.level > 50 && !level.clipping);
    for (size_t i = 0; i < 80; ++i) assert(left[i] == right[i]);

    memset(left, 0, sizeof(left));
    memset(right, 0, sizeof(right));
    level = memo_capture_mix(&mix, left, right, 80);
    assert(level.level == 0 && !level.clipping);
}

/* A small level change near an 8:1 imbalance used to switch a whole
   syllable between equal mixing and a single microphone. */
static void recording_balance(void)
{
    static const int louder[] = {3500, 4000, 4500};
    int16_t left[64], right[64];
    for (int side = 0; side < 2; ++side) {
        memo_mix_t mix = {0};
        unsigned previous_quiet_weight = 128;
        for (size_t level = 0; level < sizeof(louder) / sizeof(louder[0]); ++level) {
            for (size_t i = 0; i < 64; ++i) {
                int sign = i % 2 ? 1 : -1;
                left[i] = sign * (side == 0 ? louder[level] : 500);
                right[i] = sign * (side == 1 ? louder[level] : 500);
            }
            memo_recording_mix(&mix, left, right, 64);
            unsigned quiet_weight = side == 0 ? mix.right_weight : 256 - mix.right_weight;
            assert(quiet_weight > 0 && quiet_weight < previous_quiet_weight);
            assert(previous_quiet_weight - quiet_weight < 64);
            previous_quiet_weight = quiet_weight;
        }
    }
}

static FILE *open_file(const char *directory, const char *name, const char *mode)
{
    char path[160];
    assert(snprintf(path, sizeof(path), "%s/%s", directory, name) < (int)sizeof(path));
    FILE *file = fopen(path, mode);
    assert(file);
    return file;
}

static void assert_contents(FILE *file, const void *expected, size_t size)
{
    assert(size <= 80);
    unsigned char actual[80];
    assert(fread(actual, 1, size, file) == size && !memcmp(expected, actual, size));
    assert(fgetc(file) == EOF && !ferror(file));
}

static void check_memo(const char *directory, const char *name, const void *pcm, uint32_t count)
{
    FILE *file = open_file(directory, name, "rb");
    uint32_t bytes = 0;
    assert(memo_archive_read_header(file, &bytes) && bytes == count);
    assert_contents(file, pcm, count);
    assert(fclose(file) == 0);
}

static void storage(const char *root)
{
    char occupied[160], directory[160], staged[160], published[160], identity[160];
    assert(snprintf(occupied, sizeof(occupied), "%s/existing", root) < (int)sizeof(occupied));
    assert(snprintf(directory, sizeof(directory), "%s/DAYMEMOS", root) < (int)sizeof(directory));
    assert(snprintf(staged, sizeof(staged), "%s/N0000001.TMP", directory) < (int)sizeof(staged));
    assert(snprintf(published, sizeof(published), "%s/N0000001.WAV", directory) < (int)sizeof(published));
    assert(snprintf(identity, sizeof(identity), "%s/VOICE.ID", occupied) < (int)sizeof(identity));
    assert(memo_archive_open(directory, false) == MEMO_ARCHIVE_ABSENT);
    assert(access(directory, F_OK) != 0);

    static const char personal[] = "Do not replace my file.\n";
    assert(mkdir(occupied, 0700) == 0);
    FILE *file = open_file(occupied, "personal.txt", "wb");
    assert(fwrite(personal, 1, sizeof(personal), file) == sizeof(personal));
    assert(fclose(file) == 0);
    assert(memo_archive_open(occupied, true) == MEMO_ARCHIVE_OCCUPIED);
    assert(access(identity, F_OK) != 0);
    file = open_file(occupied, "personal.txt", "rb");
    assert_contents(file, personal, sizeof(personal));
    assert(fclose(file) == 0);

    assert(memo_archive_open(directory, true) == MEMO_ARCHIVE_READY);
    assert(memo_archive_open(directory, false) == MEMO_ARCHIVE_READY);
    const unsigned char pcm[] = {1, 2, 3, 4, 5, 6, 7};
    int number = 0;
    file = memo_archive_begin(directory, 0, &number);
    assert(file && number == 1);
    assert(fwrite(pcm, 1, sizeof(pcm), file) == sizeof(pcm));
    assert(fclose(file) == 0); /* Capture stopped before WAV publication. */
    unsigned recovered = 0;
    assert(memo_archive_recover(directory, &recovered) && recovered == 1);
    check_memo(directory, "N0000001.WAV", pcm, 6);
    assert(memo_archive_recover(directory, &recovered) && recovered == 0);

    /* Power loss after syncing the final header but before publishing it. */
    assert(rename(published, staged) == 0);
    assert(memo_archive_recover(directory, &recovered) && recovered == 1);
    check_memo(directory, "N0000001.WAV", pcm, 6);

    file = memo_archive_begin(directory, 0, &number);
    assert(file && number == 2);
    assert(fwrite(pcm, 1, 6, file) == 6);
    FILE *collision = open_file(directory, "N0000002.WAV", "wb");
    assert(fwrite(personal, 1, sizeof(personal), collision) == sizeof(personal));
    assert(fclose(collision) == 0);
    assert(!memo_archive_finish(directory, file, number, 6));
    assert(memo_archive_recover(directory, &recovered) && recovered == 0);
    collision = open_file(directory, "N0000002.WAV", "rb");
    assert_contents(collision, personal, sizeof(personal));
    assert(fclose(collision) == 0);
    file = open_file(directory, "N0000002.TMP", "rb");
    uint32_t count;
    assert(memo_archive_read_header(file, &count) && count == 0);
    assert_contents(file, pcm, 6);
    assert(fclose(file) == 0);

    /* A generic WAV that happens to use our temporary filename stays intact. */
    file = open_file(directory, "N0000003.TMP", "wb");
    static const char unrelated[] = "PCM with no Daylight tag.";
    memo_wav_t marker = memo_wav_header(sizeof(unrelated));
    assert(fwrite(&marker, sizeof(marker), 1, file) == 1);
    assert(fwrite(unrelated, 1, sizeof(unrelated), file) == sizeof(unrelated));
    assert(fclose(file) == 0);
    assert(memo_archive_recover(directory, &recovered) && recovered == 0);
    file = open_file(directory, "N0000003.TMP", "rb");
    memo_wav_t inspect;
    assert(fread(&inspect, sizeof(inspect), 1, file) == 1 && !memcmp(&inspect, &marker, sizeof(marker)));
    assert_contents(file, unrelated, sizeof(unrelated));
    assert(fclose(file) == 0);

    file = memo_archive_begin(directory, 0, &number);
    assert(file && number == 4);
    assert(fwrite(pcm, 1, 6, file) == 6);
    assert(memo_archive_finish(directory, file, number, 6));
    check_memo(directory, "N0000004.WAV", pcm, 6);
    assert(memo_archive_recover(directory, &recovered) && recovered == 0);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    alarm_priority();
    mix_inputs();
    assert(memo_recording_selftest());
    recording_balance();
    storage(argv[1]);
    return 0;
}
