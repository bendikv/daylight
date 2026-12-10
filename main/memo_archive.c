#include "memo_archive.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

_Static_assert(sizeof(memo_wav_t) == 44, "PCM WAV header");

enum { PATH_SIZE = 160 };
static const char marker[] = "Daylight Voice Notes v1\n";

/* Identify our temporary files even after the final WAV header is synced but
   before the rename. Standard readers skip the JUNK metadata chunk. */
typedef struct {
    uint8_t format[36];
    char junk[4]; uint32_t junk_bytes;
    char origin[8];
    char data[4]; uint32_t bytes;
} card_wav_t;

_Static_assert(sizeof(card_wav_t) == 60, "SD PCM WAV header");

memo_wav_t memo_wav_header(uint32_t bytes)
{
    return (memo_wav_t){
        .riff = {'R', 'I', 'F', 'F'}, .riff_size = 36 + bytes,
        .wave_fmt = {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '},
        .fmt_size = 16, .encoding = 1, .channels = 1,
        .rate = MEMO_RATE, .byte_rate = 2 * MEMO_RATE, .alignment = 2, .bits = 16,
        .data = {'d', 'a', 't', 'a'}, .bytes = bytes,
    };
}

bool memo_wav_valid(memo_wav_t header)
{
    memo_wav_t expected = memo_wav_header(header.bytes);
    return memcmp(&header, &expected, sizeof(header)) == 0;
}

static card_wav_t card_wav_header(uint32_t bytes)
{
    memo_wav_t base = memo_wav_header(bytes);
    base.riff_size = sizeof(card_wav_t) - 8 + bytes;
    card_wav_t header = {
        .junk = {'J', 'U', 'N', 'K'}, .junk_bytes = 8,
        .origin = {'D', 'L', 'M', 'E', 'M', 'O', '0', '1'},
        .data = {'d', 'a', 't', 'a'}, .bytes = bytes,
    };
    memcpy(header.format, &base, sizeof(header.format));
    return header;
}

bool memo_archive_read_header(FILE *file, uint32_t *bytes)
{
    card_wav_t header;
    if (fread(&header, sizeof(header), 1, file) != 1 || header.bytes > MEMO_CARD_BYTES || (header.bytes & 1))
        return false;
    card_wav_t expected = card_wav_header(header.bytes);
    if (memcmp(&header, &expected, sizeof(header))) return false;
    *bytes = header.bytes;
    return true;
}

memo_archive_state_t memo_archive_open(const char *directory, bool create)
{
    char identity[PATH_SIZE];
    if (snprintf(identity, sizeof(identity), "%s/VOICE.ID", directory) >= (int)sizeof(identity))
        return MEMO_ARCHIVE_IO;
    struct stat st;
    if (stat(directory, &st) == 0) {
        if (!S_ISDIR(st.st_mode)) return MEMO_ARCHIVE_OCCUPIED;
        FILE *file = fopen(identity, "rb");
        if (!file) return errno == ENOENT ? MEMO_ARCHIVE_OCCUPIED : MEMO_ARCHIVE_IO;
        char value[sizeof(marker)];
        size_t read = fread(value, 1, sizeof(value), file);
        bool ok = !ferror(file);
        fclose(file);
        if (!ok) return MEMO_ARCHIVE_IO;
        return read == sizeof(marker) - 1 && !memcmp(value, marker, read) ? MEMO_ARCHIVE_READY : MEMO_ARCHIVE_OCCUPIED;
    }
    if (errno != ENOENT) return MEMO_ARCHIVE_IO;
    if (!create) return MEMO_ARCHIVE_ABSENT;
    /* An existing directory is never adopted by creating a marker in it. */
    if (mkdir(directory, 0777) != 0) return MEMO_ARCHIVE_IO;
    int fd = open(identity, O_CREAT | O_EXCL | O_WRONLY, 0666);
    if (fd < 0) return MEMO_ARCHIVE_IO;
    bool ok = write(fd, marker, sizeof(marker) - 1) == sizeof(marker) - 1 && fsync(fd) == 0;
    return close(fd) == 0 && ok ? MEMO_ARCHIVE_READY : MEMO_ARCHIVE_IO;
}

static bool note_path(char out[PATH_SIZE], const char *directory, int number, const char *ext)
{
    int length = snprintf(out, PATH_SIZE, "%s/N%07d.%s", directory, number, ext);
    return length > 0 && length < PATH_SIZE;
}

static bool missing(const char *path)
{
    struct stat st;
    return stat(path, &st) != 0 && errno == ENOENT;
}

FILE *memo_archive_begin(const char *directory, int floor, int *number)
{
    for (int trial = floor + 1; trial <= MEMO_LAST_NUMBER; ++trial) {
        char pending[PATH_SIZE], final[PATH_SIZE];
        if (!note_path(pending, directory, trial, "TMP") || !note_path(final, directory, trial, "WAV")) return NULL;
        struct stat st;
        if (stat(final, &st) == 0) continue;
        if (errno != ENOENT) return NULL;
        int fd = open(pending, O_CREAT | O_EXCL | O_WRONLY, 0666);
        if (fd < 0 && errno == EEXIST) continue;
        if (fd < 0) return NULL;
        FILE *file = fdopen(fd, "wb");
        if (!file) { close(fd); return NULL; }
        card_wav_t header = card_wav_header(0);
        if (fwrite(&header, sizeof(header), 1, file) != 1) { fclose(file); return NULL; }
        *number = trial;
        return file;
    }
    return NULL;
}

bool memo_archive_finish(const char *directory, FILE *file, int number, uint32_t bytes)
{
    char pending[PATH_SIZE], final[PATH_SIZE];
    bool named = note_path(pending, directory, number, "TMP") && note_path(final, directory, number, "WAV");
    if (bytes == 0) return fclose(file) == 0 && named && unlink(pending) == 0;
    card_wav_t header = card_wav_header(bytes);
    bool ok = bytes <= MEMO_CARD_BYTES && !(bytes & 1) && named && missing(final) &&
              fseek(file, 0, SEEK_SET) == 0 && fwrite(&header, sizeof(header), 1, file) == 1 &&
              fflush(file) == 0 && fsync(fileno(file)) == 0;
    if (fclose(file) != 0 || !ok) return false;
#ifdef ESP_PLATFORM
    /* FAT also refuses to rename over an existing destination. */
    return rename(pending, final) == 0;
#else
    if (link(pending, final) != 0) return false;
    (void)unlink(pending);
    return true;
#endif
}

static int pending_number(const char *name)
{
    if (strlen(name) != 12 || (*name != 'N' && *name != 'n') || strcasecmp(name + 8, ".tmp")) return 0;
    int number = 0;
    for (int i = 1; i < 8; ++i) {
        if (name[i] < '0' || name[i] > '9') return 0;
        number = number * 10 + name[i] - '0';
    }
    return number;
}

static bool recover_file(const char *directory, int number, unsigned *saved)
{
    char pending[PATH_SIZE], final[PATH_SIZE];
    if (!note_path(pending, directory, number, "TMP") || !note_path(final, directory, number, "WAV")) return false;
    /* A conflicting WAV wins. Leave the temporary file for manual review. */
    if (!missing(final)) return true;
    struct stat info;
    if (stat(pending, &info) != 0 || !S_ISREG(info.st_mode)) return true;
    if (info.st_size <= (off_t)sizeof(card_wav_t) || info.st_size > (off_t)sizeof(card_wav_t) + MEMO_CARD_BYTES)
        return true;
    FILE *file = fopen(pending, "rb+");
    if (!file) return false;
    uint32_t declared;
    if (!memo_archive_read_header(file, &declared)) {
        bool readable = !ferror(file);
        fclose(file);
        return readable;
    }
    uint32_t bytes = info.st_size - sizeof(card_wav_t);
    if (bytes & 1) {
        --bytes;
        if (!bytes) { fclose(file); return true; }
        if (ftruncate(fileno(file), sizeof(card_wav_t) + bytes) != 0) { fclose(file); return false; }
    }
    if (!memo_archive_finish(directory, file, number, bytes)) return false;
    ++*saved;
    return true;
}

bool memo_archive_recover(const char *directory, unsigned *saved)
{
    *saved = 0;
    /* Finish one file at a time and restart iteration after each rename. FAT
       directory entries can move when a file's extension changes. */
    for (;;) {
        DIR *dir = opendir(directory);
        if (!dir) return false;
        bool ok = true;
        unsigned before = *saved;
        for (;;) {
            errno = 0;
            const struct dirent *item = readdir(dir);
            if (!item) { ok = errno == 0; break; }
            int number = pending_number(item->d_name);
            if (!number) continue;
            ok = recover_file(directory, number, saved);
            if (!ok || *saved != before) break;
        }
        closedir(dir);
        if (!ok || *saved == before) return ok;
    }
}
