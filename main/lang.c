#include "lang.h"
#include "settings.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static atomic_int chosen = LANG_ENGLISH;
static void (*missing)(const char *);

void lang_init(void)
{
    int32_t kept = settings_int("daylight", "lang_v1", LANG_ENGLISH);
    atomic_store(&chosen, kept == LANG_RUSSIAN ? LANG_RUSSIAN : LANG_ENGLISH);
}
lang_t lang(void) { return (lang_t)atomic_load(&chosen); }
void lang_set(lang_t language)
{
    if (language >= LANGS) language = LANG_ENGLISH;
    if (language == lang()) return;
    atomic_store(&chosen, language);
    settings_set_int("daylight", "lang_v1", language);
}
const char *lang_name(lang_t language) { return language == LANG_RUSSIAN ? "Русский" : "English"; }
void lang_on_missing(void (*report)(const char *english)) { missing = report; }

/* Both tables are in the order strcmp gives their English. */
static const char *found(const char *english)
{
    for (unsigned low = 0, high = lang_ru_line_count; low < high;) {
        unsigned middle = (low + high) / 2;
        int order = strcmp(english, lang_ru_lines[middle].english);
        if (!order) return lang_ru_lines[middle].text;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return NULL;
}
const char *tr(const char *english)
{
    if (!english || !*english || lang() != LANG_RUSSIAN) return english;
    const char *russian = found(english);
    if (!russian && missing) missing(english);
    return russian ? russian : english;
}
/* A place's own Russian is kept under "place\004english". */
const char *tr_at(const char *place, const char *english)
{
    if (!english || !*english || lang() != LANG_RUSSIAN) return english;
    char key[96];
    int length = snprintf(key, sizeof(key), "%s\004%s", place, english);
    const char *russian = length > 0 && length < (int)sizeof(key) ? found(key) : NULL;
    return russian ? russian : tr(english);
}
const char *tr_n(unsigned long count, const char *one, const char *many)
{
    if (lang() != LANG_RUSSIAN) return count == 1 ? one : many;
    /* 1, 21, 31: the first; 2 to 4, 22 to 24: the second; 0, 5 to 20, 25: the third. */
    unsigned long ones = count % 10, tens = count % 100;
    int form = ones == 1 && tens != 11 ? 0 : ones >= 2 && ones <= 4 && (tens < 12 || tens > 14) ? 1 : 2;
    for (unsigned low = 0, high = lang_ru_count_count; low < high;) {
        unsigned middle = (low + high) / 2;
        int order = strcmp(one, lang_ru_counts[middle].english);
        if (!order) return lang_ru_counts[middle].form[form];
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    if (missing) missing(one);
    return count == 1 ? one : many;
}

/* The next letter of UTF-8 text as a small letter, and how many bytes it took.
   Anything that is not a letter of the two alphabets is itself. */
static uint32_t letter(const unsigned char *s, size_t *bytes)
{
    uint32_t c = s[0];
    *bytes = 1;
    if (c >= 'A' && c <= 'Z') return c + 32;
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        c = (c & 0x1F) << 6 | (s[1] & 0x3F);
        *bytes = 2;
        if (c >= 0x410 && c <= 0x42F) return c + 0x20; /* А to Я */
        if (c >= 0x400 && c <= 0x40F) return c + 0x50; /* Ё and the letters beside it */
    }
    return c;
}
static int compare(const char *a, const char *b, bool whole)
{
    const unsigned char *x = (const unsigned char *)a, *y = (const unsigned char *)b;
    while (*y) {
        size_t m, n;
        uint32_t p = letter(x, &m), q = letter(y, &n);
        if (p != q) return p < q ? -1 : 1;
        x += m;
        y += n;
    }
    return whole && *x ? 1 : 0;
}
int lang_compare(const char *a, const char *b) { return compare(a, b, true); }
bool lang_starts(const char *text, const char *start) { return !compare(text, start, false); }
bool lang_contains(const char *text, const char *part)
{
    if (!*part) return true;
    for (const unsigned char *s = (const unsigned char *)text; *s; ++s)
        if ((*s & 0xC0) != 0x80 && lang_starts((const char *)s, part)) return true;
    return false;
}

bool lang_selftest(char *message, size_t capacity)
{
#define FAIL(text) return snprintf(message, capacity, "%s", text), atomic_store(&chosen, before), missing = told, false
    int before = atomic_load(&chosen);
    void (*told)(const char *) = missing; /* the test asks for a text nobody translated: no news */
    missing = NULL;
    for (unsigned n = 1; n < lang_ru_line_count; ++n)
        if (strcmp(lang_ru_lines[n - 1].english, lang_ru_lines[n].english) >= 0) FAIL("The Russian texts are out of order");
    for (unsigned n = 1; n < lang_ru_count_count; ++n)
        if (strcmp(lang_ru_counts[n - 1].english, lang_ru_counts[n].english) >= 0) FAIL("The Russian counts are out of order");
    static const char unknown[] = "A text nobody translated";
    atomic_store(&chosen, LANG_ENGLISH);
    if (tr("Settings") == NULL || strcmp(tr("Settings"), "Settings") || tr(unknown) != unknown || tr(NULL) || strcmp(tr_n(1, "%u file", "%u files"), "%u file") ||
        strcmp(tr_n(2, "%u file", "%u files"), "%u files"))
        FAIL("English is not left as it is");
    atomic_store(&chosen, LANG_RUSSIAN);
    if (strcmp(tr("Settings"), "Настройки") || tr(unknown) != unknown || tr("") [0]) FAIL("Russian: a text");
    if (strcmp(tr_at("nowhere", "Settings"), "Настройки") || tr_at("nowhere", unknown) != unknown) FAIL("Russian: a text in a place without its own");
    static const struct { unsigned long count; const char *text; } files[] = {
        {0, "%u файлов"}, {1, "%u файл"}, {2, "%u файла"}, {4, "%u файла"}, {5, "%u файлов"}, {11, "%u файлов"}, {12, "%u файлов"},
        {14, "%u файлов"}, {21, "%u файл"}, {22, "%u файла"}, {25, "%u файлов"}, {101, "%u файл"}, {111, "%u файлов"}, {1002, "%u файла"}};
    for (unsigned n = 0; n < sizeof(files) / sizeof(*files); ++n)
        if (strcmp(tr_n(files[n].count, "%u file", "%u files"), files[n].text)) FAIL("Russian: the form for a count");
    atomic_store(&chosen, before);
    if (lang_compare("ПРИВЕТ", "привет") || lang_compare("Ёлка", "ёлка") || lang_compare("Notes", "NOTES") || lang_compare("абв", "абг") >= 0 ||
        lang_compare("б", "а") <= 0 || lang_compare("ab", "a") <= 0 || lang_compare("a", "ab") >= 0 || !lang_contains("Список покупок", "ПОКУП") ||
        lang_contains("Список", "покуп") || !lang_contains("Read me.txt", "ME.T") || !lang_starts("Заметки", "зам") || lang_starts("Заметки", "мет") ||
        !lang_contains("x", ""))
        FAIL("Letters without regard to case");
    missing = told;
    snprintf(message, capacity, "lang texts=%u counts=%u", lang_ru_line_count, lang_ru_count_count);
    return true;
#undef FAIL
}
