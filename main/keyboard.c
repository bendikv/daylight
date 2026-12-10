#include "keyboard.h"
#include "lang.h"
#include "settings.h"
#include "kit.h"
#include "pixel_font.h"
#include "touch_input.h"
#include <stdio.h>
#include <string.h>

enum { SHIFT = KEYBOARD_SHIFT, ERASE = KEYBOARD_ERASE, SYMBOLS = KEYBOARD_SYMBOLS, MORE = KEYBOARD_MORE,
       LETTERS = KEYBOARD_LETTERS, ENTER = KEYBOARD_ENTER, LEFT = KEYBOARD_LEFT, RIGHT = KEYBOARD_RIGHT,
       LANGUAGE = KEYBOARD_LANGUAGE };
/* A row is 20 units of 16 pixels. Letters take two units, so ten fill the
   screen. The Russian page has eleven letters to a row: 22 units of 14. */
enum { UNIT = 16, UNITS = 20, WIDTH = UNIT * UNITS, RUSSIAN_UNIT = 14, RUSSIAN_UNITS = 22, ROWS = 4, MOST_KEYS = 40, BAR = 30 };
enum { HOLD_MS = 380, REPEAT_AFTER_MS = 420, REPEAT_MS = 80, FAST_AFTER_MS = 1600, FAST_MS = 35,
       CURSOR_STEP = 10, LEAVE = 14 };
enum { PAGE_LETTERS, PAGE_URL, PAGE_RUSSIAN, PAGE_SYMBOLS, PAGE_MORE, PAGE_PADS };

typedef struct {
    const char *keys;
    const uint8_t *spans; /* one per key, or NULL when every key takes `span` */
    uint8_t span;
} row_t;
typedef struct { row_t rows[ROWS]; } page_t;

/* Commands are written in octal so a following digit is never read as part of them. */
#define WIDE(...) (const uint8_t[]){__VA_ARGS__}
#define THIRD_ROW(keys) {"\001" keys "\002", WIDE(3, 2, 2, 2, 2, 2, 2, 2, 3), 0}
#define SYMBOL_THIRD {"\004*\"':;!?\002", WIDE(3, 2, 2, 2, 2, 2, 2, 2, 3), 0}
#define BOTTOM(first) {first ", .\006", WIDE(3, 2, 8, 2, 5), 0}
/* A key is one byte. The Russian page's keys are the letters' numbers in
   Windows-1251, where capitals are 32 below small letters as in ASCII;
   spell() turns a key into the text it types. */
#define RU_TOP "\351\366\363\352\345\355\343\370\371\347\365"
#define RU_MIDDLE "\364\373\342\340\357\360\356\353\344\346\375"
#define RU_LOW "\377\367\361\354\350\362\374\341\376"
enum { RU_A = 0xE0, RU_YA = 0xFF, RU_YO = 0xB8, RU_CAPITAL_YO = 0xA8, RU_NUMERO = 0xB9, RU_OPEN = 0xAB, RU_CLOSE = 0xBB };
#define PAD(...) {{{"123\007", NULL, 5}, {"456\010", NULL, 5}, {"789\002", NULL, 5}, __VA_ARGS__}}
static const page_t pages[] = {
    [PAGE_LETTERS] = {{{"qwertyuiop", NULL, 2}, {"asdfghjkl", NULL, 2}, THIRD_ROW("zxcvbnm"),
                       {"\003\011, .\006", WIDE(3, 2, 2, 7, 2, 4), 0}}},
    [PAGE_RUSSIAN] = {{{RU_TOP, NULL, 2}, {RU_MIDDLE, NULL, 2}, {"\001" RU_LOW "\002", NULL, 2},
                       {"\003\011, .\006", WIDE(3, 2, 2, 9, 2, 4), 0}}},
    [PAGE_URL] = {{{"qwertyuiop", NULL, 2}, {"asdfghjkl", NULL, 2}, THIRD_ROW("zxcvbnm"),
                   {"\003/-.:\006", WIDE(3, 3, 3, 3, 3, 5), 0}}},
    [PAGE_SYMBOLS] = {{{"1234567890", NULL, 2}, {"@#$%&-+()", NULL, 2}, SYMBOL_THIRD, BOTTOM("\005")}},
    [PAGE_MORE] = {{{"~`|^={}[]\\", NULL, 2}, {"_/<>&-+()", NULL, 2}, SYMBOL_THIRD, BOTTOM("\005")}},
    [PAGE_PADS + 0] = PAD({"0\006", WIDE(15, 5), 0}),    /* KEYS_DIGITS */
    [PAGE_PADS + 1] = PAD({"-0.\006", NULL, 5}),         /* KEYS_NUMBER */
    [PAGE_PADS + 2] = PAD({".0\006", WIDE(5, 10, 5), 0}),/* KEYS_ADDRESS */
    [PAGE_PADS + 3] = PAD({":0\006", WIDE(5, 10, 5), 0}),/* KEYS_TIME */
    [PAGE_PADS + 4] = PAD({"-0\006", WIDE(5, 10, 5), 0}),/* KEYS_DATE */
    [PAGE_PADS + 5] = {{{"123+(", NULL, 4}, {"456-)", NULL, 4}, {"789*\002", NULL, 4}, {".0%/\006", NULL, 4}}},
    [PAGE_PADS + 6] = {{{"123ab", NULL, 4}, {"456cd", NULL, 4}, {"789ef", NULL, 4}, {"0\002\006", WIDE(8, 6, 6), 0}}},
    [PAGE_PADS + 7] = {{{"123+", NULL, 5}, {"456-", NULL, 5}, {"789\002", NULL, 5}, {":0\006", WIDE(5, 10, 5), 0}}},
};
/* Key, then the character a hold types. Only the letter pages use these. */
static const char holds[] = "q1w2e3r4t5y6u7i8o9p0a@s#d$f%g&h-j+k(l)z*x\"c'v:b;n!m?,_./-_/\\:;";
/* The Russian page: key, what a hold types, and what a longer hold types (a
   space when nothing). The letters without a key of their own come first. */
static const char russian_holds[] =
    "\3511 \3662 \3633 \3524 \345\2705\3556 \3437 \3708 \3719 \3470 \365\271 \364@ \373# \342$ \340% \357& \360- \356+ \353( \344) \346\253 \375\273 \377* \367\" \361' \354: \350; \362! \374\372 \341? \376/ ";

typedef struct {
    int16_t x, width, from, to; /* drawn span, then the wider span that is touched */
    uint8_t row, code;
} cell_t;

static struct {
    lv_obj_t *root, *anchor, *input, *grid, *title, *count, *bubble, *reveal;
    lv_timer_t *timer;
    keyboard_done_t done;
    void *context;
    keyboard_kind_t kind;
    bool secret, multiline, noticed, automatic;
    uint8_t page, shift; /* shift: 0 off, 1 next letter, 2 locked */
    uint8_t letters;     /* the letter page to come back to from the symbols */
    uint8_t keys, pitch;
    int8_t held;
    uint8_t alternate; /* 0 the key itself, 1 its held character, 2 the one after a longer hold */
    bool dragging, moved;
    uint32_t since, repeated;
    int drag_x;
    size_t limit;
    char name[48];
    cell_t cells[MOST_KEYS];
} kb = {.held = -1};

static bool is_letter_page(uint8_t page) { return page <= PAGE_RUSSIAN; }
static bool is_pad(uint8_t page) { return page >= PAGE_PADS; }
/* The language of the letters, kept across restarts: 0 English, 1 Russian. */
static int8_t language = -1;
static bool russian(void)
{
    if (language < 0) language = settings_int("dl_keys", "lang_v1", 0) == 1;
    return language == 1;
}
void keyboard_letters(bool in_russian)
{
    if (russian() == in_russian) return;
    language = in_russian;
    settings_set_int("dl_keys", "lang_v1", language);
}
static uint8_t home_page(keyboard_kind_t kind)
{
    if (kind == KEYS_URL) return PAGE_URL;
    return kind >= KEYS_DIGITS ? (uint8_t)(PAGE_PADS + kind - KEYS_DIGITS) : PAGE_LETTERS;
}
/* What holding a key types: level 1 after a hold, level 2 after a longer one. 0 when nothing. */
static uint8_t held_character(uint8_t key, unsigned level)
{
    if (key >= 0x80) {
        for (const char *entry = russian_holds; *entry; entry += 3)
            if ((uint8_t)*entry == key) return level > 2 || entry[level] == ' ' ? 0 : (uint8_t)entry[level];
        return 0;
    }
    if (level != 1) return 0;
    for (const char *pair = holds; *pair; pair += 2)
        if ((uint8_t)*pair == key) return (uint8_t)pair[1];
    return 0;
}
static bool is_small_letter(uint8_t code)
{
    return (code >= 'a' && code <= 'z') || code >= RU_A || code == RU_YO;
}
/* The Unicode number of a key. */
static uint32_t unicode_of(uint8_t code)
{
    if (code < 0x80) return code;
    if (code >= 0xC0) return 0x410u + (code - 0xC0u);
    return code == RU_YO ? 0x451 : code == RU_CAPITAL_YO ? 0x401 : code == RU_NUMERO ? 0x2116 : code;
}
static uint8_t code_of(uint32_t unicode)
{
    if (unicode < 0x80) return (uint8_t)unicode;
    for (unsigned code = 0x80; code <= 0xFF; ++code)
        if (unicode_of((uint8_t)code) == unicode && (code >= 0xC0 || code == RU_YO || code == RU_CAPITAL_YO ||
                                                     code == RU_NUMERO || code == RU_OPEN || code == RU_CLOSE))
            return (uint8_t)code;
    return 0;
}
/* The text a key types, as UTF-8. */
static const char *spell(uint8_t code, char out[4])
{
    uint32_t u = unicode_of(code);
    if (u < 0x80) out[0] = (char)u, out[1] = 0;
    else if (u < 0x800) out[0] = (char)(0xC0 | u >> 6), out[1] = (char)(0x80 | (u & 0x3F)), out[2] = 0;
    else out[0] = (char)(0xE0 | u >> 12), out[1] = (char)(0x80 | (u >> 6 & 0x3F)), out[2] = (char)(0x80 | (u & 0x3F)), out[3] = 0;
    return out;
}
static unsigned arrange(uint8_t page, cell_t *cells)
{
    unsigned count = 0;
    const int unit = page == PAGE_RUSSIAN ? RUSSIAN_UNIT : UNIT, units = page == PAGE_RUSSIAN ? RUSSIAN_UNITS : UNITS;
    for (int r = 0; r < ROWS; ++r) {
        const row_t *row = &pages[page].rows[r];
        int keys = (int)strlen(row->keys), total = 0;
        for (int i = 0; i < keys; ++i) total += row->spans ? row->spans[i] : row->span;
        int x = (WIDTH - units * unit) / 2 + (units - total) * unit / 2;
        for (int i = 0; i < keys && count < MOST_KEYS; ++i) {
            cell_t *cell = &cells[count++];
            cell->code = (uint8_t)row->keys[i];
            cell->row = (uint8_t)r;
            cell->x = (int16_t)x;
            cell->width = (int16_t)((row->spans ? row->spans[i] : row->span) * unit);
            /* The ends of a short row reach the screen edge, so a touch beside
               'a' or 'l' still types it. */
            cell->from = (int16_t)(i ? x : 0);
            x += cell->width;
            cell->to = (int16_t)(i == keys - 1 ? WIDTH - 1 : x - 1);
        }
    }
    return count;
}
static void turn_to(uint8_t page)
{
    kb.page = page;
    if (page == PAGE_LETTERS || page == PAGE_RUSSIAN) kb.letters = page;
    kb.keys = (uint8_t)arrange(page, kb.cells);
    kb.held = -1;
    if (kb.grid) lv_obj_invalidate(kb.grid);
}
static int key_at(lv_point_t point)
{
    lv_area_t box;
    lv_obj_get_coords(kb.grid, &box);
    int x = point.x - box.x1, y = point.y - box.y1;
    if (y < -LEAVE) return -1;
    int row = y < 0 ? 0 : y / kb.pitch;
    if (row >= ROWS) row = ROWS - 1;
    if (x < 0) x = 0;
    if (x >= WIDTH) x = WIDTH - 1;
    for (int i = 0; i < kb.keys; ++i)
        if (kb.cells[i].row == row && x >= kb.cells[i].from && x <= kb.cells[i].to) return i;
    return -1;
}
static lv_area_t face_area(const cell_t *cell)
{
    lv_area_t box;
    lv_obj_get_coords(kb.grid, &box);
    return (lv_area_t){box.x1 + cell->x + 1, box.y1 + cell->row * kb.pitch + 1, box.x1 + cell->x + cell->width - 2,
                       box.y1 + (cell->row + 1) * kb.pitch - 2};
}
static uint8_t shown(uint8_t code)
{
    if (!kb.shift || !is_letter_page(kb.page) || !is_small_letter(code)) return code;
    return code == RU_YO ? RU_CAPITAL_YO : (uint8_t)(code - 32);
}

/* Drawing. The keys are one object: a page of 33 keys costs no extra objects
   and turning a page allocates nothing. */
static const uint8_t icons[][7] = {
    [SHIFT] = {0x08, 0x1c, 0x3e, 0x7f, 0x1c, 0x1c, 0x1c},
    [ERASE] = {0x00, 0x1f, 0x29, 0x45, 0x29, 0x1f, 0x00},
    [ENTER] = {0x01, 0x01, 0x11, 0x21, 0x7f, 0x20, 0x10},
    [LEFT] = {0x08, 0x10, 0x20, 0x7f, 0x20, 0x10, 0x08},
    [RIGHT] = {0x08, 0x04, 0x02, 0x7f, 0x02, 0x04, 0x08},
    [LANGUAGE] = {0x1c, 0x2a, 0x7f, 0x49, 0x7f, 0x2a, 0x1c}, /* a globe */
};
static void block(lv_layer_t *layer, int x, int y, int w, int h, int color)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_hex((uint32_t)color);
    dsc.bg_opa = LV_OPA_COVER;
    lv_area_t area = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(layer, &dsc, &area);
}
static void icon(lv_layer_t *layer, const uint8_t *rows, const lv_area_t *in, int color)
{
    int left = (in->x1 + in->x2 + 1) / 2 - 7, top = (in->y1 + in->y2 + 1) / 2 - 7;
    for (int r = 0; r < 7; ++r)
        for (int c = 0; c < 7; ++c) {
            if (!(rows[r] & (0x40 >> c))) continue;
            int run = 1;
            while (c + run < 7 && (rows[r] & (0x40 >> (c + run)))) ++run;
            block(layer, left + 2 * c, top + 2 * r, 2 * run, 2, color);
            c += run - 1;
        }
}
static void words(lv_layer_t *layer, const char *text, const lv_font_t *font, const lv_area_t *in, int color)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.text = text;
    dsc.font = font;
    dsc.color = lv_color_hex((uint32_t)color);
    lv_area_t area;
    area.x1 = (in->x1 + in->x2 + 1 - size.x) / 2 + 1;
    area.y1 = (in->y1 + in->y2 + 1 - size.y) / 2 + 1;
    area.x2 = area.x1 + size.x;
    area.y2 = area.y1 + size.y;
    lv_draw_label(layer, &dsc, &area);
}
static void draw_keys(lv_event_t *event)
{
    lv_layer_t *layer = lv_event_get_layer(event);
    const lv_area_t *clip = &layer->_clip_area;
    const bool letters = is_letter_page(kb.page), pad = is_pad(kb.page);
    for (int i = 0; i < kb.keys; ++i) {
        const cell_t *cell = &kb.cells[i];
        lv_area_t a = face_area(cell);
        if (a.x2 < clip->x1 || a.x1 > clip->x2 || a.y2 < clip->y1 || a.y1 > clip->y2) continue;
        const uint8_t code = cell->code;
        const bool down = i == kb.held, command = code < ' ';
        int fill = command ? KIT_PANEL : KIT_RAISED, ink = command ? KIT_MUTED : KIT_PAPER, edge = command ? KIT_RAISED : KIT_LINE;
        if (code == ENTER) fill = KIT_ROYAL, ink = KIT_PAPER, edge = KIT_DEEP;
        if (code == SHIFT && kb.shift == 1) fill = KIT_DEEP, ink = KIT_PAPER, edge = KIT_ROYAL;
        if (code == SHIFT && kb.shift == 2) fill = KIT_PAPER, ink = KIT_INK, edge = KIT_SKY;
        if (down) fill = KIT_YELLOW, ink = KIT_INK, edge = KIT_YELLOW;
        block(layer, a.x1, a.y1, a.x2 - a.x1 + 1, a.y2 - a.y1 + 1, fill);
        block(layer, a.x1, a.y2 - 1, a.x2 - a.x1 + 1, 2, edge);
        a.y2 -= 2;
        if (code == ' ') {
            /* The arrows say that the bar also moves the cursor. */
            int mid = (a.y1 + a.y2) / 2, tone = down ? KIT_INK : KIT_SKY;
            block(layer, a.x1 + 28, mid + 3, a.x2 - a.x1 - 55, 2, tone);
            block(layer, a.x1 + 28, mid - 1, 2, 4, tone);
            block(layer, a.x2 - 29, mid - 1, 2, 4, tone);
            lv_area_t tip = {a.x1 + 4, a.y1, a.x1 + 20, a.y2};
            words(layer, "<", &day_pixel_small, &tip, tone);
            tip.x1 = a.x2 - 20, tip.x2 = a.x2 - 4;
            words(layer, ">", &day_pixel_small, &tip, tone);
            /* Which letters these are, where both languages are offered. */
            if (kb.page == PAGE_LETTERS || kb.page == PAGE_RUSSIAN) {
                lv_area_t name = {a.x1, a.y1 + 2, a.x2, mid};
                words(layer, kb.page == PAGE_RUSSIAN ? "RU" : "EN", &day_pixel_small, &name, down ? KIT_INK : KIT_MUTED);
            }
        } else if (code == ENTER && !kb.multiline) words(layer, "OK", &day_pixel_body, &a, ink);
        else if (code == SYMBOLS) words(layer, "123", &day_pixel_body, &a, ink);
        else if (code == LETTERS) words(layer, kb.letters == PAGE_RUSSIAN ? "\xD0\xB0\xD0\xB1\xD0\xB2" : "abc", &day_pixel_body, &a, ink);
        else if (code == MORE) words(layer, kb.page == PAGE_MORE ? "123" : "=\\<", &day_pixel_body, &a, ink);
        else if (command) icon(layer, icons[code], &a, ink);
        else {
            char face[4];
            uint8_t extra = letters ? held_character(code, 1) : 0;
            /* A Russian key is four pixels narrower: its letter stands a little
               to the left and lower, clear of the character in the corner. */
            lv_area_t middle = a;
            if (extra && kb.page == PAGE_RUSSIAN) middle.x2 -= 6, middle.y1 += 4;
            words(layer, spell(shown(code), face), pad ? &day_pixel_title : &day_pixel_body, &middle, ink);
            if (extra) {
                lv_area_t corner = {a.x2 - 9, a.y1 + 1, a.x2 - 1, a.y1 + 11};
                words(layer, spell(extra, face), &day_pixel_small, &corner, down ? KIT_INK : KIT_SKY);
            }
        }
    }
}

/* What the field holds. */
static bool sentence_starts(void)
{
    const char *text = lv_textarea_get_text(kb.input);
    /* The cursor is counted in characters and the text in bytes. */
    uint32_t characters = lv_textarea_get_cursor_pos(kb.input);
    size_t at = 0;
    while (text[at] && characters) {
        ++at;
        if (((uint8_t)text[at] & 0xC0) != 0x80) --characters;
    }
    if (!at || text[at - 1] == '\n') return true;
    return at > 1 && text[at - 1] == ' ' && strchr(".!?", text[at - 2]);
}
static void show_title(void)
{
    if (!kb.noticed) return;
    kb.noticed = false;
    lv_label_set_text(kb.title, kb.name);
    lv_obj_set_style_text_color(kb.title, lv_color_hex(KIT_MUTED), 0);
    lv_label_set_long_mode(kb.title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(kb.title, 10);
    lv_obj_remove_flag(kb.count, LV_OBJ_FLAG_HIDDEN);
}
static void changed(lv_event_t *event)
{
    (void)event;
    if (!kb.input) return;
    const char *text = lv_textarea_get_text(kb.input);
    /* The limit is the room the app has, in bytes: a Russian letter takes two. */
    unsigned used = (unsigned)strlen(text);
    lv_label_set_text_fmt(kb.count, "%u/%u", used, (unsigned)kb.limit);
    lv_obj_set_style_text_color(kb.count, lv_color_hex(used >= kb.limit ? KIT_YELLOW : KIT_LINE), 0);
    if (kb.kind != KEYS_SENTENCE || kb.shift == 2) return;
    bool start = sentence_starts();
    uint8_t before = kb.shift;
    if (start && !kb.shift) kb.shift = 1, kb.automatic = true;
    else if (!start && kb.shift == 1 && kb.automatic) kb.shift = 0;
    if (before != kb.shift && is_letter_page(kb.page)) lv_obj_invalidate(kb.grid);
}
static void bubble(void)
{
    const cell_t *cell = kb.held >= 0 ? &kb.cells[kb.held] : NULL;
    if (!cell || cell->code <= ' ' || is_pad(kb.page)) {
        lv_obj_add_flag(kb.bubble, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    uint8_t held = kb.alternate ? held_character(cell->code, kb.alternate) : 0;
    char text[4];
    lv_obj_t *face = lv_obj_get_child(kb.bubble, 0);
    lv_label_set_text(face, spell(shown(held ? held : cell->code), text));
    lv_obj_set_style_bg_color(kb.bubble, lv_color_hex(held ? KIT_PAPER : KIT_YELLOW), 0);
    int x = cell->x + cell->width / 2 - 19;
    if (x < 0) x = 0;
    if (x > 320 - 38) x = 320 - 38;
    lv_obj_set_pos(kb.bubble, x, 240 - (ROWS - cell->row) * kb.pitch - 37);
    lv_obj_remove_flag(kb.bubble, LV_OBJ_FLAG_HIDDEN);
}
static void hold(int index)
{
    if (index == kb.held) return;
    lv_area_t area;
    if (kb.held >= 0) {
        area = face_area(&kb.cells[kb.held]);
        lv_obj_invalidate_area(kb.grid, &area);
    }
    kb.held = (int8_t)index;
    kb.alternate = 0;
    kb.since = kb.repeated = lv_tick_get();
    if (index >= 0) {
        area = face_area(&kb.cells[index]);
        lv_obj_invalidate_area(kb.grid, &area);
    }
    bubble();
}
static void finish(bool accepted)
{
    keyboard_done_t done = kb.done;
    void *context = kb.context;
    /* The app usually redraws from inside this call, which deletes the keyboard. */
    if (done) done(accepted ? lv_textarea_get_text(kb.input) : NULL, context);
}
/* Adds what a key types, unless the app has no room for it. */
static void add(uint8_t code)
{
    char text[4];
    spell(code, text);
    if (strlen(lv_textarea_get_text(kb.input)) + strlen(text) > kb.limit) return;
    lv_textarea_add_text(kb.input, text);
}
static void type(uint8_t code)
{
    show_title();
    switch (code) {
    case LANGUAGE:
        language = kb.page == PAGE_RUSSIAN ? 0 : 1;
        settings_set_int("dl_keys", "lang_v1", language);
        turn_to(language ? PAGE_RUSSIAN : PAGE_LETTERS);
        break;
    case SHIFT:
        kb.shift = kb.shift == 2 || (kb.shift == 1 && kb.automatic) ? 0 : (uint8_t)(kb.shift + 1);
        kb.automatic = false;
        lv_obj_invalidate(kb.grid);
        break;
    case ERASE: lv_textarea_delete_char(kb.input); break;
    case SYMBOLS: turn_to(PAGE_SYMBOLS); break;
    case MORE: turn_to(kb.page == PAGE_MORE ? PAGE_SYMBOLS : PAGE_MORE); break;
    case LETTERS: turn_to(kb.letters && !is_pad(home_page(kb.kind)) && kb.kind != KEYS_URL ? kb.letters : home_page(kb.kind)); break;
    case LEFT: lv_textarea_cursor_left(kb.input); break;
    case RIGHT: lv_textarea_cursor_right(kb.input); break;
    case ENTER:
        if (kb.multiline) lv_textarea_add_char(kb.input, '\n');
        else finish(true);
        break;
    default: {
        uint8_t c = shown(code);
        if (kb.shift == 1) {
            kb.shift = 0;
            lv_obj_invalidate(kb.grid);
        }
        add(c);
        break;
    }
    }
}
static bool repeats(uint8_t key);
static void tick(lv_timer_t *timer)
{
    if (kb.held < 0) {
        lv_timer_pause(timer);
        return;
    }
    uint8_t code = kb.cells[kb.held].code;
    uint32_t age = lv_tick_elaps(kb.since);
    if (repeats(code)) {
        if (age >= REPEAT_AFTER_MS && lv_tick_elaps(kb.repeated) >= (age >= FAST_AFTER_MS ? FAST_MS : REPEAT_MS)) {
            kb.repeated = lv_tick_get();
            type(code);
        }
    } else if (kb.alternate < 2 && !kb.dragging && age >= (kb.alternate + 1u) * HOLD_MS && is_letter_page(kb.page) &&
               held_character(code, kb.alternate + 1u)) {
        ++kb.alternate;
        bubble();
    }
}
static bool repeats(uint8_t key) { return key == ERASE || key == LEFT || key == RIGHT; }
static void touched(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    lv_indev_t *pointer = lv_indev_active();
    lv_point_t point = {0, 0};
    if (pointer) lv_indev_get_point(pointer, &point);
    if (code == LV_EVENT_PRESSED) {
        hold(key_at(point));
        if (kb.held < 0) return;
        uint8_t key = kb.cells[kb.held].code;
        kb.dragging = key == ' ';
        kb.moved = false;
        kb.drag_x = point.x;
        lv_timer_resume(kb.timer);
        /* These act at once, so holding them repeats without a first pause. */
        if (repeats(key)) type(key);
    } else if (code == LV_EVENT_PRESSING) {
        if (kb.held < 0) return;
        if (kb.dragging) {
            while (point.x - kb.drag_x >= CURSOR_STEP) kb.drag_x += CURSOR_STEP, kb.moved = true, lv_textarea_cursor_right(kb.input);
            while (kb.drag_x - point.x >= CURSOR_STEP) kb.drag_x -= CURSOR_STEP, kb.moved = true, lv_textarea_cursor_left(kb.input);
            return;
        }
        int now = key_at(point);
        /* A slide moves the press to the neighbour. Erase and the arrows
           have already acted, so sliding onto or off them ends the press. */
        if (now != kb.held)
            hold(repeats(kb.cells[kb.held].code) || (now >= 0 && repeats(kb.cells[now].code)) ? -1 : now);
    } else if (code == LV_EVENT_RELEASED) {
        int index = kb.held;
        if (index < 0) return;
        uint8_t key = kb.cells[index].code;
        uint8_t held = kb.alternate ? shown(held_character(key, kb.alternate)) : 0;
        bool skip = repeats(key) || (kb.dragging && kb.moved);
        hold(-1);
        kb.dragging = false;
        if (skip) return;
        if (held) {
            show_title();
            /* A held letter is a letter: Shift for one of them is used up. */
            if (kb.shift == 1 && held != held_character(key, kb.alternate)) kb.shift = 0, lv_obj_invalidate(kb.grid);
            add(held);
        } else type(key); /* may delete the keyboard: nothing after this line */
    } else if (kb.root) {
        hold(-1);
        kb.dragging = false;
    }
}

/* The bar above the field. */
enum { CANCEL, ACCEPT, REVEAL, CLEAR_VALUE };
static void bar_tap(lv_event_t *event)
{
    int id = (int)(intptr_t)lv_event_get_user_data(event);
    if (id == REVEAL) {
        bool masked = !lv_textarea_get_password_mode(kb.input);
        lv_textarea_set_password_mode(kb.input, masked);
        lv_label_set_text(lv_obj_get_child(kb.reveal, 0), masked ? tr("Show") : tr("Hide"));
    } else if (id == CLEAR_VALUE) lv_textarea_set_text(kb.input, "");
    else if (id == CANCEL) keyboard_cancel();
    else finish(true);
}
static lv_obj_t *plain(lv_obj_t *parent, int x, int y, int w, int h, int fill)
{
    return kit_box(parent, x, y, w, h, fill);
}
static lv_obj_t *caption(lv_obj_t *parent, int x, int y, const char *text, const lv_font_t *font, int color)
{
    return kit_label(parent, x, y, text, font, color);
}
static lv_obj_t *bar_button(int x, int w, const char *text, const lv_font_t *font, int fill, int id)
{
    lv_obj_t *button = plain(kb.root, x, 1, w, BAR - 2, fill);
    if (!button) return NULL;
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(button, lv_color_hex(fill == KIT_ROYAL ? KIT_DEEP : KIT_ROYAL), LV_STATE_PRESSED);
    lv_obj_set_style_border_side(button, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(button, 2, 0);
    lv_obj_set_style_border_color(button, lv_color_hex(fill == KIT_ROYAL ? KIT_DEEP : KIT_LINE), 0);
    lv_obj_t *label = caption(button, 0, 0, text, font, KIT_PAPER);
    if (label) lv_obj_center(label);
    ui_bind_tap(button, bar_tap, (void *)(intptr_t)id);
    return button;
}
static int text_width(const char *text, const lv_font_t *font)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

static void wipe(void)
{
    /* In password mode this is the real text, otherwise what is displayed. */
    volatile char *text = (volatile char *)lv_textarea_get_text(kb.input);
    while (*text) *text++ = 0;
}
static void root_gone(lv_event_t *event)
{
    if (lv_event_get_target(event) != kb.root) return;
    if (kb.secret && kb.input) wipe();
    if (kb.timer) lv_timer_delete(kb.timer);
    lv_obj_t *anchor = kb.anchor;
    memset(&kb, 0, sizeof(kb));
    kb.held = -1;
    if (anchor) lv_obj_delete(anchor);
}
static void owner_cleared(lv_event_t *event)
{
    if (lv_event_get_target(event) != kb.anchor) return;
    kb.anchor = NULL;
    if (kb.root) lv_obj_delete(kb.root);
}
void keyboard_close(void)
{
    if (kb.root) lv_obj_delete(kb.root);
}
bool keyboard_cancel(void)
{
    if (!kb.root) return false;
    if (kb.done) finish(false);
    else keyboard_close();
    return true;
}
bool keyboard_is_open(void) { return kb.root != NULL; }
const char *keyboard_text(void) { return kb.input ? lv_textarea_get_text(kb.input) : ""; }
void keyboard_message(const char *message)
{
    if (!kb.root || !message || !*message) return;
    kb.noticed = true;
    lv_obj_add_flag(kb.count, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_long_mode(kb.title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_height(kb.title, 22);
    lv_obj_set_style_text_color(kb.title, lv_color_hex(KIT_YELLOW), 0);
    lv_label_set_text(kb.title, message);
}

static lv_obj_t *build(lv_obj_t *owner, const keyboard_t *request, const char *value);
lv_obj_t *keyboard_open(lv_obj_t *owner, const keyboard_t *request)
{
    if (!owner || !request) {
        keyboard_close();
        return NULL;
    }
    /* An app may reopen the keyboard with the text it was just handed, which
       lives in the field about to be deleted. */
    char *carried = kb.root && request->value ? lv_strdup(request->value) : NULL;
    const char *value = carried ? carried : request->value;
    keyboard_close();
    lv_obj_t *field = build(owner, request, value);
    if (carried) {
        for (volatile char *c = carried; *c; ++c) *c = 0;
        lv_free(carried);
    }
    return field;
}
static lv_obj_t *build(lv_obj_t *owner, const keyboard_t *request, const char *value)
{
    const bool tall = request->multiline;
    const char *accept = request->accept && *request->accept ? request->accept : tr("Done");
    kb.kind = request->kind;
    kb.secret = request->secret;
    kb.multiline = tall;
    kb.done = request->done;
    kb.context = request->context;
    kb.limit = request->limit ? request->limit : 1;
    kb.pitch = tall ? 34 : 43;
    snprintf(kb.name, sizeof(kb.name), "%s", request->title ? request->title : "");

    /* The keyboard covers the app's header too, so it lives on the screen. This
       marker ties its life to the app's own page. */
    kb.anchor = lv_obj_create(owner);
    kb.root = kb.anchor ? plain(lv_obj_get_screen(owner), 0, 0, 320, 240, KIT_INK) : NULL;
    if (!kb.root) {
        if (kb.anchor) lv_obj_delete(kb.anchor);
        memset(&kb, 0, sizeof(kb));
        kb.held = -1;
        return NULL;
    }
    lv_obj_remove_style_all(kb.anchor);
    lv_obj_set_size(kb.anchor, 0, 0);
    lv_obj_add_flag(kb.anchor, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_IGNORE_LAYOUT | LV_OBJ_FLAG_FLOATING);
    lv_obj_remove_flag(kb.anchor, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(kb.anchor, owner_cleared, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(kb.root, root_gone, LV_EVENT_DELETE, NULL);
    /* Nothing under the keyboard may be touched through it. */
    lv_obj_add_flag(kb.root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(kb.root, LV_OBJ_FLAG_GESTURE_BUBBLE);

    const lv_font_t *accept_font = text_width(accept, &day_pixel_body) <= 92 ? &day_pixel_body : &day_pixel_small;
    int accept_width = text_width(accept, accept_font) + 18;
    if (accept_width < 62) accept_width = 62;
    int right = 318 - accept_width;
    bar_button(2, 54, tr("Cancel"), &day_pixel_small, KIT_RAISED, CANCEL);
    bar_button(right, accept_width, accept, accept_font, KIT_ROYAL, ACCEPT);
    if (kb.secret) {
        right -= 50;
        kb.reveal = bar_button(right, 48, tr("Show"), &day_pixel_small, KIT_RAISED, REVEAL);
    } else if (request->clear_button) {
        right -= 50;
        bar_button(right, 48, tr("Clear"), &day_pixel_small, KIT_RAISED, CLEAR_VALUE);
    }
    kb.title = caption(kb.root, 62, 4, kb.name, &day_pixel_small, KIT_MUTED);
    kb.count = caption(kb.root, 62, 16, "", &day_pixel_small, KIT_LINE);
    int top = 240 - ROWS * kb.pitch;
    kb.input = lv_textarea_create(kb.root);
    kb.grid = plain(kb.root, 0, top, 320, ROWS * kb.pitch, KIT_INK);
    kb.bubble = plain(kb.root, 0, 0, 38, 38, KIT_YELLOW);
    kb.timer = lv_timer_create(tick, 25, NULL);
    lv_obj_t *face = kb.bubble ? caption(kb.bubble, 0, 0, "", &day_pixel_title, KIT_INK) : NULL;
    if (!kb.title || !kb.count || !kb.input || !kb.grid || !face || !kb.timer || (kb.secret && !kb.reveal)) {
        keyboard_close();
        return NULL;
    }
    lv_timer_pause(kb.timer);
    lv_obj_set_width(kb.title, right - 66);
    lv_obj_set_height(kb.title, 10);
    lv_label_set_long_mode(kb.title, LV_LABEL_LONG_MODE_DOTS);

    lv_obj_remove_style_all(kb.input);
    lv_obj_set_pos(kb.input, 2, BAR + 1);
    lv_obj_set_size(kb.input, 316, top - BAR - 3);
    lv_obj_set_style_bg_color(kb.input, lv_color_hex(KIT_PANEL), 0);
    lv_obj_set_style_bg_opa(kb.input, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(kb.input, 1, 0);
    lv_obj_set_style_border_color(kb.input, lv_color_hex(KIT_LINE), 0);
    lv_obj_set_style_text_color(kb.input, lv_color_hex(KIT_PAPER), 0);
    lv_obj_set_style_text_color(kb.input, lv_color_hex(KIT_LINE), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_text_font(kb.input, tall ? &day_pixel_small : &day_pixel_body, 0);
    lv_obj_set_style_pad_hor(kb.input, 6, 0);
    lv_obj_set_style_pad_ver(kb.input, tall ? 4 : 7, 0);
    /* The cursor is a solid bar: nothing here has keyboard focus to blink for. */
    lv_obj_set_style_border_side(kb.input, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_set_style_border_width(kb.input, 2, LV_PART_CURSOR);
    lv_obj_set_style_border_color(kb.input, lv_color_hex(KIT_YELLOW), LV_PART_CURSOR);
    lv_obj_set_style_border_opa(kb.input, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_anim_duration(kb.input, 0, LV_PART_CURSOR);
    lv_obj_set_scrollbar_mode(kb.input, LV_SCROLLBAR_MODE_OFF);
    lv_textarea_set_one_line(kb.input, !tall);
    lv_obj_set_size(kb.input, 316, top - BAR - 3); /* one-line mode chose its own height */
    lv_textarea_set_max_length(kb.input, (uint32_t)kb.limit);
    if (request->hint) lv_textarea_set_placeholder_text(kb.input, request->hint);
    if (kb.secret) {
        lv_textarea_set_password_mode(kb.input, true);
        lv_textarea_set_password_bullet(kb.input, "*");
        lv_textarea_set_password_show_time(kb.input, 0);
    }
    lv_obj_add_event_cb(kb.input, changed, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_add_flag(kb.grid, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(kb.grid, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(kb.grid, draw_keys, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(kb.grid, touched, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(kb.grid, touched, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(kb.grid, touched, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(kb.grid, touched, LV_EVENT_PRESS_LOST, NULL);

    lv_obj_set_style_border_width(kb.bubble, 2, 0);
    lv_obj_set_style_border_color(kb.bubble, lv_color_hex(KIT_INK), 0);
    lv_obj_center(face);
    lv_obj_add_flag(kb.bubble, LV_OBJ_FLAG_HIDDEN);

    /* Letters start in the language used last, except where the text is a secret. */
    uint8_t first = home_page(kb.kind);
    turn_to(first == PAGE_LETTERS && russian() && !kb.secret ? PAGE_RUSSIAN : first);
    lv_textarea_set_text(kb.input, value ? value : "");
    changed(NULL);
    return kb.input;
}

bool keyboard_key_point(uint32_t key, lv_point_t *centre)
{
    if (!kb.root) return false;
    lv_obj_update_layout(kb.root);
    uint8_t wanted = code_of(key);
    for (int i = 0; wanted && i < kb.keys; ++i) {
        if (kb.cells[i].code != wanted) continue;
        lv_area_t area = face_area(&kb.cells[i]);
        centre->x = (area.x1 + area.x2) / 2;
        centre->y = (area.y1 + area.y2) / 2;
        return true;
    }
    return false;
}

/* Checks. */
static bool reaches(uint8_t first, uint8_t last, uint8_t wanted)
{
    cell_t cells[MOST_KEYS];
    for (uint8_t page = first; page <= last; ++page) {
        unsigned count = arrange(page, cells);
        for (unsigned i = 0; i < count; ++i)
            if (cells[i].code == wanted ||
                (is_letter_page(page) && cells[i].code >= ' ' &&
                 (held_character(cells[i].code, 1) == wanted || held_character(cells[i].code, 2) == wanted)))
                return true;
    }
    return false;
}
bool keyboard_selftest(char *message, size_t capacity)
{
    cell_t cells[MOST_KEYS];
    for (uint8_t page = 0; page < sizeof(pages) / sizeof(*pages); ++page) {
        unsigned count = arrange(page, cells), enter = 0;
        for (int r = 0; r < ROWS; ++r) {
            int next = 0, last = -1;
            for (unsigned i = 0; i < count; ++i) {
                if (cells[i].row != r) continue;
                /* Touch spans tile the row with no gap and no overlap. */
                if (cells[i].from != next || cells[i].x < 0 || cells[i].x + cells[i].width > WIDTH ||
                    cells[i].x < cells[i].from || cells[i].x + cells[i].width - 1 > cells[i].to) {
                    snprintf(message, capacity, "Keyboard page %u row %d is misplaced", page, r);
                    return false;
                }
                next = cells[i].to + 1;
                last = (int)i;
                enter += cells[i].code == ENTER;
            }
            if (last < 0 || next != WIDTH) {
                snprintf(message, capacity, "Keyboard page %u row %d leaves a gap", page, r);
                return false;
            }
        }
        if (enter != 1 || cells[count - 1].code != ENTER) {
            snprintf(message, capacity, "Keyboard page %u needs Enter in its last corner", page);
            return false;
        }
    }
    for (char c = ' '; c <= '~'; ++c) {
        bool upper = c >= 'A' && c <= 'Z';
        if (!reaches(PAGE_LETTERS, PAGE_URL, (uint8_t)(upper ? c + 32 : c)) &&
            !reaches(PAGE_SYMBOLS, PAGE_MORE, (uint8_t)c)) {
            snprintf(message, capacity, "Keyboard cannot type '%c'", c);
            return false;
        }
    }
    /* Every Russian letter is on its page or one hold away, a key and its
       Unicode number are the same letter both ways, and a capital is spelled
       as one. */
    for (uint32_t letter = 0x430; letter <= 0x451; ++letter) {
        if (letter > 0x44F && letter != 0x451) continue;
        uint8_t code = code_of(letter);
        char text[4];
        if (!code || unicode_of(code) != letter || !reaches(PAGE_RUSSIAN, PAGE_RUSSIAN, code) || !is_small_letter(code) ||
            strlen(spell(code, text)) != 2) {
            snprintf(message, capacity, "Keyboard cannot type the Russian letter U+%04X", (unsigned)letter);
            return false;
        }
    }
    {
        char small[4], capital[4], sign[4];
        uint8_t before = kb.shift, page = kb.page;
        kb.shift = 1, kb.page = PAGE_RUSSIAN;
        uint8_t zh = shown(code_of(0x436)), yo = shown(RU_YO), mark = shown(RU_NUMERO);
        kb.shift = before, kb.page = page;
        if (strcmp(spell(code_of(0x436), small), "\xD0\xB6") || strcmp(spell(zh, capital), "\xD0\x96") ||
            unicode_of(yo) != 0x401 || mark != RU_NUMERO || strcmp(spell(RU_NUMERO, sign), "\xE2\x84\x96") ||
            held_character(code_of(0x435), 1) != RU_YO || held_character(code_of(0x435), 2) != '5' ||
            held_character(code_of(0x44C), 1) != code_of(0x44A) || held_character(code_of(0x44C), 2) ||
            !reaches(PAGE_LETTERS, PAGE_LETTERS, LANGUAGE) || !reaches(PAGE_RUSSIAN, PAGE_RUSSIAN, LANGUAGE) ||
            reaches(PAGE_URL, PAGE_URL, LANGUAGE)) {
            snprintf(message, capacity, "The Russian keys are mapped wrongly");
            return false;
        }
    }
    static const struct { keyboard_kind_t kind; const char *needs, *lacks; } pads[] = {
        {KEYS_DIGITS, "0123456789", ".-:a"},  {KEYS_NUMBER, "0123456789.-", ":a"},
        {KEYS_ADDRESS, "0123456789.", "-:a"}, {KEYS_TIME, "0123456789:", ".-a"},
        {KEYS_DATE, "0123456789-", ".:a"},    {KEYS_MATH, "0123456789.+-*/%()", ":a"},
        {KEYS_HEX, "0123456789abcdef", ".-:g"},
        {KEYS_OFFSET, "0123456789:+-", ".a"},
    };
    for (unsigned i = 0; i < sizeof(pads) / sizeof(*pads); ++i) {
        uint8_t page = home_page(pads[i].kind);
        for (const char *c = pads[i].needs; *c; ++c)
            if (!reaches(page, page, (uint8_t)*c)) {
                snprintf(message, capacity, "Pad %u cannot type '%c'", i, *c);
                return false;
            }
        for (const char *c = pads[i].lacks; *c; ++c)
            if (reaches(page, page, (uint8_t)*c)) {
                snprintf(message, capacity, "Pad %u should not offer '%c'", i, *c);
                return false;
            }
    }
    if (home_page(KEYS_TEXT) != PAGE_LETTERS || home_page(KEYS_SENTENCE) != PAGE_LETTERS ||
        home_page(KEYS_URL) != PAGE_URL || held_character('q', 1) != '1' || held_character('q', 2) || held_character('1', 1)) {
        snprintf(message, capacity, "Keyboard pages are mapped wrongly");
        return false;
    }
    return true;
}

static lv_indev_t *installed_pointer(void)
{
    for (lv_indev_t *indev = lv_indev_get_next(NULL); indev; indev = lv_indev_get_next(indev))
        if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER) return indev;
    return NULL;
}
static struct { bool called, cancelled; char text[24]; } probe;
static void probed(const char *text, void *context)
{
    (void)context;
    probe.called = true;
    probe.cancelled = !text;
    snprintf(probe.text, sizeof(probe.text), "%s", text ? text : "");
}
static bool strike(lv_indev_t *pointer, uint32_t key)
{
    lv_point_t at;
    return keyboard_key_point(key, &at) && ui_check_pointer_stroke(pointer, at, at);
}
bool keyboard_devicecheck(char *message, size_t capacity)
{
    lv_indev_t *pointer = installed_pointer();
    if (keyboard_is_open() || !pointer || !ui_check_pointer_idle(pointer)) {
        snprintf(message, capacity, "Close the keyboard and release the touchscreen first");
        return false;
    }
    memset(&probe, 0, sizeof(probe));
    lv_obj_t *field = keyboard_open(lv_screen_active(), &(keyboard_t){.title = "Keyboard check", .limit = 6,
                                    .kind = KEYS_TEXT, .done = probed});
    if (!field) {
        snprintf(message, capacity, "Not enough memory for the keyboard");
        return false;
    }
    /* "Hi" with Shift, a digit from the symbol page, one erased slip, then the
       length limit, all through the same touch path a finger uses. */
    bool typed = strike(pointer, KEYBOARD_SHIFT) && strike(pointer, 'h') && strike(pointer, 'i') &&
                 strike(pointer, KEYBOARD_SYMBOLS) && strike(pointer, '5') && strike(pointer, '!') &&
                 strike(pointer, KEYBOARD_ERASE) && strike(pointer, KEYBOARD_LETTERS) && strike(pointer, ' ') &&
                 strike(pointer, 'o') && strike(pointer, 'k') && strike(pointer, 'x');
    bool text = typed && !strcmp(keyboard_text(), "Hi5 ok");
    bool slid = false, accepted = false, pad = false, cancelled = false;
    if (text) {
        /* A press that starts on 'q' and lifts on 'w' types only 'w'. */
        lv_point_t q, w;
        strike(pointer, KEYBOARD_ERASE);
        slid = keyboard_key_point('q', &q) && keyboard_key_point('w', &w) && ui_check_pointer_stroke(pointer, q, w) &&
               !strcmp(keyboard_text(), "Hi5 ow");
        accepted = strike(pointer, KEYBOARD_ENTER) && probe.called && !probe.cancelled && !strcmp(probe.text, "Hi5 ow");
    }
    keyboard_close();
    if (accepted) {
        memset(&probe, 0, sizeof(probe));
        lv_point_t none;
        pad = keyboard_open(lv_screen_active(), &(keyboard_t){.title = "Pad check", .limit = 15, .kind = KEYS_ADDRESS,
                            .done = probed}) &&
              !keyboard_key_point('q', &none) && strike(pointer, '1') && strike(pointer, '0') && strike(pointer, '.') &&
              strike(pointer, '2') && !strcmp(keyboard_text(), "10.2");
        lv_point_t cancel = {28, 14};
        cancelled = pad && ui_check_pointer_stroke(pointer, cancel, cancel) && probe.called && probe.cancelled;
        keyboard_close();
    }
    bool cyrillic = false;
    if (cancelled) {
        /* Russian letters through the globe key, two bytes each against a limit
           of four, and the language left as it was found. */
        const int8_t before = (int8_t)russian();
        lv_point_t none;
        cyrillic = keyboard_open(lv_screen_active(), &(keyboard_t){.title = "Letters check", .limit = 4, .kind = KEYS_TEXT,
                                 .done = probed}) &&
                   (keyboard_key_point(0x434, &none) || strike(pointer, KEYBOARD_LANGUAGE)) && strike(pointer, 0x434) &&
                   strike(pointer, 0x430) && strike(pointer, 0x434) && !strcmp(keyboard_text(), "\xD0\xB4\xD0\xB0") &&
                   strike(pointer, KEYBOARD_LANGUAGE) && keyboard_key_point('q', &none);
        keyboard_close();
        language = before;
        settings_set_int("dl_keys", "lang_v1", before);
    }
    bool ok = text && slid && accepted && pad && cancelled && cyrillic;
    snprintf(message, capacity, "keyboard typed=%d slide=%d accept=%d pad=%d cancel=%d russian=%d", text, slid, accepted,
             pad, cancelled, cyrillic);
    return ok && !keyboard_is_open();
}
