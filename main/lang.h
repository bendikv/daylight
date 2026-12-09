#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The language of the screen: English or Russian.

   Every text a person reads is written in English where it is used and
   passed through tr(), which gives the Russian for it when that is the
   language chosen in Settings. The Russian is kept in tools/lang/ru.po, one
   entry for each English text; tools/lang.py checks that none is missing,
   that the two ask for the same values in the same order, and that the fonts
   can draw it, and writes main/lang_ru.c.

       kit_label(page, 12, 8, tr("Voice notes"), KIT_BODY, KIT_PAPER);
       snprintf(line, sizeof(line), tr("%u of %u KB"), done, all);
       snprintf(line, sizeof(line), tr_n(count, "%u file", "%u files"), count);

   A text in a table cannot be passed through a function there: N_() marks it
   for the tool, and tr() is called where the table is read.

       static const char *const levels[] = {N_("Off"), N_("Quiet"), N_("Normal")};
       ... tr(levels[n]) ...

   What comes from outside is never translated: the names of files, networks
   and devices, what was typed, and everything said over the USB port. */

typedef enum { LANG_ENGLISH, LANG_RUSSIAN, LANGS } lang_t;

/* Reads the choice that was kept. Until then the language is English. */
void lang_init(void);
lang_t lang(void);
/* Chooses and keeps it. What is on the screen has to be built again. */
void lang_set(lang_t language);
/* A language in its own words: "English", "Русский". */
const char *lang_name(lang_t language);

/* english in the language of the screen; english itself when that is English
   or the text is not one the Russian has. Safe from any thread. The result
   lasts as long as the firmware runs. The compiler checks a printf's values
   against the English, and tools/lang.py checks the Russian against that. */
const char *tr(const char *english) __attribute__((format_arg(1)));
/* The form for a count: "1 file", "2 files"; Russian has three ("1 файл",
   "2 файла", "5 файлов"). The count itself is still for the caller to print. */
const char *tr_n(unsigned long count, const char *one, const char *many) __attribute__((format_arg(2), format_arg(3)));
/* The same English said another way in one place, where the usual Russian
   does not fit or does not suit: tr_at("action", "Library"). Without a Russian
   of its own for that place it is tr(english). */
const char *tr_at(const char *place, const char *english) __attribute__((format_arg(2)));
#define N_(text) text

/* Letters without regard to case, in English and Russian (strcasecmp knows
   only English). Order is by letter: "ёж" comes after "яма". */
int lang_compare(const char *a, const char *b);
bool lang_starts(const char *text, const char *start);
bool lang_contains(const char *text, const char *part);

/* For the tests: called with every text tr() was asked for and did not have,
   while the language is Russian. NULL: nobody. */
void lang_on_missing(void (*report)(const char *english));
/* The rules above, on any machine. */
bool lang_selftest(char *message, size_t capacity);

/* ---- written by tools/lang.py ---- */
typedef struct { const char *english, *text; } lang_line_t;
typedef struct { const char *english, *form[3]; } lang_count_t;
extern const lang_line_t lang_ru_lines[];
extern const unsigned lang_ru_line_count;
extern const lang_count_t lang_ru_counts[];
extern const unsigned lang_ru_count_count;

#ifdef __cplusplus
}
#endif
