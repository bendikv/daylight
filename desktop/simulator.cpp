#include "lvgl.h"
#include "standby.h"
#include "toast.h"
extern "C" {
#include "model.h"
#include "browser.h"
#include "browser_viewer.h"
#include "voice_shortcut_app.h"
#include "library.h"
#include "files_app.h"
#include "file_tools.h"
#include "organizer.h"
#include "touch_input.h"
#ifdef CONFIG_DAYLIGHT_EMODOT
#include "../boards/emodot/round.h"
#endif
#include "../main/arcade.h"
#include "../main/fidget_sound.h"
#include "../main/hatch.h"
#include "../main/versus.h"
#include "cat_look.h"
#include "visits.h"
#include "ui.h"
#include "wifi_service.h"
#include "network_tools_io.h"
#include "ble_service.h"
#include "home_launcher.h"
#include "home_scene.h"
#include "app_icons.h"
#include "keyboard.h"
#include "lock.h"
#include "cat.h"
#include "netupdate.h"
#include "netupdate_fixture.h"
#include "cat_voice.h"
#include "status_icons.h"
#include "apps.h"
#include "programs.h"
#include "settings.h"
#include "worker.h"
#include "crashlog.h"
#include "events.h"
#include "wifi_app.h"
#include "kit.h"
#include "pixel_font.h"
#include "lang.h"
}

#include <SDL.h>
#include <png.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <map>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <fstream>
#include <set>

namespace {
constexpr int width = 320, height = 240, scale = 2;
#ifdef CONFIG_DAYLIGHT_EMODOT
constexpr int panel_width = FACE, panel_height = FACE;
constexpr auto window_title = "Daylight · EMO-Dot";
int round_owner = OUTSIDE;
#else
constexpr int panel_width = width, panel_height = height;
constexpr auto window_title = "Daylight · CoreS3";
#endif
alignas(8) std::array<uint16_t, width * 30> draw_buffer{};
std::array<uint16_t, width * height> pixels{};
model_t model{};
lv_indev_t *pointer;
bool pressed, dirty;
unsigned invalid_pan_reports;
int touch_x, touch_y;
int64_t clock_base;
uint64_t now_ms, clock_set_ms;
uint64_t flushed_pixels;
action_t last_action = ACT_NONE;

void flush(lv_display_t *display, const lv_area_t *area, uint8_t *buffer)
{
    int span = lv_area_get_width(area);
    flushed_pixels += static_cast<uint64_t>(span) * lv_area_get_height(area);
    int stride = lv_draw_buf_width_to_stride(span, LV_COLOR_FORMAT_RGB565);
    for (int y = area->y1; y <= area->y2; ++y) {
        std::memcpy(pixels.data() + y * width + area->x1, buffer, span * sizeof(uint16_t));
        buffer += stride;
    }
    dirty = true;
    lv_display_flush_ready(display);
}

void read_pointer(lv_indev_t *, lv_indev_data_t *data)
{
    static bezel_t bezel{};
    static lv_point_t display_point{};
    static bool wait_for_lift = false;
    data->point = display_point;
    data->state = LV_INDEV_STATE_RELEASED;
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (round_owner == CONTROLS) {
        ui_touch_note_contacts(nullptr, pressed ? 1 : 0);
        ui_touch_note_bezel(pressed, pressed ? BEZEL_NONE : BEZEL_CONTROLS);
        return;
    }
#endif
    if (invalid_pan_reports) {
        unsigned zoom = 0;
        if (browser_viewer_report(&zoom, nullptr, nullptr, nullptr, nullptr) && zoom == 800) {
            --invalid_pan_reports;
            ui_touch_note_contacts(nullptr, UI_TOUCH_CONTACTS_INVALID);
            return;
        }
    }
    if (wait_for_lift) {
        wait_for_lift = pressed;
        ui_touch_note_contacts(nullptr, pressed ? 1 : 0);
        return;
    }
    if (bezel.zone != BEZEL_NONE) {
        bezel_action_t action;
        if (!bezel_matches(&bezel, 0, touch_x, touch_y)) {
            action = bezel_cancel(&bezel);
            wait_for_lift = pressed;
        } else {
            action = pressed ? bezel_hold(&bezel, lv_tick_get()) : bezel_release(&bezel);
        }
        ui_touch_note_contacts(nullptr, pressed ? 1 : 0);
        ui_touch_note_bezel(pressed && !wait_for_lift, action);
        return;
    }
    if (touch_y >= height) {
        if (pressed && bezel_begin(&bezel, 0, touch_x, touch_y, lv_tick_get())) {
            ui_touch_note_contacts(nullptr, 1);
            ui_touch_note_bezel(true, BEZEL_NONE);
        }
        return;
    }
    display_point = {touch_x, touch_y};
    data->point = display_point;
    data->state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    ui_touch_note_contacts(nullptr, pressed ? 1 : 0);
}

int64_t local_epoch()
{
    return clock_base + static_cast<int64_t>((now_ms - clock_set_ms) / 1000);
}

void refresh()
{
    int seconds = static_cast<int>(local_epoch() % 86400);
    model.view.hour = seconds / 3600;
    model.view.minute = seconds / 60 % 60;
    model.view.second = seconds % 60;
    model.view.day = static_cast<int32_t>(local_epoch() / 86400);
    model.view.uptime_seconds = (uint32_t)(now_ms / 1000);
    // The desktop has no internal heap to measure; show a steady, typical figure.
    model.view.heap_kb = 71;
    model_tick(&model, now_ms);
    model_check_alarm(&model, local_epoch());
    ui_render(&model.view);
}

void dispatch(action_t action)
{
    last_action = action;
    model_action(&model, action, now_ms);
    if (action == ACT_CLOCK_SAVE) {
        clock_base = local_epoch() / 86400 * 86400 + model.view.edit_hour * 3600 + model.view.edit_minute * 60;
        clock_set_ms = now_ms;
    } else if (action == ACT_MEMO_RECORD || action == ACT_MEMO_PLAY) {
        std::snprintf(model.view.memo_status, sizeof(model.view.memo_status), "Audio needs the device");
    } else if (action == ACT_MEMO_STORAGE) {
        model.view.memo_on_sd = !model.view.memo_on_sd;
    }
}

void step(uint32_t elapsed)
{
    now_ms += elapsed;
    lv_tick_inc(elapsed);
    events_deliver();
    refresh();
    lv_timer_handler();
}

// ---- The suite in Russian ----
// `daylight-sim --screenshots DIR --lang ru` runs every test with the screen in
// Russian. A test still names what it looks for in English; said() gives what
// the screen says for it: the entry of the Russian texts, or, for a line put
// together from values ("Note 2 of 2"), the entry it was made from with the
// same values in it.
bool russian_run = false;
std::set<std::string> texts_missing;                    // asked of tr() in Russian, and not there
std::map<std::string, std::string> latin_shown, crowded; // what a screenshot showed in Latin letters; labels that do not fit

struct said_pattern { std::regex match; std::string form[3]; bool counted; size_t weight; };

std::string value_pattern(const std::string &format, size_t &at)
{
    // at is on a '%': returns the pattern for its value and moves past it; "" for "%%".
    static const std::regex spec("^%[-+ 0#]*[0-9]*(\\.[0-9]+)?(hh|h|ll|l|z|j|t)?([diouxXcsfgeEGp%])");
    std::smatch found;
    std::string rest = format.substr(at);
    if (!std::regex_search(rest, found, spec)) { ++at; return "%"; }
    at += found.length(0);
    char kind = found.str(3)[0];
    return kind == '%' ? "" : kind == 's' ? "([\\s\\S]*?)" : kind == 'c' ? "([\\s\\S])" : kind == 'x' || kind == 'X' ? "([0-9a-fA-F]+)" :
           kind == 'f' || kind == 'g' || kind == 'e' ? "(-?[0-9.]+)" : "(-?[0-9]+)";
}

std::vector<said_pattern> &said_patterns()
{
    static std::vector<said_pattern> patterns;
    if (!patterns.empty()) return patterns;
    auto add = [&](const char *english, const char *const *forms, int count) {
        std::string format = english, pattern;
        size_t weight = 0, values = 0;
        for (size_t at = 0; at < format.size();) {
            if (format[at] == '%') {
                std::string value = value_pattern(format, at);
                if (value.empty()) pattern += "%", ++weight;
                else pattern += value, ++values;
            } else {
                if (std::strchr("\\^$.|?*+()[]{}", format[at])) pattern += '\\';
                pattern += format[at++];
                ++weight;
            }
        }
        if (!values || !weight) return;
        said_pattern made{std::regex(pattern), {}, count > 1, weight};
        for (int n = 0; n < count; ++n) made.form[n] = forms[n];
        patterns.push_back(made);
    };
    for (unsigned n = 0; n < lang_ru_line_count; ++n) add(lang_ru_lines[n].english, &lang_ru_lines[n].text, 1);
    for (unsigned n = 0; n < lang_ru_count_count; ++n) add(lang_ru_counts[n].english, lang_ru_counts[n].form, 3);
    std::stable_sort(patterns.begin(), patterns.end(), [](const said_pattern &a, const said_pattern &b) { return a.weight > b.weight; });
    return patterns;
}

std::string said(const std::string &english)
{
    if (lang() != LANG_RUSSIAN || english.empty()) return english;
    const char *known = tr(english.c_str());
    if (known != english.c_str()) return known;
    texts_missing.erase(english); // a test's own asking is not the firmware's
    for (const auto &pattern : said_patterns()) {
        std::smatch values;
        if (!std::regex_match(english, values, pattern.match)) continue;
        int form = 0;
        if (pattern.counted) {
            unsigned long count = 0;
            for (size_t n = 1; n < values.size(); ++n)
                if (!values.str(n).empty() && std::isdigit(static_cast<unsigned char>(values.str(n)[0]))) { count = std::stoul(values.str(n)); break; }
            form = count % 10 == 1 && count % 100 != 11 ? 0 : count % 10 >= 2 && count % 10 <= 4 && (count % 100 < 12 || count % 100 > 14) ? 1 : 2;
        }
        std::string out;
        const std::string &format = pattern.form[form];
        size_t next = 1;
        for (size_t at = 0; at < format.size();) {
            if (format[at] != '%') { out += format[at++]; continue; }
            std::string value = value_pattern(format, at);
            if (value.empty()) out += '%';
            else if (next < values.size()) {
                std::string inner = values.str(next++);
                out += inner == english ? inner : said(inner);
            }
        }
        return out;
    }
    // A line the firmware joins from parts: "External / full".
    static const std::regex joint(R"(\s+/\s+|\s{2,}|: )");
    std::sregex_iterator part(english.begin(), english.end(), joint), none;
    if (part == none) return english;
        std::string out, joined;
    size_t from = 0;
    // A part may be in the catalog with its joint in front: " / TOKEN".
    auto add = [&](const std::string &piece) {
        const std::string whole = joined + piece;
        const char *known = joined.empty() ? whole.c_str() : tr(whole.c_str());
        texts_missing.erase(whole);
        out += known != whole.c_str() ? std::string(known) : joined + said(piece);
    };
    for (; part != none; ++part) {
        add(english.substr(from, static_cast<size_t>(part->position()) - from));
        joined = part->str();
        from = static_cast<size_t>(part->position() + part->length());
    }
    add(english.substr(from));
    return out;
}
// True when shown is english as the screen would say it, in any place (tr_at).
bool says(const char *shown, const std::string &english)
{
    if (said(english) == shown) return true;
    if (lang() != LANG_RUSSIAN) return false;
        if (english == shown) return true; // what somebody typed, or a name from outside, stays as it is
    // A joined line may carry such a text in any of its parts: "Purchase: Tea" is "Покупка: Tea".
    static const std::regex joint(R"(\s+/\s+|\s{2,}|: )");
    std::vector<std::string> made{""};
    size_t from = 0;
    for (std::sregex_iterator part(english.begin(), english.end(), joint), none;; ++part) {
        const bool last = part == none;
        const std::string piece = english.substr(from, last ? std::string::npos : static_cast<size_t>(part->position()) - from);
        const std::string turned = said(piece), join = last ? "" : part->str();
        std::vector<std::string> next;
        for (const auto &start : made) {
            next.push_back(start + turned + join);
            if (turned != piece && next.size() < 64) next.push_back(start + piece + join);
        }
        made.swap(next);
        if (last) break;
        from = static_cast<size_t>(part->position() + part->length());
    }
    for (const auto &line : made)
        if (line == shown) return true;
    for (unsigned n = 0; n < lang_ru_line_count; ++n) {
        const char *mark = std::strchr(lang_ru_lines[n].english, '\004');
        if (mark && english == mark + 1 && !std::strcmp(lang_ru_lines[n].text, shown)) return true;
    }
    return false;
}
void audit(const std::string &shot);

void setup(int initial_seconds)
{
    clock_base = initial_seconds;
    lv_init();
    auto *display = lv_display_create(width, height);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer.data(), nullptr, sizeof(draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(pointer, read_pointer);
    ui_configure_touch(pointer);
    model_init(&model);
    model.view.clock_valid = true;
    std::snprintf(model.view.memo_status, sizeof(model.view.memo_status), "Audio needs the device");
    lang_init();
    lang_on_missing([](const char *english) { if (!std::strpbrk(english, "\xD0\xD1")) texts_missing.insert(english); });
    if (russian_run) lang_set(LANG_RUSSIAN);
    netupdate_init(); /* as on the device: Settings names the firmware it runs */
    ui_init(dispatch);
    step(40);
}

void write_png(const std::filesystem::path &path, const uint16_t *frame, int w, int h)
{
    const size_t count = static_cast<size_t>(w) * h;
    std::vector<uint8_t> rgb(count * 3);
    for (size_t i = 0; i < count; ++i) {
        uint16_t p = frame[i];
        int red = (p >> 11) & 31, green = (p >> 5) & 63, blue = p & 31;
        rgb[3 * i] = (red << 3) | (red >> 2);
        rgb[3 * i + 1] = (green << 2) | (green >> 4);
        rgb[3 * i + 2] = (blue << 3) | (blue >> 2);
    }
    png_image img{};
    img.version = PNG_IMAGE_VERSION;
    img.width = w;
    img.height = h;
    img.format = PNG_FORMAT_RGB;
    if (!png_image_write_to_file(&img, path.string().c_str(), 0, rgb.data(), 0, nullptr)) {
        throw std::runtime_error(img.message);
    }
}

#ifdef CONFIG_DAYLIGHT_EMODOT
bool on_glass(int x, int y)
{
    if (x < 0 || x >= FACE || y < 0 || y >= FACE) return false;
    const int dx = 2*x - (FACE-1), dy = 2*y - (FACE-1);
    return dx*dx + dy*dy <= FACE*FACE;
}

// SDL and PNGs share the same mask, physical frame and filtering. The
// native games and fidgets fill the glass and bypass page resampling.
const uint16_t *panel_pixels()
{
    static_assert(width == PAGE_W && height == PAGE_H);
    static std::array<uint16_t, FACE * FACE> face{};
    const auto *game = arcade_round_frame();
    const auto wallpaper = game ? round_wallpaper_t{} : ui_round_wallpaper();
    for (int y = 0; y < FACE; ++y) {
        for (int x = 0; x < FACE; ++x) {
            if (!on_glass(x,y)) continue;
            const int i = y*FACE + x;
            if (game) face[i] = game[i];
            else if (x >= VIEW_X && x < VIEW_X + VIEW_W && y >= VIEW_Y && y < VIEW_Y + VIEW_H)
                face[i] = round_pixel(pixels.data(), x - VIEW_X, y - VIEW_Y);
            else face[i] = round_frame(x, y, round_owner, &wallpaper);
        }
    }
    return face.data();
}

void save_round_preview(const std::filesystem::path &path)
{
    write_png(path, panel_pixels(), FACE, FACE);
}
#else
const uint16_t *panel_pixels() { return pixels.data(); }
#endif

void save_png(const std::filesystem::path &path)
{
    lv_refr_now(nullptr);
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (arcade_round_frame()) {
        save_round_preview(path);
        return;
    }
#endif
    write_png(path, pixels.data(), width, height);
    const auto name = path.filename().string();
    audit(name);
#ifdef CONFIG_DAYLIGHT_EMODOT
    if (name.rfind("scenic-", 0) == 0 || name == "focus.png" || name == "controls.png" || name == "settings.png" ||
        name.rfind("settings-update-", 0) == 0 || name == "settings-emodot.png" || name == "update-offer.png")
        save_round_preview(path.parent_path() / ("round-" + name));
#endif
}

static void save_panel(const std::filesystem::path &path)
{
#ifdef CONFIG_DAYLIGHT_EMODOT
    save_round_preview(path.parent_path()/("round-"+path.filename().string()));
#else
    save_png(path);
#endif
}

void touch(int x, int y, bool down)
{
    touch_x = x;
    touch_y = y;
    pressed = down;
    lv_indev_read(pointer);
}

#ifdef CONFIG_DAYLIGHT_EMODOT
// Keep the initial owner throughout a drag. A press in the corner outside
// the round glass never turns into a tap by moving onto it.
void round_touch(int x, int y, bool down)
{
    static int start_x, start_y;
    static bool native;
    if (!pressed) {
        if (!down || !on_glass(x,y)) return;
        start_x = x; start_y = y;
        native = arcade_round_frame() != nullptr;
        round_owner = native ? PAGE : round_hit(x,y);
        if (round_owner == OUTSIDE) return;
        if (round_owner >= BACK) dirty = true;
    }
    const int dx = x-start_x, dy = y-start_y;
    if (round_owner >= BACK && (round_hit(x,y) != round_owner || dx*dx+dy*dy > 20*20)) {
        round_owner = OUTSIDE;
        dirty = true;
    }
    if (round_owner == PAGE) {
        if (native) {
            x = std::clamp(x,0,FACE-1);
            y = std::clamp(y,0,FACE-1);
            touch((x*319+179)/359, (y*239+179)/359, down);
        } else {
            touch(page_coordinate(x-VIEW_X,PAGE_W), page_coordinate(y-VIEW_Y,PAGE_H), down);
        }
    } else {
        // Reuse the normal bezel path for holds, repeats and slide-away cancellation.
        int zone = round_owner >= BACK && round_owner <= SWITCH ? 53 + 106*(round_owner-BACK) : -1;
        touch(zone, 264, down);
    }
    if (!down) {
        if (round_owner >= BACK) dirty = true;
        round_owner = OUTSIDE;
    }
}
#endif

void tap_label(const char *name);
void expect_pixel(int x, int y, uint32_t rgb, const char *what);
void tap(int x, int y)
{
    touch(x, y, true);
    step(40);
    touch(x, y, false);
    step(40);
    // Allow any screen transition to run to completion.
    for (int i = 0; i < 8; ++i) step(40);
}

bool has_text(lv_obj_t *obj, const char *text)
{
    if (lv_obj_check_type(obj, &lv_label_class) && says(lv_label_get_text(obj), text)) {
        return true;
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) {
        if (has_text(lv_obj_get_child(obj, static_cast<int>(i)), text)) return true;
    }
    return false;
}

void expect(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

// What the screen says, for a failure in a Russian run.
void dump_labels(lv_obj_t *obj)
{
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(obj, &lv_label_class) && *lv_label_get_text(obj)) std::fprintf(stderr, "    [%s]\n", lv_label_get_text(obj));
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) dump_labels(lv_obj_get_child(obj, i));
}
void expect_text(const char *text)
{
    if (!has_text(lv_screen_active(), text) && !has_text(lv_layer_top(), text)) {
        if (russian_run) { std::fprintf(stderr, "  wanted [%s], the screen says:\n", said(text).c_str()); dump_labels(lv_screen_active()); dump_labels(lv_layer_top()); }
        throw std::runtime_error(std::string("Touch navigation missed label: ") + text);
    }
}

// Compares every fully visible app icon under `root` with its sprite: each
// opaque sprite pixel must fill a clean block of its own color on the screen,
// whatever the icon's size. Returns how many icons were compared.
unsigned icons_drawn_true(lv_obj_t *root, bool draw = true)
{
    if (draw) lv_refr_now(nullptr);
    if (lv_obj_has_flag(root, LV_OBJ_FLAG_HIDDEN)) return 0;
    unsigned compared = 0;
    if (lv_obj_check_type(root, &lv_image_class)) {
        const void *shown = lv_image_get_src(root);
        const lv_image_dsc_t *sprite = nullptr;
        int zoom = 0;
        for (unsigned id = 1; id <= 100 && !sprite; ++id)
            for (zoom = 1; zoom <= 4 && !sprite; ++zoom)
                if (app_icon_sprite(id, zoom) == shown) sprite = app_icon_source(id);
        --zoom;
        lv_area_t area;
        lv_obj_get_coords(root, &area);
        expect(!sprite || (lv_image_get_scale_x(root) == LV_SCALE_NONE && lv_area_get_width(&area) == 16 * zoom &&
                           lv_area_get_height(&area) == 16 * zoom),
               "App icons are laid out at their drawn size");
        bool whole = sprite && area.x1 >= 0 && area.y1 >= 0 && area.x2 < width && area.y2 < height;
        for (lv_obj_t *above = lv_obj_get_parent(root); whole && above; above = lv_obj_get_parent(above)) {
            lv_area_t frame;
            lv_obj_get_coords(above, &frame);
            whole = area.x1 >= frame.x1 && area.y1 >= frame.y1 && area.x2 <= frame.x2 && area.y2 <= frame.y2;
        }
        if (whole) {
            const uint8_t *palette = sprite->data, *rows = sprite->data + 64;
            // A transparent pixel shows whatever the icon sits on, sampled just outside it.
            uint16_t behind = pixels[area.y1 * width + area.x1 - (area.x1 ? 1 : 0)];
            for (int y = 0; y < 16; ++y) {
                for (int x = 0; x < 16; ++x) {
                    unsigned index = x & 1 ? rows[y * 8 + x / 2] & 15u : rows[y * 8 + x / 2] >> 4;
                    const uint8_t *bgra = palette + index * 4;
                    uint16_t color = bgra[3] == 255
                        ? static_cast<uint16_t>((bgra[2] & 0xF8) << 8 | (bgra[1] & 0xFC) << 3 | bgra[0] >> 3) : behind;
                    for (int dy = 0; dy < zoom; ++dy)
                        for (int dx = 0; dx < zoom; ++dx)
                            if (pixels[(area.y1 + y * zoom + dy) * width + area.x1 + x * zoom + dx] != color) {
                                char why[120];
                                std::snprintf(why, sizeof(why), "App icon at %d,%d (x%d) differs from its sprite at pixel %d,%d: %04x, expected %04x",
                                              (int)area.x1, (int)area.y1, zoom, x, y,
                                              pixels[(area.y1 + y * zoom + dy) * width + area.x1 + x * zoom + dx], color);
                                throw std::runtime_error(why);
                            }
                }
            }
            ++compared;
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i)
        compared += icons_drawn_true(lv_obj_get_child(root, static_cast<int32_t>(i)), false);
    return compared;
}

void move_finger(int x, int y, int ticks = 1)
{
    touch(x, y, true);
    for (int i = 0; i < ticks; ++i) step(15);
}

void lift_finger(int x, int y)
{
    touch(x, y, false);
    step(40);
}

// Settings is on Home's last page, one stroke to the right of the first.
void open_settings()
{
    move_finger(60, 100, 3);
    for (int x = 80; x <= 240; x += 20) move_finger(x, 100, 2);
    lift_finger(240, 100);
    for (int i = 0; i < 24; ++i) step(15);
    tap_label("Settings");
}

// The way to Quick controls and, from them, Home: the status icons, and the side button on Home.
void press_system_key()
{
    ui_system_controls();
    step(40);
}
// The side button itself.
void press_side_button()
{
    ui_system_button();
    step(40);
}

void test_controls(const std::filesystem::path &directory)
{
    tap(290, 18); // the battery reading
    expect_text("Quick controls");
    save_png(directory / "controls.png");
    int volume = model.view.volume;
    tap(202, 124);
    expect(model.view.volume == volume - 10, "Volume down");
    expect_text((std::to_string(volume - 10) + "%").c_str());
    tap(264, 124);
    expect(model.view.volume == volume, "Volume up");

    for (auto action : {ACT_REBOOT, ACT_POWER_OFF}) {
#ifdef CONFIG_DAYLIGHT_EMODOT
        expect(!has_text(lv_screen_active(),"Power off"),"Physical power switch on EMO-Dot");
        if (action==ACT_POWER_OFF) continue;
#endif
        int x = action == ACT_REBOOT ? 83 : 220;
        auto preceding = last_action;
        tap(x, 185);
        expect_text(action == ACT_REBOOT ? "Restart Daylight?" : "Power off CoreS3?");
        expect(last_action == preceding, "Opening confirmation cannot activate power");
        tap(82, 165);
        expect(last_action == preceding, "Cancel keeps device running");
        tap(x, 185);
        tap(227, 165);
        expect(last_action == action, "Only explicit confirmation dispatches power");
        expect(!has_text(lv_layer_top(), "Cancel"), "Confirmation closes");
    }
    std::snprintf(model.view.system_error, sizeof(model.view.system_error), "Test power request failed");
    step(40);
    expect_text("Test power request failed");
    model.view.system_error[0] = 0;

    tap(220, 185);
    model.view.alarm_ringing = true;
    step(40);
    press_system_key();
    expect_text("Dismiss alarm");
    tap(160, 177);
    expect(last_action == ACT_ALARM_DISMISS && has_text(lv_layer_top(), "Cancel"),
           "Physical key preserves alert priority over power confirmation");
    press_system_key();
    expect_text("Daylight");
    expect(!has_text(lv_layer_top(), "Cancel"), "Physical Home cancels a pending power operation");
    move_finger(45, 209);
    move_finger(91, 208);
    move_finger(45, 209);
    lift_finger(45, 209);
    expect_text("Daylight");

    move_finger(43, 209);
    move_finger(45, 210);
    lift_finger(45, 210);
    expect_text("Focus timer");
    if(model.view.focus_state != FOCUS_RUNNING) tap(100, 205);
    tap(264, 205);
    expect_text("Reset?");
    tap_label("Keep session");
    expect_text("Pause");
    tap(264, 205);
    expect(model.view.focus_state == FOCUS_RUNNING, "One reset tap preserves active session");
    tap(264, 205);
    expect(model.view.focus_state == FOCUS_IDLE, "Second reset tap ends active session");
    tap(101, 205);
    expect(model.view.focus_state == FOCUS_RUNNING, "Timer started before entering system");
    move_finger(25, 18, 55);
    expect_text("Quick controls");
    lift_finger(25, 18);
    expect_text("Quick controls");
    tap(26, 18);
    expect_text("Pause");
    expect(model.view.focus_state == FOCUS_RUNNING, "System Back preserves active timer");
    press_system_key();
    expect_text("Quick controls");
    press_system_key();
    expect_text("Daylight");
    open_settings();
    tap_label("System");
    expect_text("Quick controls");
    tap(222, 64);
    expect_text("Switch app");
    tap(27, 20);
    expect_text("Quick controls");
    tap(75, 62);
    expect_text("Daylight");
    model.view.memo_state = MEMO_RECORDING;
    tap(240, 210);
    expect_text("Recording");
    press_system_key();
    press_system_key();
    expect(model.view.memo_state == MEMO_RECORDING, "System navigation preserves recording");
    model.view.memo_state = MEMO_IDLE;
}

void test_switcher(const std::filesystem::path &directory)
{
    tap(65, 20);
    expect_text("Switch app");
    save_png(directory / "switcher.png");
    expect(icons_drawn_true(lv_screen_active()) >= 4, "App switcher shows its double-size icons");
    move_finger(125, 110);
    move_finger(128, 112);
    lift_finger(128, 112);
    expect_text("Pause");
    tap(26, 18);
    tap(65, 20);

    // Flick upward, let native momentum settle, then select the final app.
    move_finger(119, 206);
    for (int y = 196; y >= 76; y -= 10) move_finger(119, y);
    lift_finger(119, 76);
    for (int i = 0; i < 70; ++i) step(15);
    expect_text("Switch app");
    tap(120, 209);
    expect_text("Settings");
    tap(27, 19);
    tap(64, 20);

    // Drag the first handle onto the third row.
    move_finger(280, 66, 38);
    for (int y = 74; y <= 154; y += 8) move_finger(280, y);
    lift_finger(280, 154);
    expect_text("Switch app");
    const std::array<uint8_t, 6> moved = {1, 2, 0, 3, 4, 5};
    expect(std::equal(moved.begin(), moved.end(), model.view.app_order), "Drop reorders the model");
    // Dropping outside the screen retains the last committed order.
    move_finger(280, 66, 38);
    move_finger(278, 110);
    move_finger(2, 110);
    lift_finger(2, 110);
    expect(std::equal(moved.begin(), moved.end(), model.view.app_order), "Outside drop cancels reorder");
    expect_text("Switch app");
    move_finger(280, 66);
    move_finger(280, 135);
    press_system_key();
    lift_finger(280, 135);
    expect_text("Quick controls");
    expect(std::equal(moved.begin(), moved.end(), model.view.app_order), "System key cancels a held row");
    tap(222, 64);
    tap(27, 19);
    expect_text("Quick controls");
    tap(27, 19);
    expect_text("Switch app");
    tap(27, 19);
    expect_text("Daylight");
    tap(64, 20);
    tap(124, 68);
    expect_text("Pause");
    tap(27, 19);
    expect_text("Daylight");
    tap(64, 20);
    move_finger(280, 66);
    move_finger(280, 219, 90);
    lift_finger(280, 219);
    expect(model.view.app_order[5] == 1, "Holding a drag at the lower edge reaches the last row");
    expect_text("Switch app");
    tap(27, 19);
}

void check_power_readings()
{
    struct PowerCase {
        power_state_t state;
        const char *level, *detail;
    };
    const PowerCase samples[] = {
        {power_decode(-1,-1,-1,-1,-1,false), "Batt. ?", "Source unknown"},
        {power_decode(0x20,0x15,100,8,1,true), "No battery", "USB power"},
#ifdef CONFIG_DAYLIGHT_EMODOT
        {power_decode(0x28,0x14,100,8,1,false), "100%", "Battery estimate"},
        {power_decode(0x08,0x55,24,8,1,false), "24%", "Battery estimate"},
        {power_decode(0x08,0x55,0,8,1,false), "Low", "Battery estimate"},
        {power_decode(0x28,0x32,73,8,1,true), "73%", "USB power"},
#else
        {power_decode(0x28,0x14,100,8,1,false), "100%", "External / full"},
        {power_decode(0x08,0x55,24,8,1,false), "24%", "Battery / discharging"},
        {power_decode(0x28,0x32,73,8,1,true), "73%", "USB / charging"},
#endif
    };
    for (const auto &sample : samples) {
        model.view.power = sample.state;
        step(40);
        expect_text(sample.level);
        expect_text(sample.detail);
    }
}

std::array<uint16_t, 144> glint_image()
{
    std::array<uint16_t, 144> sample{};
    // Child at (106,0) inside the (172,8) landscape in the (12,44) clock.
    for(int row = 0; row < 12; ++row) {
        const auto *src = pixels.data() + (52 + row) * width + 290;
        std::copy_n(src, 12, sample.begin() + 12 * row);
    }
    return sample;
}

void test_home_animation()
{
    // Measure the glint alone. Cat animations invalidate independent regions.
    cat_rest(1);
    auto &v = model.view;
    const auto power = v.power;
    const bool auto_dim = v.auto_dim;
    const int64_t start = local_epoch();
    v.auto_dim = true;
    v.power.source = POWER_USB;
    lv_display_trigger_activity(nullptr);
    step(40);
    lv_refr_now(nullptr);
    auto before = glint_image();
    auto start_pixels = flushed_pixels;
    step(1000);
    lv_refr_now(nullptr);
    expect(glint_image() != before, "Daylight sun glint changes after one second");
    expect(flushed_pixels - start_pixels <= 144, "Glint redraw stays inside its 12x12 pixels");

    clock_base = 21 * 3600 + 41 * 60;
    clock_set_ms = now_ms;
    step(40);
    lv_refr_now(nullptr);
    before = glint_image();
    step(1000);
    lv_refr_now(nullptr);
    expect(glint_image() != before, "Night sky twinkle changes");
    step(60000);
    lv_refr_now(nullptr);
    before = glint_image();
    start_pixels = flushed_pixels;
    step(4000);
    lv_refr_now(nullptr);
    expect(glint_image() == before && flushed_pixels == start_pixels, "Dimmed Home stays still");
    // Kept awake on USB the display never dims, so Home goes on moving, slowly.
    v.plugged_awake = true;
    step(4000);
    lv_refr_now(nullptr);
    before = glint_image();
    step(4000);
    lv_refr_now(nullptr);
    expect(glint_image() != before, "Home kept awake on USB goes on moving");
    v.power.source = POWER_BATTERY;
    step(4000);
    lv_refr_now(nullptr);
    before = glint_image();
    step(4000);
    lv_refr_now(nullptr);
    expect(glint_image() == before, "Stay awake does nothing on battery");
    v.power.source = POWER_USB;
    v.plugged_awake = false;

    v.auto_dim = false;
    step(4000);
    lv_refr_now(nullptr);
    before = glint_image();
    step(1000);
    lv_refr_now(nullptr);
    expect(glint_image() == before, "Idle clock uses slower motion");
    step(3000);
    lv_refr_now(nullptr);
    expect(glint_image() != before, "Visible idle clock advances after four seconds");

    v.auto_dim = true;
    v.power.source = POWER_BATTERY;
    lv_display_trigger_activity(nullptr);
    step(12000);
    lv_refr_now(nullptr);
    before = glint_image();
    step(1000);
    lv_refr_now(nullptr);
    expect(glint_image() == before, "Unattended battery-powered Home conserves refreshes");
    step(3000);
    lv_refr_now(nullptr);
    expect(glint_image() != before, "Battery-powered Home still moves before dimming");
    v.alarm_ringing = true;
    step(40);
    lv_refr_now(nullptr);
    start_pixels = flushed_pixels;
    step(4000);
    lv_refr_now(nullptr);
    expect(flushed_pixels == start_pixels, "No animation flush underneath the alarm");
    v.alarm_ringing = false;

    v.power = power;
    v.auto_dim = auto_dim;
    cat_rest(0);
    clock_base = start;
    clock_set_ms = now_ms;
    lv_display_trigger_activity(nullptr);
    step(40);
}

lv_obj_t *find_label(lv_obj_t *obj, const char *text)
{
    if (lv_obj_check_type(obj, &lv_label_class) && says(lv_label_get_text(obj), text)) return obj;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i)
        if (auto *child=find_label(lv_obj_get_child(obj, i), text)) return child;
    return nullptr;
}

lv_obj_t *find_class(lv_obj_t *obj, const lv_obj_class_t *cls)
{
    if (lv_obj_check_type(obj, cls)) return obj;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i)
        if (auto *child=find_class(lv_obj_get_child(obj, i), cls)) return child;
    return nullptr;
}

// The first long list below obj: one that builds only the rows near its window.
lv_obj_t *find_rows(lv_obj_t *obj)
{
    unsigned total,first;
    if (kit_rows_of(obj,&total,&first)) return obj;
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i)
        if (auto *child=find_rows(lv_obj_get_child(obj, i))) return child;
    return nullptr;
}

// A label on the screen, or in a part of a long list that has yet to be scrolled to.
lv_obj_t *seek_label(const char *text)
{
    if (auto *obj=find_label(lv_screen_active(), text)) return obj;
    auto *list=find_rows(lv_screen_active());
    unsigned total=0,first=0;
    if (!list || !kit_rows_of(list,&total,&first)) return nullptr;
    int32_t was=lv_obj_get_scroll_y(list);
    for (unsigned item=0;item<total;item+=2) {
        kit_rows_show(list,item);
        if (auto *obj=find_label(list, text)) return obj;
    }
    lv_obj_scroll_to_y(list,was,LV_ANIM_OFF);
    return nullptr;
}

lv_obj_t *wait_label(const char *text)
{
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    do {
        if (auto *obj=seek_label(text)) return obj;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        step(20);
    } while (std::chrono::steady_clock::now()<deadline);
    throw std::runtime_error(std::string("Missing UI label: ")+text);
}

void tap_label(const char *name)
{
    auto *obj=wait_label(name);
    while (obj && !lv_obj_has_flag(obj, LV_OBJ_FLAG_CLICKABLE)) obj=lv_obj_get_parent(obj);
    if(!obj)throw std::runtime_error(std::string("Missing touch target: ")+name);
    lv_obj_scroll_to_view_recursive(obj, LV_ANIM_OFF);
    lv_obj_update_layout(lv_screen_active());
    lv_area_t bounds;lv_obj_get_coords(obj,&bounds);
    tap((bounds.x1+bounds.x2)/2,(bounds.y1+bounds.y2)/2);
}

// Move through Settings as a finger does. Waiting at the end keeps a short
// drag precise enough to bring a neighboring row under the finger.
void settings_drag(int x, int from, int to)
{
    move_finger(x, from, 3);
    for (int part = 1; part <= 10; ++part) move_finger(x, from + (to - from) * part / 10, 2);
    move_finger(x, to, 10);
    lift_finger(x, to);
    for (int i = 0; i < 20; ++i) step(15);
}
lv_obj_t *settings_list(lv_obj_t *label)
{
    for (lv_obj_t *p = lv_obj_get_parent(label); p; p = lv_obj_get_parent(p))
        if (lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE) && lv_obj_get_scroll_dir(p) == LV_DIR_VER) return p;
    throw std::runtime_error("Settings row has no scrolling list");
}
int show_setting(const char *name, lv_point_t &point)
{
    auto *label = wait_label(name);
    auto *pane = settings_list(label);
    for (int n = 0; n < 12; ++n) {
        lv_obj_update_layout(lv_screen_active());
        lv_area_t viewport, bounds;
        lv_obj_get_coords(pane, &viewport);
        lv_obj_get_coords(label, &bounds);
        point = {(bounds.x1 + bounds.x2) / 2, (bounds.y1 + bounds.y2) / 2};
        if (point.y >= viewport.y1 + 4 && point.y <= viewport.y2 - 4) return lv_obj_get_scroll_y(pane);
        int high = viewport.y1 + 32, low = viewport.y2 - 32;
        bool up = point.y > viewport.y2 - 4;
        settings_drag((viewport.x1 + viewport.x2) / 2, up ? low : high, up ? high : low);
    }
    throw std::runtime_error(std::string("Finger could not reach Settings row: ") + name);
}
int tap_setting(const char *name)
{
    lv_point_t point;
    int scroll = show_setting(name, point);
    tap(point.x, point.y);
    return scroll;
}

bool setting_says(const char *name, bool on)
{
    return has_text(lv_obj_get_parent(wait_label(name)), on ? "On" : "Off");
}

void from_home(unsigned id)
{
    expect_text("Daylight");
    tap(65,20);
    tap_label("Library");
    const char *group=library_group(id),*app=library_name(id);
    if (!has_text(lv_screen_active(),app)) {
        if (!has_text(lv_screen_active(),group)) tap(25,20);
        tap_label(group);
    }
    expect(icons_drawn_true(lv_screen_active()) > 0, "Library rows show their double-size icons");
    tap_label(app);
}

void leave_program(unsigned id)
{
    if(id==1){expect_text("Daylight");return;}
    for(unsigned depth=0;depth<9 && !has_text(lv_screen_active(),"Library");++depth) tap(26,20);
    expect_text("Library");
    press_system_key();press_system_key();expect_text("Daylight");
}

void all_programs(const std::filesystem::path &directory)
{
    char report[128] = {};
    expect(programs_selftest(report, sizeof(report)), report);
    std::set<std::string> groups;
    unsigned count=0;
    for(unsigned id=1;id<=100;++id){
        if(!library_available(id))continue;
        from_home(id);
        ++count;groups.insert(library_group(id));
        if(id>=31&&id<=33)wait_label("New");
        if(id!=1 && id!=2 && id!=11 && id!=12 && id!=13 && id!=51) {
            expect_text(library_name(id));
            lv_obj_t *screen=lv_screen_active();
            auto *content=lv_obj_get_child(screen,-1);
            expect(content&&lv_obj_get_child_count(content)>0,"Program content missing");
        }
        char name[36];std::snprintf(name,sizeof(name),"app-%03u.png",id);save_png(directory/name);
        leave_program(id);
    }
    expect(count==33 && groups.size()==7,"Curated catalog coverage");
    std::printf("Launched %u programs in %zu categories through the touch Library.\n",count,groups.size());
}

void hold_voice(int phrase, unsigned milliseconds = 980, bool slide_off = false, int drift = 0,
                const std::filesystem::path &listening = {})
{
    voice_prompt_sim_phrase(phrase);
    auto *label = wait_label("Hold to talk");
    lv_area_t area;
    lv_obj_get_coords(label, &area);
    int x = (area.x1 + area.x2) / 2, y = (area.y1 + area.y2) / 2;
    touch(x, y, true);
    for (unsigned elapsed = 0; elapsed < milliseconds; elapsed += 20) {
        if (elapsed == 120) {
            if (!listening.empty()) {
                expect_text("Listening");
                expect_text("Say the same words each time.");
                expect(!has_text(lv_screen_active(), "Hold canceled"), "Retry clears the previous capture error");
                save_png(listening);
            }
            if (drift) {
                x += drift;
                touch(x, y, true);
            }
        }
        step(20);
    }
    if (slide_off) {
        y -= 30;
        touch(x, y, true);
        step(80);
    }
    touch(x, y, false);
    for (int i = 0; i < 5; ++i) step(40);
}

void expect_voice_badge_motion(const std::vector<uint16_t> &first)
{
    unsigned changed = 0;
    // Calculator is stationary below its system header. The title, icon and
    // listening label sit inside the wavy rim and should stay legible.
    for (int y = 40; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            size_t index = y * width + x;
            if (pixels[index] == first[index]) continue;
            int dx = x - width / 2;
            int dy = y - height / 2;
            int radius_squared = dx * dx + dy * dy;
            expect(radius_squared >= 54 * 54 && radius_squared <= 88 * 88,
                   "Only the edge of the listening badge moves above Calculator");
            ++changed;
        }
    }
    expect(changed >= 24, "The listening badge visibly changes shape during one hold");
    expect_pixel(width / 2 - 35, height / 2, KIT_ROYAL, "The moving badge has a solid royal-blue face");
}

void test_voice_bezel(const std::filesystem::path &directory)
{
    from_home(41);
    tap_label("AC");
    tap_label("7");
    tap_label("2");
    expect_text("72");

    enum class Outcome { wake, mismatch, drift, alarm, match };
    auto exercise = [&](Outcome outcome) {
        voice_prompt_sim_phrase(outcome == Outcome::mismatch ? 4 : 0);
        unsigned previous_wakes = ui_touch_wakes();
        if (outcome == Outcome::wake) ui_touch_set_asleep(1);
        touch(160, 264, true);
        bool saw_title = false, saw_listening = false;
        std::vector<uint16_t> first_frame;
        for (unsigned elapsed = 20; elapsed <= 1800; elapsed += 20) {
            step(20);
            bool title = has_text(lv_layer_top(), "Hold to talk");
            bool listening = has_text(lv_layer_top(), "Listening");
            if (elapsed <= 800 || outcome == Outcome::wake)
                expect(!title && !listening, "Voice overlay waits for an awake long press");
            saw_title |= title;
            saw_listening |= listening;
            expect(ui_showing_app() == 41, "Holding the bezel keeps the current application open");
            if (outcome == Outcome::match && elapsed == 1400) {
                expect(listening, "Listening appears above the calculator");
                save_png(directory / "voice-bezel-listening.png");
                first_frame.assign(pixels.begin(), pixels.end());
            }
            if (outcome == Outcome::match && elapsed == 1640) {
                expect(listening, "The second animation frame belongs to the same active capture");
                save_png(directory / "voice-bezel-listening-wave.png");
                expect_voice_badge_motion(first_frame);
            }
        }
        if (outcome == Outcome::wake) {
            expect(ui_touch_wakes() == previous_wakes + 1, "A sleeping bezel contact only wakes the display");
        } else {
            expect(saw_title && saw_listening, "Center bezel shows the voice prompt and listening state");
        }
        int release_x = 160;
        if (outcome == Outcome::drift) {
            release_x = 202;
            touch(release_x, 264, true);
            step(20);
        }
        if (outcome == Outcome::alarm) voice_prompt_sim_alarm(true);
        touch(release_x, 264, false);
        for (unsigned i = 0; i < 8; ++i) step(20);
        if (outcome == Outcome::alarm) voice_prompt_sim_alarm(false);
        expect(!has_text(lv_layer_top(), "Listening"), "Release closes the listening overlay");
        expect(!has_text(lv_layer_top(), "Open app") && !has_text(lv_screen_active(), "Open app"),
               "The bezel never presents an extra confirmation");
        if (outcome == Outcome::match) {
            expect(ui_showing_app() == 13, "Releasing a matched phrase opens Focus Timer");
        } else {
            expect(ui_showing_app() == 41, "An unrecognized or interrupted hold keeps Calculator open");
            expect_text("72");
        }
    };
    exercise(Outcome::wake);
    exercise(Outcome::mismatch);
    exercise(Outcome::drift);
    exercise(Outcome::alarm);
    exercise(Outcome::match);
    press_system_key();
    press_system_key();
    expect_text("Daylight");
}

void test_voice_shortcuts(const std::filesystem::path &directory)
{
    from_home(VOICE_SHORTCUT_APP_ID);
    expect_text("Teach a shortcut");
    expect_text("Pick an app. Say a phrase 3 times.");
    expect(!has_text(lv_screen_active(), "Hold to talk"), "First use starts with choosing an app");
    save_png(directory / "voice-first-use.png");
    tap_label("Focus Timer");
    expect_text("Example 1 of 3");
    expect_text("Try 'focus now'");
    save_png(directory / "voice-teach.png");
    tap_label("Hold to talk");
    expect_text("Keep holding while you speak.");
    expect_text("Example 1 of 3");
    hold_voice(-1);
    expect_text("No clear phrase. Try again.");
    hold_voice(0, 780, true);
    expect_text("Hold canceled");
    expect_text("Example 1 of 3");
    hold_voice(0, 980, false, 18, directory / "voice-listening.png");
    expect_text("Example 2 of 3");
    hold_voice(0);
    expect_text("Example 3 of 3");
    hold_voice(0);
    expect_text("Phrase saved");
    expect_text("Edit phrase");
    expect_text("Hold the circle below the screen to use a shortcut");
    save_png(directory / "voice-shortcuts.png");
    tap_label("Daily Alarm");
    hold_voice(0);
    hold_voice(0);
    hold_voice(0);
    expect_text("Too similar. Try a different phrase.");
    expect_text("Example 1 of 3");
    tap_label("Cancel");
    tap_label("Daily Alarm");
    // Fixture 5 supplies 90 voiced frames, between the old 68-frame ceiling and 112.
    auto hold_long_phrase = [] { hold_voice(5, 2120); };
    hold_long_phrase();
    expect_text("Example 2 of 3");
    hold_long_phrase();
    expect_text("Example 3 of 3");
    hold_long_phrase();
    expect_text("Phrase saved");
    leave_program(VOICE_SHORTCUT_APP_ID);
    from_home(VOICE_SHORTCUT_APP_ID);
    hold_long_phrase();
    expect_text("Heard a shortcut");
    expect_text("Daily Alarm");
    expect_text("Open app");
    tap_label("Cancel");
    tap_label("Daily Alarm");
    tap_label("Forget phrase");
    tap_label("Forget phrase");
    expect_text("Phrase forgotten");
    expect_text("Edit phrase");
    hold_voice(4);
    expect_text("No shortcut matched");
    voice_prompt_sim_alarm(true);
    hold_voice(0, 160);
    expect_text("Microphone busy. Try again.");
    voice_prompt_sim_alarm(false);
    auto *alarm = lv_timer_create([](lv_timer_t *) { voice_prompt_sim_alarm(true); }, 160, nullptr);
    lv_timer_set_repeat_count(alarm, 1);
    hold_voice(0);
    voice_prompt_sim_alarm(false);
    expect(!has_text(lv_screen_active(), "Open app"), "An alarm preempts a held voice prompt");
    hold_voice(0);
    expect_text("Open app");
    voice_prompt_sim_alarm(true);
    voice_prompt_sim_alarm(false);
    tap_label("Open app");
    expect(ui_showing_app() == VOICE_SHORTCUT_APP_ID && !has_text(lv_screen_active(), "Open app"),
           "A proposal cannot survive an alarm that started and ended before the next screen refresh");
    hold_voice(0);
    expect_text("Heard a shortcut");
    expect_text("Open app");
    expect(ui_showing_app() == VOICE_SHORTCUT_APP_ID, "A voice match alone cannot open an app");
    save_png(directory / "voice-proposed.png");
    tap_label("Cancel");
    expect_text("Hold to talk");
    hold_voice(0, 2400);
    expect_text("Open app");
    for (int i = 0; i < 30; ++i) step(450);
    expect_text("Shortcut expired");
    hold_voice(0);
    expect_text("Open app");
    expect(lock_set("2468"), "Switchboard check can set a temporary simulator PIN");
    ui_lock();
    expect(lock_locked(), "Pending voice proposal is covered by the lock");
    expect(lock_open("2468") == LOCK_RIGHT, "Temporary simulator PIN unlocks");
    lock_clear();
    expect_text("Hold to talk");
    expect(!has_text(lv_screen_active(), "Open app"), "The lock discards an unconfirmed voice proposal");
    hold_voice(0);
    expect_text("Open app");
    tap_label("Open app");
    expect(ui_showing_app() == 13, "Confirmation opens the displayed shortcut");
    leave_program(13);
    test_voice_bezel(directory);
    from_home(VOICE_SHORTCUT_APP_ID);
    tap_label("Focus Timer");
    tap_label("Forget phrase");
    expect_text("Forget this phrase?");
    tap_label("Forget phrase");
    expect_text("Phrase forgotten");
    leave_program(VOICE_SHORTCUT_APP_ID);
    std::puts("Voice Shortcuts passed: teach, release, cancel, timeout, alarm interruption, local persistence and confirmation.");
}

void fill_text(const char *value)
{
    auto *box=find_class(lv_screen_active(),&lv_textarea_class);
    expect(box!=nullptr,"Text area missing");
    lv_textarea_set_text(box,value);
}

lv_obj_t *browser_viewport()
{
    auto *page = lv_obj_get_child(lv_screen_active(), -1);
    for (uint32_t i = 0; i < lv_obj_get_child_count(page); ++i) {
        auto *view = lv_obj_get_child(page, i);
        if (lv_obj_has_flag(view, LV_OBJ_FLAG_SCROLLABLE) && lv_obj_get_scroll_dir(view) == LV_DIR_VER) return view;
    }
    return nullptr;
}

void tap_browser_link(const char *name)
{
    auto *viewport = browser_viewport();
    auto *label = viewport ? find_label(viewport, name) : nullptr;
    expect(label, (std::string("Missing browser link: ") + name).c_str());
    lv_obj_scroll_to_view_recursive(label, LV_ANIM_OFF);
    lv_obj_update_layout(lv_screen_active());
    label = find_label(viewport, name);
    expect(label, (std::string("Missing browser link after scrolling: ") + name).c_str());
    lv_area_t bounds;
    lv_obj_get_coords(label, &bounds);
    tap(bounds.x1 + 8, (bounds.y1 + bounds.y2) / 2);
}

void test_browser(const std::filesystem::path &directory)
{
    from_home(BROWSER_APP_ID);
    char motion[200] = "";
    expect(browser_check_scroll(motion, sizeof(motion)), motion);
    std::printf("Browser touch stress passed: %s.\n", motion);
    tap_label("Search or address");
    fill_text("daylight.test");
    tap_label("Go");
    wait_label("Open a second page");
    save_png(directory / "browser-page.png");
    auto *reader = browser_viewport();
    expect(reader, "Browser renders a row window");
    uint32_t builds = kit_last().serial;
    move_finger(156, 191, 3);
    for (int i = 1; i <= 10; ++i) move_finger(156, 191 - 9*i, 2);
    lift_finger(156, 101);
    step(350);
    expect(lv_obj_get_scroll_y(reader) > 45 && reader == browser_viewport() && kit_last().serial == builds,
           "The same reader scrolls and keeps its momentum without rebuilding");
    lv_obj_scroll_to_y(reader, 80, LV_ANIM_OFF);
    auto *jump = wait_label("Jump to the end");
    lv_area_t link_bounds;
    lv_obj_get_coords(jump, &link_bounds);
    int start_y = (link_bounds.y1 + link_bounds.y2) / 2;
    int start_scroll = lv_obj_get_scroll_y(reader);
    move_finger(100, start_y, 3);
    for (int i = 1; i <= 12; ++i) move_finger(100, start_y - i * 6, 2);
    expect(lv_obj_get_scroll_y(reader) >= start_scroll + 66,
           "A single drag keeps moving after its pressed link leaves the recycled window");
    lift_finger(100, start_y - 72);
    step(350);
    lv_obj_scroll_to_y(reader, 0, LV_ANIM_OFF);
    tap_browser_link("Open a second page");
    wait_label("Second browser page");
    tap_label("Back");
    wait_label("Daylight browser test");
    tap_label("Bookmark");
    wait_label("Bookmark added");
    tap_label("My pages");
    tap_label("Daylight browser test");
    wait_label("Open a second page");
    tap_label("Save page");
    wait_label("Page saved to SD");
    tap_label("Saved");
    tap_label("Daylight browser test");
    wait_label("Offline copy");
    wait_label("Open a second page");
    save_png(directory / "browser-offline.png");
    tap_label("Offline");
    tap_label("Daylight browser test");
    wait_label("Offline copy");
    auto *offline_reader = browser_viewport();
    tap_browser_link("Jump to the end");
    expect(lv_obj_get_scroll_y(offline_reader) > 600, "An offline section link jumps without loading the network");
    tap_label("Back");
    expect(lv_obj_get_scroll_y(offline_reader) < 200, "Back restores the reading position before the jump");
    char state[320];
    browser_report(state, sizeof(state));
    expect(std::strstr(state, "offline=1") && std::strstr(state, "bookmarks=1"),
           "Offline snapshot contains links and its bookmark persists");
    tap_label("https://daylight.test/");
    fill_text("https://daylight.test/next#this-is-a-long-address-that-should-stay-on-one-line");
    tap_label("Go");
    wait_label("Second browser page");
    auto *body = lv_obj_get_child(lv_screen_active(), -1);
    auto *address = lv_obj_get_child(lv_obj_get_child(body, 0), 0);
    expect(address && lv_obj_get_height(address) == lv_font_get_line_height(KIT_BODY),
           "The address bar stays one line for a long URL");
    save_png(directory / "browser-long-address.png");

    tap(120, 57);
    wait_label("Search or address");
    tap_label("Clear");
    expect(!*keyboard_text(), "Clear replaces an existing address with an empty search field");
    fill_text("cores3 documentation");
    tap_label("Go");
    wait_label("Browser search result");
    save_png(directory / "browser-search.png");
    tap_browser_link("Browser search result");
    wait_label("Second browser page");

    expect(browser_open_address("https://daylight.test/images"), "Open page with both image formats");
    wait_label("Images browser test");
    reader = browser_viewport();
    expect(reader, "Inline images use the same reader");
    builds = kit_last().serial;
    auto wait_images = [&](const char *wanted) {
        for (int i = 0; i < 200; ++i) {
            browser_report(state, sizeof(state));
            if (std::strstr(state, wanted)) return;
            step(20);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        throw std::runtime_error(std::string("Browser images did not finish: ") + state);
    };
    wait_images("loaded=1");
    expect(lv_obj_get_scroll_y(reader) == 0, "First image does not move the page");
    save_png(directory / "browser-image-png.png");
    move_finger(156, 198, 3);
    for (int i = 1; i <= 12; ++i) move_finger(156, 198 - 7*i, 2);
    expect(lv_obj_get_scroll_y(reader) > 50, "Drag moves across a decoded image");
    lift_finger(156, 114);
    for (int frame = 0; frame < 100; ++frame) step(16);
    lv_obj_scroll_to_y(reader, 160, LV_ANIM_OFF);
    step(16);
    int image_scroll = lv_obj_get_scroll_y(reader);
    wait_images("loaded=2");
    if (reader != browser_viewport() || kit_last().serial != builds || lv_obj_get_scroll_y(reader) != image_scroll) {
        std::fprintf(stderr, "Image reader=%d builds=%u/%u scroll=%d/%d\n", reader == browser_viewport(),
                     kit_last().serial, builds, lv_obj_get_scroll_y(reader), image_scroll);
        throw std::runtime_error("Both images decode without rebuilding or moving the reader");
    }
    save_png(directory / "browser-image-jpeg.png");
    tap(156, 135);
    wait_images("view=2 detail=ready image=96x54");
    wait_images("previews=1");
    char slide_result[180] = "Live preview check did not finish";
    expect(browser_check_slide(slide_result, sizeof(slide_result)), slide_result);
    lv_area_t link;
    move_finger(160, 105, 2);
    move_finger(178, 170, 2);
    lift_finger(178, 170);
    wait_images("view=2 detail=ready");
    move_finger(160, 105, 2);
    move_finger(245, 105, 2);
    move_finger(170, 105, 2);
    lift_finger(170, 105);
    wait_images("view=2 detail=ready");
    expect(browser_check_swipe_viewer(-1), "Swipe right to the previous image");
    wait_images("view=1 ");
    expect(!browser_viewer_control_area(BROWSER_VIEWER_LINK, &link), "An unlinked selection hides Open link");
    expect(browser_check_swipe_viewer(-1), "Swipe right at the first image completes");
    wait_images("view=1 ");
    expect(browser_check_swipe_viewer(1), "Swipe left to the next image during loading");
    wait_images("view=2 detail=ready image=96x54");
    expect(browser_viewer_control_area(BROWSER_VIEWER_LINK, &link), "The current linked image offers Open link again");
    expect(browser_check_swipe_viewer(1), "Swipe left at the last image completes");
    wait_images("view=2 detail=ready");
    auto zoom_is_fit = [] {
        unsigned zoom = 0;
        return browser_viewer_report(&zoom, nullptr, nullptr, nullptr, nullptr) && zoom == 100;
    };
    tap(155, 114);
    step(330);
    tap(155, 114);
    expect(zoom_is_fit(), "Separated taps do not act as a double tap");
    tap(190, 114);
    expect(zoom_is_fit(), "Taps on distant points do not act as a double tap");
    move_finger(190, 114, 2);
    move_finger(225, 114, 2);
    lift_finger(225, 114);
    tap(190, 114);
    expect(zoom_is_fit(), "A drag cancels a pending double tap");
    step(330);
    const lv_point_t over_controls[2] = {{150, 114}, {170, 228}};
    const lv_point_t inside_canvas[2] = {{120, 120}, {210, 145}};
    expect(ui_check_pointer_pinch(pointer, over_controls, inside_canvas) && zoom_is_fit(),
           "A pinch that starts on a control cannot capture the canvas mid-gesture");
    char viewer_result[180] = "Viewer controls did not finish";
    // Fail the idle guard just before panning. A second failed read must
    // stop the test without interpreting its next stroke as Back.
    invalid_pan_reports = 2;
    expect(!browser_check_viewer(viewer_result, sizeof(viewer_result)) && !invalid_pan_reports &&
           std::strstr(viewer_result, "center drag") && browser_viewer_active(),
           "Repeated invalid reports stop the check and keep the image open");
    touch(160, 112, false);
    invalid_pan_reports = 1;
    pressed = true;
    expect(!ui_check_pointer_idle(pointer) && !invalid_pan_reports,
           "A finger still on the screen blocks injection after an invalid sample");
    touch(160, 112, false);
    lv_area_t fit_after_cancel;
    expect(browser_viewer_control_area(BROWSER_VIEWER_FIT, &fit_after_cancel), "Fit available after cancellation");
    tap((fit_after_cancel.x1 + fit_after_cancel.x2) / 2, (fit_after_cancel.y1 + fit_after_cancel.y2) / 2);
    expect(zoom_is_fit(), "Fit still works after a confirmed lift");
    invalid_pan_reports = 1;
    expect(browser_check_viewer(viewer_result, sizeof(viewer_result)), viewer_result);
    expect(!invalid_pan_reports, "One invalid sample is followed by a fresh idle read before panning");
    int initial_pan_x = 0, final_pan_x = 0;
    browser_viewer_report(nullptr, &initial_pan_x, nullptr, nullptr, nullptr);
    expect(browser_check_swipe_viewer(-1), "Horizontal drag completes when zoomed");
    wait_images("view=2 detail=ready image=96x54");
    browser_viewer_report(nullptr, &final_pan_x, nullptr, nullptr, nullptr);
    expect(initial_pan_x != final_pan_x, "Horizontal drag moves the zoomed image without selecting its neighbor");
    expect_pixel(72, 21, KIT_INK, "The viewer header covers the page beneath it");
    expect_pixel(220, 228, KIT_INK, "The viewer footer covers the reader controls");
    save_png(directory / "browser-image-zoom.png");
    expect(browser_check_close_viewer(), "The viewer Back button returns to the reader");
    expect(reader == browser_viewport() && lv_obj_get_scroll_y(reader) == image_scroll,
           "Closing the viewer preserves the reader and its scroll position");
    tap(156, 135);
    expect(browser_viewer_control_area(BROWSER_VIEWER_LINK, &link), "Linked images still offer Open link");
    tap((link.x1 + link.x2) / 2, (link.y1 + link.y2) / 2);
    wait_label("Second browser page");
    tap_label("Back");
    tap_label("Save page");
    wait_label("Page and images saved");
    tap_label("Saved");
    tap_label("Images browser test");
    wait_label("Offline copy");
    wait_images("embedded=2");
    expect(browser_reveal_image(1), "First offline picture has a display slot");
    wait_images("ready=00000001");
    save_png(directory / "browser-image-offline.png");
    expect(browser_reveal_image(2), "Second offline picture has a display slot");
    reader = browser_viewport();
    builds = kit_last().serial;
    image_scroll = lv_obj_get_scroll_y(reader);
    wait_images("ready=00000003");
    expect(reader == browser_viewport() && kit_last().serial == builds && lv_obj_get_scroll_y(reader) == image_scroll,
           "An embedded image reads from SD without moving or rebuilding the viewport");
    expect(browser_check_open_viewer(2), "A tap opens a saved image in the viewer");
    wait_images("view=2 detail=ready image=96x54");
    struct PreviewFrame { lv_area_t area; int translation; std::vector<uint16_t> rendered; };
    auto canvas_pixels = [](lv_area_t area) {
        std::vector<uint16_t> rendered;
        for (int y = area.y1; y <= area.y2; ++y)
            for (int x = area.x1; x <= area.x2; ++x) rendered.push_back(pixels[y * width + x]);
        return rendered;
    };
    auto preview_then_cancel = [&](int direction, const char *filename) {
        lv_area_t canvas;
        expect(browser_viewer_control_area(BROWSER_VIEWER_IMAGE, &canvas), "Viewer canvas is visible");
        lv_refr_now(nullptr);
        const auto current = canvas_pixels(canvas);
        int center_x = (canvas.x1 + canvas.x2) / 2, center_y = (canvas.y1 + canvas.y2) / 2;
        int distance = lv_area_get_width(&canvas) / 3 * direction;
        move_finger(center_x + distance, center_y, 2);
        move_finger(center_x - distance, center_y, 2);
        int offset = 0, incoming = 0;
        bool visible = false;
        lv_area_t neighbor;
        expect(browser_viewer_swipe_state(&offset, &incoming, &visible) && visible && incoming == direction &&
               offset == -2 * distance && browser_viewer_neighbor_area(&neighbor),
               "The neighboring bitmap is visible and moving while the finger is down");
        save_png(directory / filename);
        PreviewFrame held{neighbor, direction * lv_area_get_width(&canvas) + offset, canvas_pixels(neighbor)};
        move_finger(center_x + distance - direction * 12, center_y, 2);
        lift_finger(center_x + distance - direction * 12, center_y);
        lv_refr_now(nullptr);
        expect(browser_viewer_swipe_state(&offset, nullptr, &visible) && offset == 0 && !visible &&
               canvas_pixels(canvas) == current, "Sliding back and releasing restores the same image pixels");
        return held;
    };
    auto expect_same_image_at_rest = [&](const PreviewFrame &held) {
        lv_area_t at_rest = held.area;
        at_rest.x1 -= held.translation;
        at_rest.x2 -= held.translation;
        lv_refr_now(nullptr);
        // LVGL's horizontal sampling can shift by two pixels when the same scaled image is clipped.
        size_t at = 0;
        for (int y = at_rest.y1; y <= at_rest.y2; ++y) {
            for (int x = at_rest.x1; x <= at_rest.x2; ++x) {
                bool matched = false;
                for (int sample = std::max(0, x - 2); sample <= std::min(width - 1, x + 2); ++sample)
                    matched = matched || pixels[y * width + sample] == held.rendered[at];
                expect(matched, "The held preview shows the selected neighbor's actual pixels");
                ++at;
            }
        }
    };
    wait_images("previews=1");
    auto previous = preview_then_cancel(-1, "browser-saved-previous-preview.png");
    wait_images("view=2 detail=ready image=96x54");
    expect(browser_check_swipe_viewer(-1), "Swipe right to the previous saved image");
    wait_images("view=1 detail=ready image=112x60");
    expect_same_image_at_rest(previous);
    wait_images("previews=2");
    auto next = preview_then_cancel(1, "browser-saved-next-preview.png");
    wait_images("view=1 detail=ready image=112x60");
    expect(browser_check_swipe_viewer(1), "Swipe left to the next saved image");
    wait_images("view=2 detail=ready image=96x54");
    expect_same_image_at_rest(next);
    expect(browser_check_viewer(viewer_result, sizeof(viewer_result)), viewer_result);
    save_png(directory / "browser-image-offline-zoom.png");
    lv_area_t fit;
    expect(browser_viewer_control_area(BROWSER_VIEWER_FIT, &fit), "Saved viewers offer Fit after zooming");
    tap((fit.x1 + fit.x2) / 2, (fit.y1 + fit.y2) / 2);
    expect(zoom_is_fit() && browser_check_swipe_viewer(-1), "Fit restores sideways paging on saved images");
    wait_images("view=1 detail=ready image=112x60");
    expect(browser_check_close_viewer(), "Back closes the saved image viewer");
    expect(reader == browser_viewport() && lv_obj_get_scroll_y(reader) == image_scroll,
           "Back keeps the original position after switching saved images");

    expect(browser_open_address("https://daylight.test/webp"), "Open a WebP page");
    wait_label("WebP browser test");
    wait_images("loaded=1");
    expect_pixel(155, 151, 0x2945F7, "Opaque WebP keeps its blue in RGB565");
    expect_pixel(165, 151, 0xFFDB63, "Opaque WebP keeps its yellow in RGB565");
    save_png(directory / "browser-image-webp.png");
    leave_program(BROWSER_APP_ID);
    std::puts("Browser navigation, search, live/offline swipe previews and cancellation, pinch, double-tap and pan passed.");
}

// The shared keyboard draws its keys itself, so tests ask it where a key is and
// then touch that spot like a finger would.
lv_point_t key_point(uint32_t key)
{
    lv_point_t at;
    if (!keyboard_key_point(key, &at)) {
        char name[48];
        std::snprintf(name, sizeof(name), "Keyboard page has no key %u '%c'", unsigned(key), key >= 32 ? char(key) : '?');
        throw std::runtime_error(name);
    }
    return at;
}

void tap_key(uint32_t key)
{
    auto at = key_point(key);
    touch(at.x, at.y, true);
    step(30);
    touch(at.x, at.y, false);
    step(30);
}

void hold_key(uint32_t key, int milliseconds)
{
    auto at = key_point(key);
    touch(at.x, at.y, true);
    for (int spent = 0; spent < milliseconds; spent += 15) step(15);
    touch(at.x, at.y, false);
    step(30);
}

// Types the way a person would: Shift for a capital, the symbol pages for
// anything the letters do not carry, then back to the letters.
void type_keys(const char *text)
{
    lv_point_t unused;
    for (const char *c = text; *c; ++c) {
        uint32_t key = uint8_t(*c);
        if (*c >= 'A' && *c <= 'Z') {
            tap_key(KEYBOARD_SHIFT);
            tap_key(key + 32);
        } else if (keyboard_key_point(key, &unused)) tap_key(key);
        else {
            tap_key(KEYBOARD_SYMBOLS);
            if (!keyboard_key_point(key, &unused)) tap_key(KEYBOARD_MORE);
            tap_key(key);
            tap_key(KEYBOARD_LETTERS);
        }
    }
}

void expect_typed(const char *wanted, const char *what)
{
    if (std::strcmp(keyboard_text(), wanted))
        throw std::runtime_error(std::string(what) + ": field holds \"" + keyboard_text() + "\", expected \"" + wanted + "\"");
}

void test_keyboard(const std::filesystem::path &directory)
{
    char report[160] = "";
    expect(keyboard_selftest(report, sizeof(report)), report);
    expect(lang_selftest(report, sizeof(report)), report);
    expect(apps_selftest(report, sizeof(report)), report);
    expect(kit_selftest(report, sizeof(report)), report);
    expect(events_selftest(report, sizeof(report)), report);
    expect(settings_selftest(report, sizeof(report)), report);
    expect(worker_selftest(report, sizeof(report)), report);
    expect(crashlog_selftest(report, sizeof(report)), report);
    expect(wifi_app_selftest(), "Wi-Fi returns to the previous network, or the strongest saved one");

    from_home(21);tap_label("Internal");tap_label("Menu");tap_label("New folder");
    expect(keyboard_is_open(), "Files opens the shared keyboard");
    lv_point_t none;
    // The stock LVGL keyboard is not even compiled in (LV_USE_KEYBOARD 0).

    // Capitals, digits and punctuation without leaving the field.
    type_keys("Trip 2026, ok!");
    expect_typed("Trip 2026, ok!", "Letters, Shift and the symbol page");
    save_png(directory/"keyboard-text.png");

    // Shift is for one letter; tapped twice it locks until tapped again.
    for (int i = 0; i < 14; ++i) tap_key(KEYBOARD_ERASE);
    tap_key(KEYBOARD_SHIFT);tap_key('a');tap_key('b');
    expect_typed("Ab", "Shift lasts one letter");
    tap_key(KEYBOARD_SHIFT);tap_key(KEYBOARD_SHIFT);tap_key('c');tap_key('d');
    tap_key(KEYBOARD_SHIFT);tap_key('e');
    expect_typed("AbCDe", "A second tap on Shift locks capitals");

    // Holding a key types the character in its corner.
    auto q = key_point('q'), w = key_point('w'), space = key_point(' ');
    touch(q.x, q.y, true);
    for (int spent = 0; spent < 450; spent += 15) step(15);
    save_png(directory/"keyboard-hold.png");
    touch(q.x, q.y, false);step(30);
    hold_key('h', 450);
    expect_typed("AbCDe1-", "Holding q and h types 1 and -");

    // A press that slides to the neighbour types the neighbour; one that
    // slides up out of the keys types nothing.
    touch(q.x, q.y, true);step(30);
    for (int x = q.x; x <= w.x; x += 8) {touch(x, q.y, true);step(15);}
    touch(w.x, w.y, true);step(15);touch(w.x, w.y, false);step(30);
    expect_typed("AbCDe1-w", "Sliding to the next key corrects a miss");
    touch(q.x, q.y, true);step(30);
    for (int y = q.y; y > q.y - 60; y -= 10) {touch(q.x, y, true);step(15);}
    touch(q.x, q.y - 60, false);step(30);
    expect_typed("AbCDe1-w", "Sliding off the keys cancels the press");

    // The edge of a short row still belongs to its end keys.
    auto a = key_point('a'), l = key_point('l');
    touch(2, a.y, true);step(30);touch(2, a.y, false);step(30);
    touch(317, l.y, true);step(30);touch(317, l.y, false);step(30);
    expect_typed("AbCDe1-wal", "Row edges type the end keys");

    // Dragging along the space bar moves the cursor instead of typing a space.
    touch(space.x, space.y, true);step(30);
    for (int x = space.x; x >= space.x - 30; x -= 5) {touch(x, space.y, true);step(15);}
    touch(space.x - 30, space.y, false);step(30);
    tap_key('x');
    expect_typed("AbCDe1-xwal", "Space-bar drag moves the cursor three places");
    tap_key(' ');
    expect_typed("AbCDe1-x wal", "A plain tap on the space bar still types a space");

    // A tap in the text puts the cursor there.
    auto *field = find_class(lv_screen_active(), &lv_textarea_class);
    tap(9, 48);tap_key('z');
    expect_typed("zAbCDe1-x wal", "Tapping the start of the text moves the cursor there");
    lv_textarea_set_cursor_pos(field, 1);tap_key(KEYBOARD_ERASE);
    // Holding Erase repeats, then stops when the finger lifts.
    lv_textarea_set_cursor_pos(field, LV_TEXTAREA_CURSOR_LAST);
    hold_key(KEYBOARD_ERASE, 900);
    size_t left = std::strlen(keyboard_text());
    expect(left >= 4 && left <= 8, "Holding Erase removes several characters, not one or all");
    for (int i = 0; i < 20; ++i) step(15);
    expect(std::strlen(keyboard_text()) == left, "Erase stops when released");

    // A refused name keeps the keyboard and what was typed, with the reason on top.
    fill_text("a/b");tap_label("Save");
    wait_label("Use a short name without / or special characters");
    expect_typed("a/b", "A refused name stays for correcting");
    save_png(directory/"keyboard-refused.png");
    tap_key(KEYBOARD_ERASE);wait_label("New folder");
    expect(find_class(lv_screen_active(), &lv_textarea_class) == field, "The same keyboard stays open after a refusal");

    // Reopening with the text the keyboard itself holds keeps that text, and
    // the keyboard goes when its owner does.
    fill_text("Carried over");
    {
        keyboard_t again{};
        again.title = "Again";again.value = keyboard_text();again.limit = 20;again.kind = KEYS_TEXT;
        lv_obj_t *owner = lv_obj_create(lv_screen_active());
        expect(keyboard_open(owner, &again) != nullptr, "Keyboard reopens on its own text");
        expect_typed("Carried over", "Text handed back to keyboard_open survives the reopen");
        lv_obj_delete(owner);
        expect(!keyboard_is_open(), "Deleting the owner closes the keyboard");
    }
    tap(26, 20);wait_label("Menu");tap_label("Menu");tap_label("New folder");
    // The app's page going away takes the keyboard with it.
    tap_label("Cancel");wait_label("Menu");
    expect(!keyboard_is_open(), "Cancel closes the keyboard");
    tap_label("Menu");tap_label("New folder");expect(keyboard_is_open(), "Keyboard reopens");
    press_system_key();press_system_key();expect_text("Daylight");
    expect(!keyboard_is_open(), "Leaving the app closes the keyboard");

    // Sentences start with a capital, and Enter adds a line in a long text.
    from_home(24);tap_label("Quick note");wait_label("Edit draft");
    type_keys("hi. ok");tap_key(KEYBOARD_ENTER);type_keys("go");
    expect_typed("Hi. Ok\nGo", "Sentence capitals and a new line");
    save_png(directory/"keyboard-note.png");

    // The globe key changes the letters to Russian and back. Shift, sentence
    // capitals, the symbol pages and Erase work the same there.
    for (int i = 0; i < 9; ++i) tap_key(KEYBOARD_ERASE);
    expect_typed("", "The draft is empty again");
    tap_key(KEYBOARD_LANGUAGE);
    expect(!keyboard_key_point('q', &none) && keyboard_key_point(0x439, &none), "The globe key shows the Russian letters");
    for (char32_t c : std::u32string(U"привет. да")) tap_key(c == U' ' ? ' ' : c == U'.' ? '.' : uint32_t(c));
    expect_typed("Привет. Да", "Russian letters, with sentence capitals");
    save_png(directory/"keyboard-russian.png");
    tap_key(KEYBOARD_SYMBOLS);tap_key('7');tap_key(KEYBOARD_LETTERS);
    expect(keyboard_key_point(0x439, &none), "The symbol page returns to the Russian letters");
    // Holding е types ё, holding it longer its digit; holding ь types ъ.
    tap_key(' ');
    hold_key(0x435, 450);hold_key(0x435, 900);hold_key(0x44C, 450);
    {
        auto e = key_point(0x435);
        tap_key(KEYBOARD_SHIFT);
        touch(e.x, e.y, true);
        for (int spent = 0; spent < 450; spent += 15) step(15);
        save_png(directory/"keyboard-russian-hold.png");
        touch(e.x, e.y, false);step(30);
    }
    tap_key(0x436);
    expect_typed("Привет. Да7 ё5ъЁж", "Held Russian keys, and Shift for a held letter");
    tap_key(KEYBOARD_ERASE);tap_key(KEYBOARD_ERASE);
    expect_typed("Привет. Да7 ё5ъ", "Erase takes a whole Russian letter");
    tap_label("Cancel");
    for (unsigned depth = 0; depth < 4 && !has_text(lv_screen_active(), "Library"); ++depth) {
        if (has_text(lv_screen_active(), "Discard")) tap_label("Discard"); else tap(26, 20);
    }
    leave_program(24);

    // The limit is the app's room in bytes, and a letter is never cut in half.
    {
        lv_obj_t *owner = lv_obj_create(lv_screen_active());
        keyboard_t small{};
        small.title = "Имя";small.limit = 5;small.kind = KEYS_TEXT;
        expect(keyboard_open(owner, &small) != nullptr, "A second field opens");
        expect(keyboard_key_point(0x439, &none), "The next field starts with the language used last");
        tap_key(0x43A);tap_key(0x43E);tap_key(0x442);tap_key('.');tap_key('.');
        expect_typed("ко.", "Two Russian letters and one sign fill five bytes");
        small.secret = true;
        expect(keyboard_open(owner, &small) != nullptr, "A secret field opens");
        expect(keyboard_key_point('q', &none), "A secret starts with English letters");
        tap_key(KEYBOARD_LANGUAGE);tap_key(KEYBOARD_LANGUAGE);
        expect(keyboard_key_point('q', &none), "The globe key goes back to English");
        small.secret = false;
        expect(keyboard_open(owner, &small) != nullptr, "A plain field opens");
        expect(keyboard_key_point('q', &none), "English was the language used last");
        lv_obj_delete(owner);step(30);
        expect(!keyboard_is_open(), "Deleting the owner closes the keyboard");
    }

    // A field that only takes an address gets the pad: no letters to mistype.
    from_home(71);tap_label("IP and DNS");tap_label("DNS  Auto");wait_label("DNS server");
    expect(!keyboard_key_point('q', &none) && !keyboard_key_point(KEYBOARD_SHIFT, &none), "Address fields use the number pad");
    tap_key('9');tap_key('.');tap_key('9');tap_key('.');tap_key('9');tap_key('.');tap_key('9');
    save_png(directory/"keyboard-pad.png");
    for (int i = 0; i < 12; ++i) tap_key('8');
    expect_typed("9.9.9.988888888", "The pad stops at the length an address can have");
    tap_label("Cancel");wait_label("DNS  Auto");leave_program(71);
    std::puts("Shared keyboard passed: capitals, hold, slide, cursor drag, repeat, refusal, pads, Russian letters and clean-up.");
}

uint16_t ink565(uint32_t rgb)
{
    return uint16_t(((rgb >> 19) & 31) << 11 | ((rgb >> 10) & 63) << 5 | ((rgb >> 3) & 31));
}

void expect_pixel(int x, int y, uint32_t rgb, const char *what)
{
    lv_refr_now(nullptr);
    if (pixels[y * width + x] != ink565(rgb)) {
        char note[160];
        std::snprintf(note, sizeof(note), "%s: pixel %d,%d is %04x, expected %04x", what, x, y,
                      unsigned(pixels[y * width + x]), unsigned(ink565(rgb)));
        throw std::runtime_error(note);
    }
}

// Wi-Fi, Bluetooth and the battery are one block of icons, the same on Home
// and in app headers.
struct StatusSpots { int dot_x, dot_y, inner_x, inner_y, outer_x, outer_y, rune_x, rune_y, shell_x, shell_y, charge_x, charge_y, bolt_x, bolt_y; lv_area_t wifi, bluetooth, battery; };
StatusSpots status_spots()
{
    StatusSpots s{};
    expect(status_icons_places(&s.wifi, &s.bluetooth, &s.battery), "Status icons are on screen");
    s.dot_x = s.wifi.x1 + 6;s.dot_y = s.wifi.y1 + 10;
    s.inner_x = s.wifi.x1 + 6;s.inner_y = s.wifi.y1 + 4;
    s.outer_x = s.wifi.x1 + 6;s.outer_y = s.wifi.y1;
    s.rune_x = s.bluetooth.x1 + 4;s.rune_y = s.bluetooth.y1;
    s.shell_x = s.battery.x1;s.shell_y = s.battery.y1;
    s.charge_x = s.battery.x1 + 3;s.charge_y = s.battery.y1 + 3;
    s.bolt_x = s.battery.x1 + 6;s.bolt_y = s.battery.y1 + 5; // the bolt's bar
    return s;
}

// Bringing a page up to date keeps its place: same objects, same scroll
// position, and only what changed is painted.
void test_in_place()
{
    from_home(3);
    auto *name=wait_label("Metronome");
    auto *row=lv_obj_get_parent(name),*box=lv_obj_get_parent(row),*list=lv_obj_get_parent(box);
    auto *pin=lv_obj_get_child(box,1);
    expect(lv_obj_get_child_count(list)<12,"The app list builds only the rows near its window");
    lv_obj_scroll_to_view_recursive(pin,LV_ANIM_OFF);lv_obj_update_layout(lv_screen_active());step(40);
    int scrolled=lv_obj_get_scroll_y(list);
    expect(scrolled>100,"The app list scrolled down to Metronome");
    auto tap_pin=[&]{lv_area_t at;lv_obj_get_coords(pin,&at);tap((at.x1+at.x2)/2,(at.y1+at.y2)/2);};
    tap_pin();
    expect(lv_obj_get_parent(wait_label("Metronome"))==row && lv_obj_get_parent(row)==box,"Pinning kept the same row");
    expect(lv_obj_get_scroll_y(list)==scrolled,"Pinning kept the list where it was");
    expect(said("Unpin")==lv_label_get_text(lv_obj_get_child(pin,0)),"The button now says Unpin");
    auto did=kit_last();
    expect(did.reused>40 && did.made==0 && did.removed==0 && did.repainted==1,"Pinning repainted one button");
    tap_pin();
    expect(said("Pin")==lv_label_get_text(lv_obj_get_child(pin,0)) && lv_obj_get_scroll_y(list)==scrolled,"Unpinning restores the button");
    // A search is a different page: it starts again from the top.
    tap_label("Favorites");
    wait_label("Show all");
    expect(seek_label("Metronome")==nullptr,"Favorites lists only pinned apps");
    tap_label("Show all");
    wait_label("Favorites");
    expect(lv_obj_get_scroll_y(find_rows(lv_screen_active()))==0,"A new list starts at the top");
    expect(seek_label("Metronome")!=nullptr,"Show all lists every app again");
    // A finger drags the list a long way: rows change hands, none is missing from the window.
    auto *apps=find_rows(lv_screen_active());
    lv_obj_scroll_to_y(apps,0,LV_ANIM_OFF);step(60);
    for(int drag=0;drag<7;++drag){
        move_finger(150,190,3);
        for(int i=1;i<=8;i++)move_finger(150,190-94*i/8,2);
        lift_finger(150,96);step(160);
        lv_area_t window;lv_obj_get_coords(apps,&window);
        unsigned total=0,first=0;kit_rows_of(apps,&total,&first);
        int last=static_cast<int>(total)*42-lv_obj_get_scroll_y(apps)+window.y1-4;
        for(int y=window.y1+2;y<window.y2 && y<last;y+=8){
            bool built=false;
            for(uint32_t i=1;i<lv_obj_get_child_count(apps);++i){
                lv_area_t box;lv_obj_get_coords(lv_obj_get_child(apps,static_cast<int32_t>(i)),&box);
                built|=box.y1<=y && y<=box.y2;
            }
            expect(built,"A dragged list shows a row everywhere in its window");
        }
        expect(lv_obj_get_child_count(apps)<12,"A dragged list keeps to its few rows");
    }
    expect(lv_obj_get_scroll_y(apps)>400,"Seven drags reached far down the app list");
    leave_program(3);
    std::puts("In-place updates passed: same objects, scroll position kept, one repaint, held press survives, long list recycles its rows.");
}

// A stroke from the left edge goes Back; a finger resting on Home opens its editor.
int cat_number(const char *name);
void test_gestures(const std::filesystem::path &directory)
{
    auto shows=[](const char *text){return has_text(lv_screen_active(),text);};
    auto drag=[](int x0,int y0,int x1,int y1){
        move_finger(x0,y0,3);
        for(int i=1;i<=8;i++)move_finger(x0+(x1-x0)*i/8,y0+(y1-y0)*i/8,2);
    };
    expect_text("Daylight");
    // On Home a stroke from the edge is the page's own: nothing comes out.
    drag(4,120,110,122);
    expect(lv_obj_get_child_count(lv_layer_sys())==0,"Home shows no Back tab");
    lift_finger(110,122);step(400);
    expect_text("Daylight");

    from_home(41);
    const char *app=library_name(41);
    auto inside=[&]{return shows(app) && !shows("Library");};
    expect(inside(),"The calculator opened");
    // A short stroke shows the tab and, let go, changes nothing.
    drag(5,130,44,132);
    expect(lv_obj_get_child_count(lv_layer_sys())==1,"The Back tab comes out of the edge");
    lv_area_t tab;lv_obj_get_coords(lv_obj_get_child(lv_layer_sys(),0),&tab);
    expect(tab.x2>4 && tab.x2<23 && tab.y1<132 && tab.y2>132,"The tab follows the finger part of the way");
    lift_finger(44,132);
    expect(lv_obj_get_child_count(lv_layer_sys())==0 && inside(),"A short stroke goes nowhere");
    // A long one lights the tab, presses nothing on its way and goes Back.
    drag(5,130,96,134);
    lv_obj_get_coords(lv_obj_get_child(lv_layer_sys(),0),&tab);
    expect(tab.x1==0 && tab.x2==23,"The tab is fully out");
    save_png(directory/"edge-back.png");
    lift_finger(96,134);step(60);
    expect(lv_obj_get_child_count(lv_layer_sys())==0 && shows("Library"),"A stroke from the edge went Back to the Library");
    // Back out to the middle and in again: letting go near the edge cancels.
    tap_label(app);expect(inside(),"The calculator opened again");
    drag(5,130,96,134);move_finger(30,134,3);lift_finger(30,134);
    expect(inside(),"A stroke taken back to the edge is cancelled");
    leave_program(41);

    // A list scrolled from the edge scrolls; the keyboard keeps its own strokes.
    from_home(3);
    auto *list=find_rows(lv_screen_active());
    drag(6,186,9,100);lift_finger(9,100);step(200);
    expect(list==find_rows(lv_screen_active()) && lv_obj_get_scroll_y(list)>40,"A vertical stroke at the edge scrolls the list");
    tap_label("Search apps");
    expect(keyboard_is_open(),"The keyboard opened");
    drag(4,150,120,152);
    expect(lv_obj_get_child_count(lv_layer_sys())==0,"The keyboard shows no Back tab");
    lift_finger(120,152);
    expect(keyboard_is_open(),"A stroke across the keys does not go Back");
    fill_text("timer");
    leave_program(3);

    // A finger resting on a Home page opens that page for editing, and launches nothing.
    // Not on the cat, wherever it has got to: a finger resting on the cat is the cat's.
    expect_text("Daylight");
    int rest = cat_number("x") > 160 ? 70 : 250;
    move_finger(rest,120,30);
    expect(!shows("Edit page 1 / 3"),"Under half a second is still a tap in the making");
    move_finger(rest+1,121,16);
    expect(shows("Edit page 1 / 3"),"Holding a Home page opens its editor");
    lift_finger(rest+1,121);step(60);
    expect(shows("Edit page 1 / 3"),"Lifting the finger presses nothing in the editor");
    tap_label("Cancel");expect_text("Daylight");
    std::puts("Gestures passed: edge stroke goes Back, short or returned strokes do not, lists and keys keep theirs, hold edits Home.");
}

// An app left for Home comes back as it was; Back, or another app, ends it.
void test_resume()
{
    expect_text("Daylight");
    from_home(3);
    auto *list=find_rows(lv_screen_active());
    for(int drag=0;drag<3;++drag){
        move_finger(150,190,3);
        for(int i=1;i<=8;i++)move_finger(150,190-94*i/8,2);
        lift_finger(150,96);step(400);
    }
    for(int frame=0;frame<80;++frame)step(30); // the throw runs out, a frame at a time
    int scrolled=lv_obj_get_scroll_y(list);
    expect(scrolled>150,"The app list was scrolled");
    press_system_key();press_system_key();expect_text("Daylight");
    expect(ui_kept_app()==3 && find_rows(lv_screen_active())==nullptr,"Home shows, and App Finder is kept out of sight");
    from_home(3);
    expect(ui_kept_app()==0 && find_rows(lv_screen_active())==list && lv_obj_get_scroll_y(list)==scrolled,
           "App Finder came back as it was left: the same list at the same place");
    lv_area_t place;lv_obj_get_coords(lv_obj_get_parent(list),&place);
    expect(place.x1==0 && place.y1==42 && place.y2==239,"Its page is back under the header");
    // It still works: a row opens its app, and that ends nothing but itself.
    press_system_key();press_system_key();expect_text("Daylight");
    expect(ui_kept_app()==3,"Left for Home again, it is kept again");
    from_home(41);
    expect(ui_kept_app()==0 && has_text(lv_screen_active(),library_name(41)),"Opening another app ends the kept one");
    leave_program(41);
    expect(ui_kept_app()==0,"Back closes an app for good");
    from_home(3);
    expect(lv_obj_get_scroll_y(find_rows(lv_screen_active()))==0,"Opened afresh, the list starts at the top");
    leave_program(3);
    // Apps that would go on working unseen are closed instead.
    from_home(15);
    press_system_key();press_system_key();expect_text("Daylight");
    expect(ui_kept_app()==0,"The timers close when left");
    // A page inside an app waits too: the calculator's history stays open.
    from_home(41);
    tap_label("AC");tap_label("6");tap_label("*");tap_label("7");tap_label("=");tap_label("AC");
    expect(!has_text(lv_screen_active(),"42"),"The calculator was cleared");
    tap_label("History");
    expect(has_text(lv_screen_active(),"42"),"Its history is open");
    press_system_key();press_system_key();expect_text("Daylight");
    expect(ui_kept_app()==41 && !has_text(lv_screen_active(),"42"),"The calculator waits out of sight");
    from_home(41);
    expect(has_text(lv_screen_active(),"42"),"It came back with its history open");
    press_system_key();press_system_key();expect_text("Daylight");
    expect(ui_kept_app()==41,"Left again");
    ui_release_kept();
    expect(ui_kept_app()==0,"A waiting app can be closed at any time");
    from_home(41);
    expect(!has_text(lv_screen_active(),"42"),"Opened afresh, it starts at its keys");
    leave_program(41);
    std::puts("Resume passed: an app left for Home returns as it was; Back or another app ends it.");
}

// News from outside the page: one line at the foot of the screen, and a line along the top while work runs.
void test_notices(const std::filesystem::path &directory)
{
    auto on_top=[](const char *text){return find_label(lv_layer_top(),text)!=nullptr;};
    expect_text("Daylight");
    toast_dismiss();
    toast_show(TOAST_NOTE,said("Tasks saved").c_str());
    step(40);
    expect(on_top("Tasks saved") && said("Tasks saved")==toast_text(),"A notice shows its line");
    lv_area_t bar;lv_obj_get_coords(lv_obj_get_parent(find_label(lv_layer_top(),"Tasks saved")),&bar);
    expect(bar.x1==8 && bar.x2==311 && bar.y1==206 && bar.y2==233,"The notice sits at the foot of the screen");
    save_png(directory/"notice.png");
    toast_show(TOAST_WARN,said("Battery 15%: connect a charger").c_str());
    step(40);
    expect(!on_top("Tasks saved") && on_top("Battery 15%: connect a charger"),"A newer notice takes the place of the old one");
    save_png(directory/"notice-warning.png");
    step(1500);
    expect(on_top("Battery 15%: connect a charger"),"A notice stays long enough to read");
    step(1600);
    expect(!on_top("Battery 15%: connect a charger") && !*toast_text(),"A notice leaves by itself");
    // It takes no touch: the wordmark under the finger still opens the switcher, and the notice goes.
    toast_show(TOAST_NOTE,"SD card ready");
    step(40);
    tap(65,20);
    expect(!on_top("SD card ready") && has_text(lv_screen_active(),"Library"),"A press goes through the notice and dismisses it");
    press_system_key();press_system_key();expect_text("Daylight");
    // While the keyboard is open the notice waits.
    from_home(3);tap_label("Search apps");
    expect(keyboard_is_open(),"The keyboard opened");
    toast_show(TOAST_NOTE,said("Expenses saved").c_str());
    step(900);
    expect(!on_top("Expenses saved") && said("Expenses saved")==toast_text(),"A notice waits while the keyboard is open");
    fill_text("timer");
    tap_label("Search");expect(!keyboard_is_open(),"The keyboard closed");
    step(500);
    expect(on_top("Expenses saved"),"The notice appears once the keyboard has closed");
    toast_dismiss();
    tap_label("Clear");
    leave_program(3);
    // Work that lasts shows a moving line at the top edge; quick work shows nothing.
    toast_working(true);step(150);toast_working(false);step(400);
    expect(!toast_working_shown(),"A short job shows no working line");
    toast_working(true);step(450);
    expect(toast_working_shown(),"A long job shows the working line");
    step(330);
    save_png(directory/"working-line.png");
    toast_working(false);step(40);
    expect(!toast_working_shown(),"The working line leaves with the work");
    std::puts("Notices passed: shown, replaced, timed out, pressed through, held back by the keyboard; working line for long jobs only.");
}

// The fonts draw Western European and Cyrillic text, and say what they cannot draw.
void test_letters(const std::filesystem::path &directory)
{
    expect(pixel_font_has('A') && pixel_font_has(0xE9) && pixel_font_has(0x416) && pixel_font_has(0x457) &&
           pixel_font_has(0x491) && pixel_font_has(0x20AC) && pixel_font_has(0x2026),"The fonts have Latin-1, Cyrillic and common punctuation");
    expect(!pixel_font_has(0x65E5) && !pixel_font_has(0x1F600) && !pixel_font_has(0x402) && !pixel_font_has(7),
           "The fonts say what they do not have");
    // A word is as wide as its letters: each glyph's columns and one of space, at the font's scale.
    lv_point_t size;
    lv_text_get_size(&size,"\xD0\x96\xD1\x83\xD0\xBA",&day_pixel_small,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
    expect(size.x==8+5+5,"Cyrillic letters are measured: 7, 4 and 4 columns");
    lv_text_get_size(&size,"caf\xC3\xA9",&day_pixel_body,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
    lv_point_t plain;
    lv_text_get_size(&plain,"cafe",&day_pixel_body,0,0,LV_COORD_MAX,LV_TEXT_FLAG_NONE);
    expect(size.x==plain.x && size.x==38,"An accented letter is as wide as the plain one");
    char cleaned[32];
    const uint8_t mixed[]="\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD1\x96\xD1\x82 \xE6\x97\xA5\xC3\x28\x80\x80";
    size_t wrote=pixel_font_clean(mixed,sizeof(mixed)-1,cleaned,sizeof(cleaned));
    expect(!std::strcmp(cleaned,"\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD1\x96\xD1\x82 ??(?") && wrote==17,
           "Unknown characters and broken bytes become one mark each");
    uint32_t code=0;
    expect(pixel_font_next((const uint8_t *)"\xC0\xAF",2,&code)==0 && pixel_font_next((const uint8_t *)"\xED\xA0\x80",3,&code)==0 &&
           pixel_font_next((const uint8_t *)"\xE2\x82\xAC",3,&code)==3 && code==0x20AC && pixel_font_next((const uint8_t *)"\xE2\x82",2,&code)==0,
           "Only well-formed UTF-8 is read");
    // A page of it, to look at.
    lv_obj_t *page=kit_box(lv_layer_top(),0,0,320,240,KIT_INK);
    kit_label(page,8,6,"Привіт, світе!",&day_pixel_title,KIT_PAPER);
    kit_label(page,8,38,"АБВГҐДЕЄЁЖЗИІЇЙКЛМН",&day_pixel_body,KIT_PAPER);
    kit_label(page,8,58,"ОПРСТУЎФХЦЧШЩЪЫЬЭЮЯ",&day_pixel_body,KIT_PAPER);
    kit_label(page,8,80,"абвгґдеєёжзиіїйклмнопрс",&day_pixel_body,KIT_PAPER);
    kit_label(page,8,100,"туўфхцчшщъыьэюя  № 5 — 20 €",&day_pixel_body,KIT_PAPER);
    kit_label(page,8,124,"Заметки за июнь.txt   Домашній Wi-Fi   Навушники Олі",&day_pixel_small,KIT_MUTED);
    kit_label(page,8,144,"À la carte: crème brûlée, naïve",&day_pixel_body,KIT_PAPER);
    kit_label(page,8,164,"Größe Äpfel, señor, år, ça, São",&day_pixel_body,KIT_PAPER);
    kit_label(page,8,186,"ÉÈÊË ÖÜÅÆØ æøþð ¿¡ £¥§©® ±×÷ ½",&day_pixel_body,KIT_PAPER);
    kit_label(page,8,212,"àáâãäå èéêë ìíîï òóôõö ùúûü ýÿ 23°C «ok» “ok” …",&day_pixel_small,KIT_MUTED);
    lv_obj_update_layout(page);step(40);
    save_png(directory/"letters.png");
    lv_obj_delete(page);step(40);
    std::puts("Letters passed: Latin-1 and Cyrillic are measured and drawn, unknown and broken text is marked.");
}

void tap_lock(char key)
{
    lv_point_t at;
    expect(lock_key_point(key, &at), "The lock screen has that key");
    touch(at.x, at.y, true);
    step(30);
    touch(at.x, at.y, false);
    step(30);
}

void type_pad(const char *digits)
{
    for (const char *c = digits; *c; ++c) tap_key(uint8_t(*c));
}

// The cat on the clock card (cat.h).
int cat_said = -1, cat_said_count = 0;
void cat_hears(cat_says_t sound, cat_volume_t) { cat_said = sound; ++cat_said_count; }
std::string cat_field(const char *name)
{
    char report[260];
    cat_report(report, sizeof(report));
    std::string all = std::string(" ") + report + " ", key = std::string(" ") + name + "=";
    auto at = all.find(key);
    if (at == std::string::npos) return "";
    at += key.size();
    return all.substr(at, all.find(' ', at) - at);
}
int cat_number(const char *name) { return std::stoi(cat_field(name)); }
void cat_ticks(int count) { for (int i = 0; i < count; ++i) step(125); }
// Runs until the cat sits idle again; frames along the way go to directory/cat.
void cat_until_idle(const std::filesystem::path &directory, const char *name, int every)
{
    for (int tick = 0; tick < 1200; ++tick) {
        if (every && tick % every == 0) {
            char file[64];
            std::snprintf(file, sizeof(file), "%s-%03d.png", name, tick);
            save_png(directory / "cat" / file);
        }
        cat_ticks(1);
        if (cat_field("doing") == "idle") return;
    }
    expect(false, (std::string("The cat never finished: ") + name).c_str());
}
void test_cat(const std::filesystem::path &directory)
{
    char report[200] = "";
    expect(cat_voice_selftest(report, sizeof(report)), report);
    expect(cat_selftest(report, sizeof(report)), report);
    std::filesystem::create_directories(directory / "cat");
    cat_set_voice(cat_hears);
    expect_text("Daylight");
    // An earlier check left a Focus session running, and the cat keeps quiet during one.
    const focus_state_t focus_before = model.view.focus_state;
    model.view.focus_state = FOCUS_IDLE;
    step(40);
    expect(model.view.hour >= 7 && model.view.hour < 22, "The cat's checks need the simulator's clock in the daytime");
    expect(cat_field("on") == "1" && cat_field("shown") == "1", "The cat lives on the first Home page");
    cat_until_idle(directory, "start", 0);
    save_png(directory / "cat-home.png");

    // Everything it does, from the console's names, each to its end.
    for (const char *name : {"swish", "wash", "tummy", "eat", "poop", "claws", "peek", "sneeze", "rub", "sleep", "yarn", "down"}) {
        expect(cat_do(name), name);
        cat_ticks(1);
        expect(cat_field("doing") == name, (std::string("The cat starts: ") + name).c_str());
        cat_until_idle(directory, name, 4);
        expect(cat_field("y") == "84", (std::string("The cat is back on the card after: ") + name).c_str());
    }
    expect(cat_field("pile") == "1" && cat_number("food") >= 95 && cat_number("play") >= 98, "A meal, a game and a pile");
    expect(!cat_do("fly"), "An unknown activity is refused");

    // Touch. A tap on the pile cleans it up; a tap on the cat pets it and it purrs;
    // a tap elsewhere on the card still opens the Clock.
    tap(292, 42 + 78);
    expect(cat_field("pile") == "0", "A tap on the pile cleans it up");
    cat_until_idle(directory, "settle", 0);
    int x = std::stoi(cat_field("x"));
    cat_said = -1;
    tap(x, 42 + 70);
    expect(cat_field("doing") == "petted" && cat_said == CAT_SAYS_PURR, "A tap on the cat pets it");
    cat_ticks(2);
    save_png(directory / "cat-petted.png");
    cat_until_idle(directory, "petted", 0);
    expect(cat_number("company") >= 99, "Petting is company");
    tap(60, 80);
    expect(has_text(lv_screen_active(), "Set time"), "A tap beside the cat opens the Clock");
    tap_label("<");
    expect_text("Daylight");
    // Four more taps cycle through the other reactions.
    cat_until_idle(directory, "back", 0);
    x = std::stoi(cat_field("x"));
    for (const char *reaction : {"pounce", "roll", "wave", "stretch"}) {
        tap(x, 42 + 70);
        expect(cat_field("doing") == reaction, "Each tap produces a different cat reaction");
    }
    cat_until_idle(directory, "stretch", 0);

    // Hungry: it comes forward, meows once, says so at the foot of the screen and waits under a "!".
    cat_said_count = 0;
    expect(cat_do("hungry"), "hungry");
    for (int i = 0; i < 200 && cat_field("asks") != "food"; ++i) cat_ticks(1);
    for (int i = 0; i < 80 && !*toast_text(); ++i) cat_ticks(1);
    expect(cat_field("doing") == "ask" && said("The cat") + " " + said("is hungry") == toast_text() && cat_said == CAT_SAYS_MEOW && cat_said_count == 1,
           "A hungry cat asks once, with a meow and a line");
    cat_ticks(9);
    save_png(directory / "cat-ask.png");
    x = std::stoi(cat_field("x"));
    tap(x, 42 + 70);
    expect(cat_field("doing") == "eat", "A tap on a hungry cat feeds it");
    cat_until_idle(directory, "fed", 0);
    expect(cat_number("food") >= 99, "Fed");
    // During a Focus session it does not ask and makes no sound.
    int audible_steps=cat_number("steps");
    expect(audible_steps>4,"Walking animations land alternating paw steps");
    model.view.focus_state = FOCUS_RUNNING;
    step(40);
    cat_said_count = 0;
    expect(cat_do("hungry"), "hungry");
    cat_ticks(120);
    expect(cat_field("asks") == "-" && cat_said_count == 0, "The cat keeps quiet during Focus");
    expect(cat_number("steps")==audible_steps,"Focus mutes footsteps");
    model.view.focus_state = FOCUS_IDLE;
    step(40);
    for (int i = 0; i < 1200 && cat_field("doing") != "ask"; ++i) cat_ticks(1);
    expect(cat_field("doing") == "ask" && cat_field("asks") == "food", "After Focus the hungry cat asks");
    x = cat_number("x");
    tap(x, 42 + 70);
    expect(cat_field("doing") == "eat", "It is fed after Focus");
    cat_until_idle(directory, "fed", 0);
    // Bored: a tap brings the yarn.
    expect(cat_do("bored"), "bored");
    for (int i = 0; i < 200 && cat_field("doing") != "ask"; ++i) cat_ticks(1);
    expect(cat_field("asks") == "play", "A bored cat asks to play");
    x = cat_number("x");
    tap(x, 42 + 70);
    expect(cat_field("doing") == "yarn", "A tap on a bored cat brings the yarn");
    cat_until_idle(directory, "played", 0);

    // The display dims: it lies down and nothing moves; the light returns and it stretches.
    cat_rest(1);
    step(40);
    cat_ticks(20);
    expect(cat_field("doing") == "doze" && cat_field("x") == "200", "The cat lies still in its place while the display is dimmed");
    save_png(directory / "cat-doze.png");
    cat_rest(0);
    cat_ticks(1);
    expect(cat_field("doing") == "stretch", "The cat gets up when the light returns");
    cat_until_idle(directory, "stretch", 0);

    // Settings > Cat.
    open_settings();
    expect_text("Cat");
    save_png(directory / "settings.png");
    int cat_scroll = tap_setting("Cat");
    expect(cat_scroll > 0, "The Cat row was reached by scrolling");
    expect(has_text(lv_screen_active(), "Needs attention") && has_text(lv_screen_active(), "Quiet") && has_text(lv_screen_active(), "White"),
           "Settings has a page for the cat");
    save_png(directory / "settings-cat.png");
    cat_said = -1;
    tap_label("Sounds");
    expect(cat_volume() == CAT_NORMAL && cat_said == CAT_SAYS_MEOW && has_text(lv_screen_active(), "Normal"), "Sounds: Normal, and you hear it");
    tap_label("Sounds");
    cat_said = -1;
    expect(cat_volume() == CAT_QUIET_OFF && has_text(lv_screen_active(), "Off"), "Sounds: Off");
    tap_label("Sounds");
    expect(cat_volume() == CAT_QUIET, "Sounds: Quiet again");
#include "../main/cat_look_checks.inc"
    tap_label(lang()==LANG_RUSSIAN ? "В гости" : "Visits");
    save_panel(directory / "visits-settings.png");
    tap(144,190);
    cat_ticks(3);
    expect(visits_finding(),"Link cats opens discovery on Home");
    tap(218,60+42);
    cat_ticks(2);
    expect(!visits_finding(),"Stop cancels the search");
    visits_simulate(true,true);
    cat_ticks(4);
    save_panel(directory / "visits-card.png");
    tap(240,97);
    expect(!visits_active(),"Recall from the clock card");
    visits_simulate(true,false);
    cat_ticks(3);
    tap(200,95);
    tap(220,186);
    cat_ticks(3);
    expect(visits_care_state().guest && visits_care_state().action[0]==CAT_BRUSH,"Care on the clock card");
    save_panel(directory / "visits-classic.png");
    visits_simulate_pile();
    cat_ticks(3);
    expect(cat_number("guest_pile"),"The visitor left a pile on Cards");
    save_panel(directory/"visits-classic-pile.png");
    tap(218,112); tap(40,187);
    tap(268,112); tap(40,187);
    cat_ticks(3);
    expect(visits_care_state().action[0]==CAT_FEED && visits_care_state().action[1]==CAT_FEED,
           "Cards can feed both cats beside the two separate piles");
    save_panel(directory/"visits-classic-bowls.png");
    tap(187,116);
    cat_ticks(3);
    expect(visits_active() && !cat_number("guest_pile"),"Clean on Cards without ending the visit");
    visits_simulate_pile(); cat_ticks(3);
    expect(!cat_number("guest_pile"),"Repeated frames cannot restore a cleaned guest pile");
    visits_simulate(false,false);
    cat_ticks(3);
    open_settings();
    tap_setting("Cat");
    tap_label("Needs attention");
    expect(!cat_needs_attention(), "Needs attention: Off");
    tap_label("Needs attention");
    tap_label("Name");
    expect(keyboard_is_open() && has_text(lv_screen_active(), "The cat's name"), "The name is typed on the keyboard");
    tap_key(KEYBOARD_SHIFT);
    for (const char *c = "mishka"; *c; ++c) tap_key(uint8_t(*c));
    tap_label("Save");
    expect(!keyboard_is_open() && std::string(cat_name()) == "Mishka" && has_text(lv_screen_active(), "Mishka"), "The cat has a name");
    save_png(directory / "settings-cat-named.png");
    tap_label("<");
    expect(has_text(lv_screen_active(), "PIN lock") && has_text(lv_screen_active(), "Brightness"), "Back from the Cat page is Settings");
    expect(lv_obj_get_scroll_y(settings_list(wait_label("Cat"))) == cat_scroll, "Back from Cat restores the list position");
    tap_label("<");
    expect_text("Daylight");
    // Back from Settings is Home's last page; the Power key twice is the first, where the cat is.
    press_system_key();
    press_system_key();
    expect(cat_field("shown") == "1", "The cat is on the first Home page");
    cat_ticks(4);
    save_png(directory / "cat-ginger.png");
    expect(cat_do("lonely"), "lonely");
    for (int i = 0; i < 300 && !*toast_text(); ++i) cat_ticks(1);
    expect("Mishka " + said("wants company") == toast_text(), "It asks by its name");
    x = std::stoi(cat_field("x"));
    tap(x, 42 + 70);
    cat_until_idle(directory, "company", 0);
    // Blue, for the picture; then off: nothing of it is left and nothing runs.
    cat_set_coat(CAT_BLUE);
    cat_ticks(2);
    save_png(directory / "cat-blue.png");
    open_settings();
    tap_setting("Cat");
    tap(160, 62); // the first row: the page's title is "Cat" too
    expect(!cat_enabled(), "Cat: Off");
    save_png(directory / "settings-cat-off.png");
    tap_label("<");
    tap_label("<");
    press_system_key();
    press_system_key();
    expect_text("Daylight");
    expect(cat_field("on") == "0" && cat_field("shown") == "0" && !cat_do("swish"), "With the cat off nothing of it is on the page");
    tap(188, 42 + 70);
    expect(has_text(lv_screen_active(), "Set time"), "Without the cat its place opens the Clock");
    tap_label("<");
    save_png(directory / "home-no-cat.png");
    // Back as it was for the checks that follow.
    cat_set_enabled(true);
    cat_set_coat(CAT_WHITE);
    cat_set_name("");
    cat_set_voice(nullptr);
    model.view.focus_state = focus_before;
    press_system_key();
    press_system_key();
    expect_text("Daylight");
    expect(cat_field("shown") == "1", "Switched on again, the cat is back on its page");
    std::puts("Cat checks passed for activities, touches, requests, Focus sound policy, dimming and settings.");
}

// Updates over Wi-Fi: Settings > Update, with a stand-in for the network.
namespace wifi_update {
const char *text = nullptr;
bool spoil = false, online = true, pictured = false;
unsigned finished = 0;
void (*job)() = nullptr;
std::filesystem::path shots;
int get(const char *url, const char *token, size_t most, nu_sink_t sink, void *context, char *location, size_t location_capacity,
        char *why, size_t capacity)
{
    (void)token; (void)most; (void)location; (void)location_capacity; (void)why; (void)capacity;
    if (std::strstr(url, ".txt")) return sink(context, text, std::strlen(text)) ? 200 : 0;
    uint8_t block[1000];
    for (size_t at = 0; at < NU_FIXTURE_SIZE; at += sizeof(block)) {
        nu_fixture_image(block, at, sizeof(block), false);
        if (spoil && at == 3000) block[1] ^= 4;
        if (!sink(context, block, sizeof(block))) return 0;
        if (at == 30000 && !pictured) { // part of the way: the page follows the download
            step(50);
            expect(has_text(lv_screen_active(), "Downloading 44%") && has_text(lv_screen_active(), "30 of 68 KB") &&
                   has_text(lv_screen_active(), "Cancel"), "The page follows a download");
            save_png(shots / "settings-update-downloading.png");
            pictured = true;
        }
    }
    return 200;
}
bool begin(size_t size, char *, size_t) { return size == NU_FIXTURE_SIZE; }
bool write(const void *, size_t) { return true; }
bool finish(char *, size_t) { ++finished; return true; }
void abort() {}
void spawn(void (*work)()) { job = work; }
bool is_online() { return online; }
void run()
{
    void (*work)() = job;
    job = nullptr;
    expect(work != nullptr, "An update job was started");
    work();
    step(50);
}
}

void drag(int from_x, int to_x, int y);
void test_update(const std::filesystem::path &directory)
{
    using namespace wifi_update;
    static const nu_port_t port = {get, begin, write, finish, wifi_update::abort, spawn, is_online};
    char report[200] = "", why[120] = "";
    lv_obj_t *screen = lv_screen_active();
#ifdef CONFIG_DAYLIGHT_EMODOT
    // The status icon checks pretended Wi-Fi was online. Retire any
    // outstanding desktop dry run before taking over with the signed fixture.
    status_icons_pretend(RADIO_WIFI_OFF, RADIO_BT_OFF);
    netupdate_test_run();
    step(50);
    ui_update_offer_reset();
    constexpr unsigned hour = 60 * 60 * 1000, interval = 6 * hour;
    const auto prior_model = model;
    const auto prior_clock = local_epoch();
    model.view.focus_state = FOCUS_IDLE;
    model.view.alarm_enabled = false;
#endif
    expect(netupdate_selftest(report, sizeof(report)), report);
    shots = directory;
    netupdate_test_reset();
    netupdate_test_port(&port);
    netupdate_test_key(nu_fixture_key);
    netupdate_test_identity("0.9.0", "de5c7090");
    const power_state_t power_before = model.view.power;
    model.view.power.source = POWER_USB;

    open_settings();
    expect(has_text(screen, "Update") && has_text(screen, "0.9.0 >") && has_text(screen, "PIN lock"), "Settings has an Update row");
    save_png(directory / "settings.png");
    tap_setting("Update");
    expect(has_text(screen, "Installed") && has_text(screen, "0.9.0 / de5c7090") && has_text(screen, "NOT SET") &&
           has_text(screen, "No source set"), "The Update page says what is installed and that no source is set");
    save_png(directory / "settings-update-unset.png");
    tap_label("Check");
    expect(!job && has_text(screen, "No source set"), "Without a source there is nothing to check");

    expect(netupdate_set_source("https://raw.githubusercontent.com/owner/daylight/updates/daylight-update.txt", why, sizeof(why)) &&
           netupdate_set_token("a-token", why, sizeof(why)), "A source and a token can be set");
    step(50);
    expect(has_text(screen, "raw.githubusercontent.com / TOKEN") && has_text(screen, "Not checked yet"), "The page names the source, not the token");
    online = false;
    tap_label("Check");
    expect(!job && has_text(screen, "Not updated") && has_text(screen, "Wi-Fi is not connected"), "Without Wi-Fi it says so");
    save_png(directory / "settings-update-failed.png");

    online = true;
    text = NU_FIXTURE_NEW;
    tap_label("Check");
    expect(job && has_text(screen, "Checking...") && has_text(screen, "Cancel"), "Check starts in the background");
    run();
    expect(has_text(screen, "0.9.1 is available") && has_text(screen, "Build a1b2c3d4 / 68 KB") && has_text(screen, "Install"),
           "A signed release is offered");
    save_png(directory / "settings-update-available.png");

    model.view.power.source = POWER_BATTERY;
    model.view.power.battery_pct = 12;
    step(50);
    tap_label("Install");
    expect(!job && has_text(screen, "Charge the battery first") && has_text(screen, "Install"), "A low battery holds an update back");
    model.view.power.source = POWER_USB;
    step(50);
    tap_label("Install");
    expect(job && has_text(screen, "Downloading 0%"), "Install starts the download");
#ifdef CONFIG_DAYLIGHT_EMODOT
    const auto install_job = job;
    status_icons_pretend(RADIO_WIFI_STRONG, RADIO_BT_OFF);
    step(interval);
    expect(job == install_job && has_text(screen, "Downloading 0%"), "Scheduled checks never replace a manual install");
#endif
    run();
    expect(pictured && finished == 1 && has_text(screen, "Ready to try") && has_text(screen, "Restart") && !has_text(screen, "Install"),
           "A whole, signed image is made ready");
    save_png(directory / "settings-update-ready.png");
#ifdef CONFIG_DAYLIGHT_EMODOT
    step(1000);
    expect(!job && has_text(screen, "Restart"), "A staged image stays ready until the owner restarts");
    status_icons_pretend(RADIO_WIFI_OFF, RADIO_BT_OFF);
#endif
    auto preceding = last_action;
    tap_label("Restart");
    expect(has_text(lv_layer_top(), "Restart Daylight?") && last_action == preceding, "Restart asks first");
    tap(82, 165);
    expect(!has_text(lv_layer_top(), "Cancel") && last_action == preceding, "Cancel keeps the device running");
    tap_label("<");
    expect(has_text(screen, "NEW >") && has_text(screen, "Brightness"), "Settings shows that something new is waiting");
    save_png(directory / "settings-update-tile.png");

    // A changed image is not chosen; the same build is nothing new.
    netupdate_test_reset();
    expect(netupdate_set_source("http://192.168.1.20:8000/daylight-update.txt", why, sizeof(why)), "A plain address on the home network can be set");
    tap_setting("Update");
    expect(has_text(screen, "192.168.1.20:8000 / NOT ENCRYPTED"), "A plain address is named as one");
    spoil = true;
    tap_label("Check");
    run();
    tap_label("Install");
    run();
    expect(finished == 1 && has_text(screen, "Not updated") && has_text(screen, "The image is not the one that was signed"),
           "A changed image is refused");
    save_png(directory / "settings-update-refused.png");
    spoil = false;
    netupdate_test_identity("0.9.1", "a1b2c3d4");
    tap_label("Check");
    run();
    expect(has_text(screen, "Up to date") && !has_text(screen, "Install"), "The same build is nothing new");
    save_png(directory / "settings-update-current.png");

    // After a start: once Wi-Fi is joined the device looks by itself, and offers what it finds on Home.
    netupdate_test_reset();
    netupdate_test_identity("0.9.0", "de5c7090");
    expect(netupdate_set_source("https://raw.githubusercontent.com/owner/daylight/updates/daylight-update.txt", why, sizeof(why)), "A source for the start");
    lv_obj_t *top = lv_layer_top();
    auto radio = [](int wifi, unsigned wait) { status_icons_pretend(wifi, wifi < 0 ? -1 : RADIO_BT_OFF); events_post(EVENT_WIFI); step(wait); };
    finished = 0;
    ui_update_offer_reset();
    radio(RADIO_WIFI_STRONG, 40);
    expect(job && !has_text(top, "Later"), "Joined to Wi-Fi after a start, the device looks for an update by itself");
    run();
    expect(!has_text(top, "Later") && has_text(screen, "Check"), "Away from Home the offer waits");
    press_system_key();
    press_system_key();
    step(1100);
#ifdef CONFIG_DAYLIGHT_EMODOT
    step(3000); step(40); // the connection toast clears first
#endif
    expect(has_text(screen, "Daylight") && has_text(top, "Update to 0.9.1?") && has_text(top, "68 KB, then a restart") && has_text(top, "Later") &&
           has_text(top, "Update now"), "On Home it offers the newer release");
    save_png(directory / "update-offer.png");
#ifdef CONFIG_DAYLIGHT_EMODOT
    step(hour); // The owner answered well after the first check.
#endif
    tap(90, 167);
    expect(!has_text(top, "Later") && has_text(screen, "Daylight") && !job, "Later leaves Home as it was");
    radio(RADIO_WIFI_OFF, 40);
    radio(RADIO_WIFI_STRONG, 1100);
    expect(!job && !has_text(top, "Later"), "Reconnecting doesn't repeat a dismissed prompt");
#ifdef CONFIG_DAYLIGHT_EMODOT
    step(5 * hour);
    expect(job, "Later does not delay the six-hour network check");
    run();
    expect(!has_text(top, "Update now"), "Six hours after the check is still only five after Later");
    model.view.clock_valid = false; // On boot the saved reminder may predate the clock sync.
#endif
    netupdate_test_reset();
    netupdate_test_identity("0.9.0", "de5c7090");
    expect(netupdate_set_source("https://raw.githubusercontent.com/owner/daylight/updates/daylight-update.txt", why, sizeof(why)), "A source for another start");
    ui_update_offer_reset();
    radio(RADIO_WIFI_OFF, 40);
    radio(RADIO_WIFI_STRONG, 40);
    run();
    step(1100);
#ifdef CONFIG_DAYLIGHT_EMODOT
    step(3000); step(40);
    expect(!has_text(top, "Update now"), "Wait for the clock when restoring a reminder after reboot");
    model.view.clock_valid = true;
    step(hour - 30000);
    expect(!job && !has_text(top, "Update now"), "This build remains snoozed for the full six hours");
    step(30000);
    expect(!job && has_text(top, "Update now"), "The reminder returns exactly once due, without rechecking early");
    step(5 * hour);
    expect(job && !has_text(top, "Later"), "A long-unanswered dialog does not block the next check");
    run();
    expect(has_text(top, "Update now"), "The refreshed prompt still requires consent");
    tap(90, 167);
    step(interval - 30000);
    expect(!job && !has_text(top, "Update now"), "No early checks or reminder");
    radio(RADIO_WIFI_OFF, 30000);
    expect(!job, "A due check waits while Wi-Fi is off");
    radio(RADIO_WIFI_HOTSPOT, 1000);
    expect(!job, "A hotspot is not an internet connection");
    radio(RADIO_WIFI_FAIR, 50);
    expect(job, "The overdue check starts on reconnection");
    drag(260, 60, 116);
    run();
    step(3100); step(40);
    expect(home_launcher_page() != 0 && !has_text(top, "Update now"), "No prompts on the games shelf");
    model.view.focus_state = FOCUS_RUNNING;
    model.deadline_ms = now_ms + 50000;
    drag(60, 260, 116);
    step(1200);
    expect(home_launcher_page() == 0 && !has_text(top, "Update now"), "No prompts during Focus");
    touch(208, 152, true); step(40);
    model.view.focus_state = FOCUS_IDLE;
    step(1000);
    expect(!has_text(top, "Update now"), "A held finger cannot activate a new prompt");
    touch(208, 152, false); step(40);
    expect(home_launcher_editing(), "The long press still opens Home editing");
    model.view.power.source = POWER_UNKNOWN;
    model.view.power.battery_pct = 9;
    press_side_button();
    step(1200);
    expect(!home_launcher_editing() && !has_text(top, "Update now"), "No install prompt on a depleted cat");
    model.view.power.source = POWER_USB;
    step(1200);
#endif
    expect(has_text(top, "Update now"), "The offer appears when due and Home is free");
    auto before_update = last_action;
    tap(227, 167);
    expect(job && !has_text(top, "Later") && has_text(screen, "Downloading 0%"), "Update now starts the download and shows the Update page");
    run();
    expect(finished == 1 && last_action == ACT_REBOOT && last_action != before_update, "The new firmware starts once it has arrived");
    // A release that is not newer, or a check that fails, says nothing.
    netupdate_test_reset();
    netupdate_test_identity("0.9.1", "a1b2c3d4");
    expect(netupdate_set_source("https://raw.githubusercontent.com/owner/daylight/updates/daylight-update.txt", why, sizeof(why)), "A source again");
    press_system_key();
    press_system_key();
    ui_update_offer_reset();
    radio(RADIO_WIFI_OFF, 40);
    radio(RADIO_WIFI_STRONG, 40);
    run();
    step(1100);
    expect(!has_text(top, "Later") && has_text(screen, "Daylight"), "With nothing newer the start says nothing");
#ifdef CONFIG_DAYLIGHT_EMODOT
    step(interval - 5000);
    expect(!job, "An up-to-date device waits the full six hours");
    step(5000);
    expect(job, "Six-hour checks also run without a Wi-Fi change");
    text = "unverified";
    run();
    step(2000);
    expect(!job && !has_text(top, "Later"), "A failed check is silent and doesn't loop");
    radio(RADIO_WIFI_OFF, 40);
    radio(RADIO_WIFI_STRONG, 40);
    expect(job, "A failed check retries on the next connection");
    text = NU_FIXTURE_NEW;
    run();
    netupdate_test_reset();
    netupdate_test_identity("0.8.8", "00000000");
    expect(netupdate_set_source("https://example.org/feed.txt", why, sizeof(why)), "A fresh feed");
    text = NU_FIXTURE_OLD;
    ui_update_offer_reset();
    step(50);
    run();
    step(3100); step(40);
    expect(has_text(top, "Update to 0.8.9?"), "A signed build can be deferred");
    tap(90, 167);
    text = NU_FIXTURE_NEW;
    ui_update_offer_reset();
    step(50);
    run();
    step(1100);
    expect(has_text(top, "Update to 0.9.1?"), "Later for one build never hides a newer one");
    press_side_button();
    std::puts("EMO-Dot OTA passed for six-hour checks, Later across restarts, reconnection, idle Home and explicit install.");
    model = prior_model;
    clock_base = prior_clock;
    clock_set_ms = now_ms;
    settings_erase("dl_update", "later_v1");
#endif
    radio(-1, 40);
    ui_update_offer_reset();

    netupdate_test_reset();
    netupdate_test_port(nullptr);
    netupdate_test_key(nullptr);
    netupdate_test_identity(nullptr, nullptr);
    model.view.power = power_before;
    press_system_key();
    press_system_key();
    expect_text("Daylight");
    std::puts("Update passed: the page in each state, a signed release fetched and made ready, a changed one refused.");
}

// A PIN to open the device: set in Settings, asked by the lock screen.
void test_lock(const std::filesystem::path &directory)
{
    char report[160] = "";
    expect(lock_selftest(report, sizeof(report)), report);
    expect(!lock_enabled() && !lock_locked(), "No PIN is set at first");
    ui_lock();step(30);
    expect(!lock_locked(), "Without a PIN nothing locks");
    press_system_key();
    expect(has_text(lv_screen_active(), "Restart") && !has_text(lv_screen_active(), "Lock"), "Quick controls offer no Lock without a PIN");
    press_system_key();expect_text("Daylight");

    // Settings > PIN lock: a new PIN, typed twice.
    open_settings();expect(setting_says("PIN lock", false), "Settings shows the PIN lock off");
    tap_setting("PIN lock");
    expect(keyboard_is_open() && has_text(lv_screen_active(), "New PIN"), "PIN lock asks for a new PIN");
    lv_point_t none;
    expect(!keyboard_key_point('q', &none), "A PIN is typed on the number pad");
    type_pad("258");tap_label("Next");
    expect(keyboard_is_open() && has_text(lv_screen_active(), "Use 4 to 8 digits") && !lock_enabled(), "Three digits are not a PIN");
    type_pad("0");
    save_png(directory/"pin-new.png");
    tap_label("Next");
    expect(has_text(lv_screen_active(), "Repeat the PIN") && !std::strcmp(keyboard_text(), ""), "The PIN is asked a second time");
    type_pad("2581");tap_label("Turn on");
    expect(keyboard_is_open() && !lock_enabled(), "A different second PIN is refused");
    tap_key(KEYBOARD_ERASE);type_pad("0");tap_label("Turn on");
    expect(!keyboard_is_open() && lock_enabled() && !lock_locked(), "The PIN is set, and the device stays open");
    expect(said("PIN lock is on") == toast_text(), "Setting the PIN is said");
    expect_text("PIN lock");expect_text("Settings");
    save_png(directory/"settings-pin.png");

    // Lock from Quick controls. Nothing gets past the lock screen.
    press_system_key();
#ifdef CONFIG_DAYLIGHT_EMODOT
    expect(has_text(lv_screen_active(), "Lock") && has_text(lv_screen_active(), "Restart"), "Quick controls offer Lock");
#else
    expect(has_text(lv_screen_active(), "Lock") && has_text(lv_screen_active(), "Power off"), "Quick controls offer Lock");
#endif
    save_png(directory/"controls-lock.png");
    tap_label("Lock");
    expect(lock_locked() && has_text(lv_layer_top(), "Enter PIN"), "Lock shows the lock screen");
    for (int i = 0; i < 4; ++i) step(500);
    save_png(directory/"lock.png");
    press_system_key();
    expect(lock_locked() && !has_text(lv_screen_active(), "Quick controls"), "The power key does nothing behind the lock");
    move_finger(4, 130, 3);
    for (int x = 20; x <= 140; x += 20) move_finger(x, 130, 2);
    lift_finger(140, 130);
    for (int i = 0; i < 10; ++i) step(15);
    expect(lock_locked() && has_text(lv_screen_active(), "Settings"), "A stroke from the edge does not go Back behind the lock");
    tap(26, 20);tap(160, 20);
    expect(has_text(lv_screen_active(), "Settings"), "Touches do not reach the page behind the lock");
    tap_lock('x'); // the stroke ended on a key of the pad, which typed it

    // A wrong PIN, a slide to the right key, Erase, then the right PIN.
    tap_lock('1');tap_lock('1');tap_lock('1');
    save_png(directory/"lock-typing.png");
    tap_lock('1');
    expect(lock_locked() && has_text(lv_layer_top(), "Wrong PIN") && !lock_wait_s(), "A wrong PIN keeps it locked");
    {
        lv_point_t one, two;
        expect(lock_key_point('1', &one) && lock_key_point('2', &two), "Keys 1 and 2");
        touch(one.x, one.y, true);step(30);
        for (int x = one.x; x <= two.x; x += 10) {touch(x, one.y, true);step(15);}
        touch(two.x, two.y, true);step(15);touch(two.x, two.y, false);step(30);
    }
    tap_lock('9');tap_lock('x');tap_lock('5');tap_lock('8');
    expect(lock_locked(), "Three digits do not open it");
    tap_lock('0');
    for (int i = 0; i < 4; ++i) step(30);
    expect(!lock_locked() && !has_text(lv_layer_top(), "Enter PIN"), "The right PIN opens the device");
    expect(has_text(lv_screen_active(), "Settings"), "The page is as it was left");

    // The display going dark locks (the device calls ui_lock then). Five wrong
    // tries are free; after them comes a wait that a restart would not shorten.
    ui_lock();step(30);
    expect(lock_locked(), "A display that went dark comes back locked");
    // An alarm rings over the lock screen and is dismissed without the PIN.
    model.view.alarm_ringing = true;step(40);
    expect(has_text(lv_layer_top(), "Dismiss alarm"), "An alarm shows over the lock screen");
    save_png(directory/"lock-alarm.png");
    tap(160, 177);step(1000);
    expect(last_action == ACT_ALARM_DISMISS && !model.view.alarm_ringing && !has_text(lv_layer_top(), "Dismiss alarm"), "The alarm is dismissed without the PIN");
    expect(lock_locked() && has_text(lv_layer_top(), "Enter PIN"), "Dismissing the alarm does not open the device");
    for (int n = 0; n < 5; ++n) {
        expect(!lock_wait_s(), "No wait within five tries");
        for (int i = 0; i < 4; ++i) tap_lock('7');
    }
    expect(lock_locked() && lock_wait_s() >= 29 && lock_wait_s() <= 30, "The fifth wrong PIN starts a wait of 30 s");
    step(600);
    save_png(directory/"lock-wait.png");
    tap_lock('2');tap_lock('5');tap_lock('8');tap_lock('0');
    expect(lock_locked(), "The right PIN is not taken during the wait");
    expect(lock_open("2580") == LOCK_WAIT && lock_locked(), "Nor over USB");
    for (int i = 0; i < 62; ++i) step(500);
    expect(!lock_wait_s() && has_text(lv_layer_top(), "Enter PIN"), "The wait ends by itself");
    tap_lock('2');tap_lock('5');tap_lock('8');tap_lock('0');
    for (int i = 0; i < 4; ++i) step(30);
    expect(!lock_locked(), "After the wait the right PIN opens it");

    // Turning it off takes the PIN.
    tap_setting("PIN lock");
    expect(keyboard_is_open() && has_text(lv_screen_active(), "Current PIN"), "Turning the lock off asks for the PIN");
    type_pad("1234");tap_label("Turn off");
    expect(keyboard_is_open() && lock_enabled() && has_text(lv_screen_active(), "Wrong PIN"), "A wrong PIN does not turn it off");
    for (int i = 0; i < 4; ++i) tap_key(KEYBOARD_ERASE);
    type_pad("2580");tap_label("Turn off");
    expect(!keyboard_is_open() && !lock_enabled() && !lock_locked(), "The PIN turns the lock off");
    expect(said("PIN lock is off") == toast_text(), "Turning it off is said");
    ui_lock();step(30);
    expect(!lock_locked(), "Nothing locks any more");
    for (unsigned depth = 0; depth < 4 && !has_text(lv_screen_active(), "Daylight"); ++depth) press_system_key();
    expect_text("Daylight");
    std::puts("PIN lock passed: set twice, Lock, wrong tries and the wait, the right PIN, and turning it off.");
}

void test_status_icons(const std::filesystem::path &directory)
{
    enum { OFF = 0x5574A8, IDLE = 0x94B0FF, PAPER = 0xFCFFFF, YELLOW = 0xFFEB58, INK = 0x060810 };
    expect_text("Daylight");
    auto usual = model.view.power;
    status_icons_pretend(RADIO_WIFI_OFF, RADIO_BT_OFF);step(40);
    auto s = status_spots();
    expect_pixel(s.dot_x, s.dot_y, OFF, "Wi-Fi off is grey");
    expect_pixel(s.rune_x, s.rune_y, OFF, "Bluetooth off is grey");
    save_png(directory/"status-radios-off.png");
    status_icons_pretend(RADIO_WIFI_IDLE, RADIO_BT_OFF);step(40);
    expect_pixel(s.outer_x, s.outer_y, IDLE, "Wi-Fi on but not joined is light blue");
    status_icons_pretend(RADIO_WIFI_BUSY, RADIO_BT_OFF);step(40);
    expect_pixel(s.dot_x, s.dot_y, YELLOW, "Wi-Fi joining lights its dot yellow");
    expect_pixel(s.outer_x, s.outer_y, IDLE, "Wi-Fi joining keeps its arcs light blue");
    status_icons_pretend(RADIO_WIFI_WEAK, RADIO_BT_OFF);step(40);
    expect_pixel(s.dot_x, s.dot_y, PAPER, "A weak signal lights the dot");
    expect_pixel(s.inner_x, s.inner_y, OFF, "A weak signal leaves the inner arc grey");
    status_icons_pretend(RADIO_WIFI_FAIR, RADIO_BT_OFF);step(40);
    expect_pixel(s.inner_x, s.inner_y, PAPER, "A fair signal lights the inner arc");
    expect_pixel(s.outer_x, s.outer_y, OFF, "A fair signal leaves the outer arc grey");
    status_icons_pretend(RADIO_WIFI_STRONG, RADIO_BT_OFF);step(40);
    expect_pixel(s.outer_x, s.outer_y, PAPER, "A strong signal lights both arcs");
    save_png(directory/"status-wifi-joined.png");
    status_icons_pretend(RADIO_WIFI_HOTSPOT, RADIO_BT_OFF);step(40);
    expect_pixel(s.outer_x, s.outer_y, YELLOW, "A hotspot is yellow");
    status_icons_pretend(RADIO_WIFI_OFF, RADIO_BT_READY);step(40);
    expect_pixel(s.rune_x, s.rune_y, IDLE, "Bluetooth on with nothing linked is light blue");
    expect_pixel(s.dot_x, s.dot_y, OFF, "Wi-Fi is grey while Bluetooth has the radio");
    status_icons_pretend(RADIO_WIFI_OFF, RADIO_BT_BUSY);step(40);
    expect_pixel(s.rune_x, s.rune_y, YELLOW, "Bluetooth searching or visible is yellow");
    status_icons_pretend(RADIO_WIFI_OFF, RADIO_BT_LINKED);step(40);
    expect_pixel(s.rune_x, s.rune_y, PAPER, "A Bluetooth link is white");
    save_png(directory/"status-bluetooth-linked.png");

    // The battery fills with its charge, warns in yellow and shows charging.
    expect_pixel(s.shell_x, s.shell_y, PAPER, "A measured battery has a white shell");
    expect_pixel(s.charge_x, s.charge_y, IDLE, "73% is light blue");
    expect_pixel(s.bolt_x, s.bolt_y, YELLOW, "Charging puts a bolt on the battery");
    // The plug: white on a computer, light blue on a charger, gone on battery.
    lv_area_t plug;
    expect(status_icons_plug_place(&plug) && plug.x2 + 7 == s.wifi.x1 && plug.y1 == s.wifi.y1, "A plug stands left of Wi-Fi");
    expect_pixel(plug.x1 + 2, plug.y1, PAPER, "A computer on the cable shows a white plug");
    expect_pixel(plug.x1 + 4, plug.y1 + 11, PAPER, "The plug has its cord");
    save_png(directory/"status-plug-computer.png");
    model.view.power = power_decode(0x08,0x55,24,8,1,false);step(40);s = status_spots();
    expect_pixel(s.charge_x, s.charge_y, IDLE, "24% is still light blue");
    expect_pixel(s.charge_x + 2, s.charge_y, IDLE, "24% fills three pixels");
    expect_pixel(s.charge_x + 3, s.charge_y, INK, "24% fills no more than three pixels");
    expect_pixel(s.bolt_x + 5, s.bolt_y, INK, "No bolt while discharging");
    expect(!status_icons_plug_place(&plug), "No plug on battery");
    expect_pixel(s.wifi.x1 - 14, s.wifi.y1, INK, "The plug's place is empty on battery");
    save_png(directory/"status-plug-none.png");
    model.view.power = power_decode(0x08,0x55,12,8,1,false);step(40);s = status_spots();
    expect_pixel(s.charge_x, s.charge_y, YELLOW, "12% is yellow");
    model.view.power = power_decode(0x28,0x14,100,8,1,false);step(40);s = status_spots();
    expect_pixel(s.charge_x + 11, s.charge_y + 5, IDLE, "100% fills the battery");
    expect(status_icons_plug_place(&plug), "A charger shows a plug");
    expect_pixel(plug.x1 + 2, plug.y1, IDLE, "Power without a computer is a light blue plug");
    save_png(directory/"status-plug-power.png");
    lv_area_t text;lv_obj_get_coords(wait_label("100%"), &text);
    expect(s.battery.x2 + 5 == text.x1 && text.x2 == 307 && s.wifi.x1 >= 175, "The icons stay four pixels left of the longest reading");
    model.view.power = power_decode(0x20,0x15,100,8,1,true);step(40);s = status_spots();
    expect_pixel(s.shell_x, s.shell_y, OFF, "No battery leaves a grey shell");
    lv_obj_update_layout(lv_screen_active());lv_obj_get_coords(wait_label("No battery"), &text);
    expect(s.battery.x2 + 5 == text.x1 && text.x2 <= 307, "A reading in words keeps the same line");
    save_png(directory/"status-no-battery.png");
    model.view.power = usual;step(40);s = status_spots();

    // Touching the radio icons opens the app for the radio in use; touching
    // the battery still opens Quick controls.
    tap((s.wifi.x1 + s.bluetooth.x2) / 2, 20);wait_label("Find devices");
    auto in_app = status_spots();
    expect(in_app.battery.x2 == 287 && in_app.wifi.y1 == 14, "App headers carry the icons before the app icon");
    expect_pixel(in_app.rune_x, in_app.rune_y, PAPER, "The Bluetooth app header shows the link");
    expect_pixel(in_app.charge_x, in_app.charge_y, IDLE, "The app header shows the battery");
    save_png(directory/"status-app-header.png");
    leave_program(73);
    status_icons_pretend(RADIO_WIFI_STRONG, RADIO_BT_OFF);step(40);
    tap((s.wifi.x1 + s.bluetooth.x2) / 2, 20);wait_label("Find Wi-Fi networks");
    in_app = status_spots();
    expect_pixel(in_app.outer_x, in_app.outer_y, PAPER, "The Wi-Fi app header shows the signal");
    leave_program(71);
    tap(s.battery.x1 + 10, 12);wait_label("Quick controls");press_system_key();expect_text("Daylight");

    // No app title runs under the icons: a header gives up the plug's place first.
    for (unsigned id = 1; id <= 100; ++id) {
        if (!library_available(id)) continue;
        lv_point_t size;
        lv_text_get_size(&size, library_name(id), &day_pixel_title, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (52 + size.x > 277 - STATUS_ICONS_NARROW - 4)
            throw std::runtime_error(std::string("Title too long for the header icons: ") + library_name(id));
    }

    // Without the test override the icons follow the radios themselves.
    status_icons_pretend(-1, -1);step(40);s = status_spots();
    expect_pixel(s.rune_x, s.rune_y, OFF, "Bluetooth starts off");
    from_home(73);tap_label("Turn Bluetooth on");wait_label("Turn Bluetooth off");
    for (int i = 0; i < 60; ++i) step(40);
    in_app = status_spots();
    expect_pixel(in_app.rune_x, in_app.rune_y, IDLE, "Turning Bluetooth on lights the header icon");
    tap_label("Turn Bluetooth off");wait_label("Turn Bluetooth on");
    for (int i = 0; i < 60; ++i) step(40);
    expect_pixel(in_app.rune_x, in_app.rune_y, OFF, "Turning Bluetooth off greys the header icon");
    leave_program(73);
    std::puts("Status icons passed: every Wi-Fi, Bluetooth and battery state, on Home and in app headers.");
}

void pick_file(const char *name)
{
    tap_label("Open file");tap_label("Internal");tap_label(name);
}

void test_storage_navigation(const std::filesystem::path &directory)
{
    from_home(21);
    tap_label("Internal");tap_label("Menu");tap_label("New folder");
    fill_text("UX shelf");tap_label("Save");tap_label("[+] UX shelf");
    tap_label("Menu");tap_label("New file");fill_text("field-note.txt");tap_label("Save");
    tap_label("field-note.txt");tap_label("Rename");fill_text("short-note.txt");tap_label("Save");
    tap_label("Menu");tap_label("Filter");fill_text("short-note");tap_label("Find");
    wait_label("short-note.txt");tap_label("Menu");tap_label("Sort");tap_label("Size");wait_label("short-note.txt");
    save_png(directory/"files-browser.png");tap_label("Menu");tap_label("Clear filter");wait_label("short-note.txt");
    tap(27,20);wait_label("[+] UX shelf");tap(27,20);wait_label("Choose storage");leave_program(21);

    from_home(22);tap_label("Mount");wait_label("Browse");tap_label("Browse");wait_label("Drives");
    tap(27,20);wait_label("Eject");tap_label("Eject");wait_label("Eject SD card?");tap_label("Cancel");
    wait_label("CARD ONLINE");save_png(directory/"sd-card-mounted.png");leave_program(22);
}

void test_document_tools(const std::filesystem::path &directory)
{
    from_home(24);tap_label("Open file");tap_label("Cancel");wait_label("New file");
    tap_label("New file");tap_label("Internal");tap_label("Choose");
    fill_text("field.txt");tap_label("Next");wait_label("Edit draft");
    // Exercise a real touch on the keyboard before entering the test text.
    save_png(directory/"editor-keyboard.png");
    tap_key('n');
    expect(!std::strcmp(keyboard_text(),"N"),"Touch keyboard did not add its key");
    fill_text("First observation");tap_label("Apply");tap_label("Undo");expect_text("(empty)");
    tap_label("Edit");fill_text("Second observation");tap_label("Apply");tap_label("Save file");
    wait_label("Back");tap_label("Back");leave_program(24);
    from_home(24);pick_file("field.txt");wait_label("Second observation");
    tap_label("More");tap_label("Find");fill_text("observation");tap_label("Find");
    wait_label("Match at byte 8\n\nobservation");tap_label("Back");save_png(directory/"editor-document.png");
    leave_program(24);
    from_home(27);pick_file("field.txt");wait_label("No expected digest");tap_label("More");tap_label("Save .sha256");
    wait_label("Companion .sha256 saved");tap_label("Back");tap_label("More");tap_label("Load .sha256");wait_label("Match");
    leave_program(27);
    from_home(24);pick_file("field.txt");wait_label("Saved on disk");tap_label("Edit");
    fill_text("Second Observation");tap_label("Apply");tap_label("Save file");wait_label("Back");tap_label("Back");leave_program(24);
    from_home(27);pick_file("field.txt");wait_label("Mismatch");tap_label("More");tap_label("Load .sha256");
    wait_label("Mismatch");save_png(directory/"integrity-mismatch.png");leave_program(27);
    const char *root=nullptr;
    expect(files_access_begin(0,0,&root),"Simulator Internal unavailable");
    // This is the simulator's fresh private test directory for this process.
    const auto book=std::filesystem::path(root)/"walk.md";
    std::ofstream output(book);output<<std::string(383,'a')<<"€Second page";output.close();
    files_access_end(0);
    from_home(30);pick_file("walk.md");wait_label("1 / 2");tap_label("Next");wait_label("Second page");
    tap_label("More");tap_label("Mark page");wait_label("Unmark page");
    tap_label("Prev");wait_label("1 / 2");leave_program(30);
    from_home(30);tap_label("Continue");wait_label("1 / 2");tap_label("More");tap_label("Bookmarks");tap_label("Page 2");
    wait_label("Second page");save_png(directory/"reader-bookmark.png");leave_program(30);
    char report[192];expect(file_tools_selftest(report,sizeof(report)),report);expect(organizer_selftest(report,sizeof(report)),report);
    std::puts("Touch keyboard, editor undo/find/save/reopen, changed digest, and bookmark reopen passed.");
}

void form_field(const char *label,const char *value)
{
    tap_label(label);fill_text(value);tap_label("Done");
}

void inspect_editors(const std::filesystem::path &directory)
{
    from_home(3);tap_label("Search apps");fill_text("timer");save_png(directory/"finder-search.png");
    tap_label("Search");wait_label("Multi-Timer");tap_label("Multi-Timer");wait_label("Edit timer");
    tap_label("Edit timer");tap_label("00:01:00");fill_text("1:30");tap_label("Use");
    wait_label("00:01:30");save_png(directory/"timer-editor.png");tap_label("Save timer");
    tap_label("Start");tap_label("Pause");wait_label("Resume");tap_label("Reset");leave_program(15);
    from_home(14);tap_label("Start");step(500);tap_label("Lap");tap_label("Pause");
    tap_label("Reset");wait_label("Reset stopwatch?");tap_label("Keep laps");wait_label("Resume");leave_program(14);
    from_home(41);tap_label("AC");tap_label("7");tap_label("*");tap_label("(");
    tap_label("4");tap_label("+");tap_label("2");tap_label(")");tap_label("=");wait_label("42");
    expect_text("7*(4+2)");
    save_png(directory/"calculator-result.png");tap_label("History");wait_label("7*(4+2)");wait_label("42");
    tap_label("Done");tap_label("42");save_png(directory/"calculator-editor.png");tap_label("Cancel");leave_program(41);
    from_home(42);wait_label("0 C");tap_label("Swap");wait_label("32 F");
    tap_label("Temperature");tap_label("Length");
    auto *unit_name=wait_label("Millimeters");
    lv_area_t unit_bounds;lv_obj_get_coords(unit_name,&unit_bounds);
    tap((unit_bounds.x1+unit_bounds.x2)/2,(unit_bounds.y1+unit_bounds.y2)/2);
    wait_label("From unit");tap_label("m");
    tap_label("cm");tap_label("km");tap_label("0");fill_text("2500");tap_label("Convert");wait_label("2.5 km");
    save_png(directory/"converter-editor.png");leave_program(42);
    from_home(5);tap_label("Power history");wait_label("Live");tap_label("Live");leave_program(5);
    from_home(6);tap_label("Memory history");wait_label("Live");tap_label("Live");leave_program(6);
    from_home(71);tap_label("IP and DNS");tap_label("DNS  Auto");wait_label("DNS server");save_png(directory/"wifi-address-editor.png");
    tap_key('1');tap_label("Done");wait_label("DNS  1");leave_program(71);
    from_home(72);tap_label("Set host");save_png(directory/"network-host-editor.png");leave_program(72);
    from_home(80);tap_label("Time zone");save_png(directory/"clock-timezone-editor.png");leave_program(80);
    from_home(21);tap_label("Internal");tap_label("Menu");tap_label("New folder");save_png(directory/"files-name-editor.png");tap_label("Cancel");leave_program(21);
    from_home(31);wait_label("New");tap_label("New");tap_label("Priority 1-3: 2");tap_label("1 / High");
    tap_label("Priority 1-3: 1");tap_label("2 / Normal");tap_label("Task: Tap to enter");fill_text("Charge recorder");
    save_png(directory/"tasks-editor.png");tap_label("Done");form_field("Due YYYY-MM-DD: -","2025-12-01");
    tap_label("Save");tap_label("Charge recorder");tap_label("Mark complete");wait_label("No active tasks");
    tap_label("Options");tap_label("Completed");wait_label("Charge recorder");save_png(directory/"tasks-completed.png");leave_program(31);
    from_home(32);wait_label("New");tap_label("New");form_field("Item: Tap to enter","Microphone");
    form_field("Kit: Tap to enter","Field kit");tap_label("Save");tap_label("Microphone");tap_label("Pack item");
    wait_label("Packed   /   Field kit   /   Qty 1");tap_label("Options");tap_label("New trip");tap_label("Reset marks");
    wait_label("To pack   /   Field kit   /   Qty 1");save_png(directory/"packing-trip.png");leave_program(32);
    from_home(33);wait_label("New");tap_label("New");form_field("Purchase: Tap to enter","Test");
    tap_label("Save");wait_label("Enter a category");wait_label("Purchase: Test");
    tap_label("Cancel");wait_label("New");
    for(const auto &purchase: {std::pair{"Tea","3.25"},std::pair{"Lunch","4.75"}}){
        tap_label("New");form_field("Purchase: Tap to enter",purchase.first);form_field("Category: Tap to enter","Meals");
        form_field("Amount: Tap to enter",purchase.second);save_png(directory/"expenses-form.png");tap_label("Save");wait_label("New");
    }
    tap_label("Options");tap_label("Category filter");tap_label("Meals");tap_label("Options");tap_label("Totals");
    wait_label("Totals / Meals\n\nUSD  8.00\n");save_png(directory/"expenses-total.png");leave_program(33);
    std::puts("Search, timer, calculator, Wi-Fi and network editors, tasks, trip reset and expense entry/totals passed.");
}

void test_media_browsers(const std::filesystem::path &directory)
{
    const char *root=nullptr;
    expect(files_access_begin(0,0,&root),"Simulator Internal unavailable");
    std::filesystem::path fsroot(root);files_access_end(0);
    std::filesystem::create_directory(fsroot/"Studio");
    std::ofstream wave(fsroot/"Studio"/"sample.wav",std::ios::binary);
    auto little=[&](unsigned n,unsigned bytes){while(bytes--){wave.put(static_cast<char>(n&255));n>>=8;}};
    wave.write("RIFF",4);little(16036,4);wave.write("WAVEfmt ",8);little(16,4);little(1,2);little(1,2);
    little(8000,4);little(16000,4);little(2,2);little(16,2);wave.write("data",4);little(16000,4);
    for(int i=0;i<8000;++i)little(0,2);
    wave.close();expect(wave.good(),"Writing simulator WAV fixture");
    from_home(52);tap_label("Browse");tap_label("Cancel");tap_label("Browse");tap_label("Internal");tap_label("[+] Studio");
    tap_label("sample.wav");wait_label("sample.wav");wait_label("0:00 / 0:01");
    expect(lv_obj_has_state(lv_obj_get_parent(wait_label("Play")),LV_STATE_CHECKED),"Selected WAV highlights Play");
    save_png(directory/"audio-selected.png");leave_program(52);
    from_home(59);
    const std::array<const char *,16> scene={
        "0000000000000000","0010000000330000","0000000003333000","0000010003330000",
        "0000000000330000","0000000000000000","0000500000050000","0005550000555000",
        "0055555005555500","0556665555666550","5566666556666655","6666666666666666",
        "4444666666664444","4444444444444444","0044444774444400","0004444774444000"};
    unsigned brush=1;
    for(unsigned color:{1u,3u,5u,6u,4u,7u}){
        while(brush!=color){tap_label("Color");brush=(brush+1)%8;}
        for(int y=0;y<16;++y)for(int x=0;x<16;){
            if(scene[y][x]-'0'!=(int)color){++x;continue;}
            int end=x;while(end+1<16&&scene[y][end+1]-'0'==(int)color)++end;
            int start_x=25+8*x,stop_x=25+8*end,py=54+8*y;
            move_finger(start_x,py);if(end>x)move_finger(stop_x,py);
            lift_finger(stop_x,py);x=end+1;
        }
    }
    save_png(directory/"pixel-paint-art.png");
    expect_text("Pink brush");
    tap_label("Export BMP");std::string art;
    for(const auto &entry:std::filesystem::directory_iterator(fsroot)) {
        if(entry.path().extension()==".BMP" && entry.path().filename().string().rfind("PX",0)==0)art=entry.path().filename().string();
    }
    expect(!art.empty(),"Pixel Paint export missing from Files Internal");
    wait_label(("Internal / "+art).c_str());leave_program(59);
    from_home(58);tap_label("Browse");tap_label("Internal");tap_label(art.c_str());wait_label((art+"   16x16").c_str());
    tap_label("Zoom");
    auto *zoom_caption=wait_label("Zoom");
    expect(lv_obj_get_width(zoom_caption)<=lv_obj_get_width(lv_obj_get_parent(zoom_caption))-6,
           "Zoom caption fits beside Fit in the selected language");
    save_png(directory/"image-export-reopened.png");tap_label("Rotate");tap_label("Fit");
    wait_label("1x / 90 deg / fit");leave_program(58);
    from_home(53);tap_label("Tap tempo");step(40);tap_label("Tap tempo");wait_label("136 BPM");
    step(160);tap_label("Tap tempo");wait_label("120 BPM"); // mean of 440 and 560 ms
    step(2100);tap_label("Tap tempo");wait_label("Tap again on the next beat");
    step(200);tap_label("Tap tempo");wait_label("100 BPM"); // a new sequence of 600 ms
    step(2100);tap_label("Tap tempo");step(100);tap_label("Tap tempo");wait_label("120 BPM");leave_program(53);
    std::puts("Media picker cancel, nested WAV selection, pixel painting, BMP export and viewer reopen passed.");
}

#include "launcher_workflows.inc"
#include "everyday_files_media.inc"
#include "utility_workflows.inc"
#include "bluetooth_workflow.inc"
#include "everyday_network.inc"

// After each screenshot: which labels do not fit where they stand, and, in a
// Russian run, which still show English words. Written beside the pictures.
void audit_walk(lv_obj_t *obj, const std::string &shot)
{
    if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return;
    if (lv_obj_check_type(obj, &lv_label_class)) {
        std::string text = lv_label_get_text(obj);
        lv_area_t own, frame;
        lv_obj_get_coords(obj, &own);
        bool on_screen = own.x2 >= 0 && own.x1 < width && own.y2 >= 0 && own.y1 < height;
        if (on_screen && !text.empty()) {
            if (russian_run && std::regex_search(text, std::regex("[A-Za-z]{3}"))) latin_shown.emplace(text, shot);
            lv_obj_t *parent = lv_obj_get_parent(obj);
            lv_obj_get_coords(parent, &frame);
            bool scrolls = false;
            for (lv_obj_t *above = parent; above; above = lv_obj_get_parent(above))
                if (lv_obj_get_scroll_x(above) || lv_obj_get_scroll_right(above) > 0) scrolls = true;
            if (!scrolls && lv_label_get_long_mode(obj) == LV_LABEL_LONG_MODE_CLIP && (own.x2 > frame.x2 || own.x1 < frame.x1 || own.x2 >= width))
                crowded.emplace(text + "  [past its box by " + std::to_string(std::max<int>(own.x2 - frame.x2, own.x2 - width + 1)) + "]", shot);
            for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
                lv_obj_t *other = lv_obj_get_child(parent, static_cast<int32_t>(i));
                if (other == obj || !lv_obj_check_type(other, &lv_label_class) || lv_obj_has_flag(other, LV_OBJ_FLAG_HIDDEN) || !*lv_label_get_text(other)) continue;
                lv_area_t theirs;
                lv_obj_get_coords(other, &theirs);
                if (own.x1 <= theirs.x2 && theirs.x1 <= own.x2 && own.y1 <= theirs.y2 && theirs.y1 <= own.y2 && own.x1 <= theirs.x1)
                    crowded.emplace(text + "  [over \"" + lv_label_get_text(other) + "\"]", shot);
            }
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(obj); ++i) audit_walk(lv_obj_get_child(obj, static_cast<int32_t>(i)), shot);
}
void audit(const std::string &shot)
{
    audit_walk(lv_screen_active(), shot);
    audit_walk(lv_layer_top(), shot);
}
void audit_write(const std::filesystem::path &directory)
{
    auto write = [&](const char *name, const std::map<std::string, std::string> &lines) {
        FILE *file = std::fopen((directory / name).string().c_str(), "w");
        if (!file) return;
        for (const auto &line : lines) std::fprintf(file, "%-24s %s\n", line.second.c_str(), line.first.c_str());
        std::fclose(file);
    };
    write("crowded.txt", crowded);
    if (!russian_run) return;
    write("latin.txt", latin_shown);
    FILE *file = std::fopen((directory / "missing.txt").string().c_str(), "w");
    if (!file) return;
    for (const auto &text : texts_missing) std::fprintf(file, "%s\n", text.c_str());
    std::fclose(file);
}

// The scenic Home: the landscape with its sun and moon, the shelves after it,
// and the choice between this Home and the cards.
void at_time(int hour, int minute)
{
    clock_base = 20796LL * 86400 + hour * 3600 + minute * 60; // Wednesday 9 December 2026
    clock_set_ms = now_ms;
    step(40);
    step(40);
}
void drag(int from_x, int to_x, int y)
{
    move_finger(from_x, y, 2);
    for (int n = 1; n <= 8; ++n) move_finger(from_x + (to_x - from_x) * n / 8, y);
    lift_finger(to_x, y);
    for (int n = 0; n < 30; ++n) step(20);
}
void hold_finger(int x, int y, int milliseconds)
{
    touch(x, y, true);
    for (int spent = 0; spent < milliseconds; spent += 20) step(20);
    touch(x, y, false);
    step(40);
}
// The side button: the way to the controls on Home, Back everywhere else.
bool on_screen(const char *text) { return has_text(lv_screen_active(), text) || has_text(lv_layer_top(), text); }
void test_side_button()
{
    ui_check_launch(1);
    expect_text("Daylight");
    press_side_button();
    expect_text("Quick controls");
    press_side_button();
    expect(!on_screen("Quick controls"), "On Home a second press closes the controls");
    expect_text("Daylight");
    // Back dismisses one layer at a time when a dialog or the switcher covers Home.
    press_side_button();
    tap_label("Restart");
    expect_text("Restart Daylight?");
    auto before = last_action;
    press_side_button();
    expect(!on_screen("Restart Daylight?") && last_action == before, "Back cancels restart");
    expect_text("Quick controls");
    tap_label("Switch app");
    expect_text("Recent");
    press_side_button();
    expect(!on_screen("Recent") && on_screen("Quick controls"), "Back closes the switcher and leaves its controls");
    press_side_button();
    tap(65,20);
    expect_text("Recent");
    press_side_button();
    expect(!on_screen("Recent") && !on_screen("Quick controls"), "Back closes the switcher opened from Home");
    // In an app it goes back a step, and from the app's first page Home.
    open_settings();
    expect_text("Brightness");
    tap_setting("Cat");
    expect_text("Name");
    press_side_button();
    expect(!on_screen("Quick controls"), "In an app the side button does not open the controls");
    expect_text("Brightness");
    // Controls opened from the app's own header are closed by it.
    press_system_key();
    expect_text("Quick controls");
    press_side_button();
    expect(!on_screen("Quick controls"), "Back closes the controls");
    expect_text("Brightness");
    tap_setting("Brightness");
    expect_text("80%");
    press_side_button();
    expect(!on_screen("80%") && on_screen("Cat"), "Back closes the brightness picker and keeps Settings");
    // The keyboard is put away, and the page that asked for it stays.
    tap_setting("Cat");
    tap_label("Name");
    for (int wait = 0; wait < 10 && !keyboard_is_open(); ++wait) step(40);
    expect(keyboard_is_open(), "The cat's name is typed on the keyboard");
    press_side_button();
    expect(!keyboard_is_open(), "The side button puts the keyboard away");
    expect_text("Name");
    press_side_button();
    expect_text("Brightness");
    press_side_button();
    expect_text("Daylight");
    expect(!on_screen("Quick controls"), "Home is reached without the controls");
    // A screen Home opens over itself is left the same way.
    if (!on_screen("Edit Home")) drag(60, 260, 100); // Settings was opened from Home's last page
    expect_text("Edit Home");
    tap_label("Home style");
    expect_text("Scenic");
    press_side_button();
    expect_text("Edit Home");
    expect(!on_screen("Quick controls"), "Back from the choice of Home");
    ui_check_launch(1);
    ui_check_launch(11);
    tap(200,90);
    expect_text("--:--");
    press_side_button();
    expect(!on_screen("--:--") && on_screen("Set time"), "Back closes the time keypad and keeps the clock editor");
    ui_check_launch(1);
    from_home(21);
    tap_label("Internal");
    tap_label("Menu");
    tap_label("New folder");
    expect(keyboard_is_open(), "Files asks for a folder name");
    press_side_button();
    expect(!keyboard_is_open(), "Back cancels the new folder");
    wait_label("Menu");
    ui_check_launch(1);
    std::puts("Side button passed: modal and keyboard cancellation, controls, switcher, and Back in Files, Clock, Settings and the Home editor.");
}

void scenic_home_again()
{
    ui_check_launch(2);
    ui_check_launch(1);
    while (home_launcher_page()) drag(60, 260, 120);
}

// Verify actual pixels in the jump, including saved gear, on both panels.
// The apex moves a few rows depending on when the display timer ran.
static void check_orbit_frame()
{
    lv_refr_now(nullptr);
    const auto *screen=panel_pixels();
    auto look=cat_look_current();
    cat_sprite_t cat;
    cat_look_sprite(&cat,CAT_LEAP,&look);
#ifdef CONFIG_DAYLIGHT_EMODOT
    constexpr int pitch=360,scale=3;
#else
    constexpr int pitch=320,scale=2;
#endif
    bool found=false,obstacle=false;
    for (int top=0;top<18*scale && !found;++top) {
        found=true;
        for (int r=0;r<CAT_ART_H && found;++r) for (int c=0;c<CAT_ART_W;++c) {
            int index=cat.cells[r][c];
            int x=pitch/2+(c-CAT_ART_W/2)*scale+1;
            if (index && screen[(top+r*scale+1)*pitch+x]!=ink565(cat.palette[index])) {
                found=false;
                break;
            }
        }
    }
    for (int y=25*scale;y<35*scale;++y)
        for (int x=pitch/2-12*scale;x<pitch/2+12*scale;++x)
            if (screen[y*pitch+x]==ink565(0xbf6131)) obstacle=true;
    expect(found && obstacle,"Saved Cat Studio sprite clears the pile at the top of the planet");
}

#ifdef CONFIG_DAYLIGHT_EMODOT
#include "arcade_checks.inc"
#include "fidget_checks.inc"
#else
#include "landscape_checks.inc"
#endif

void test_scenic_home(const std::filesystem::path &directory)
{
    ui_check_launch(2);
    home_launcher_cards_only(false);
    expect(home_launcher_style() == HOME_SCENIC, "A new device has the scenic Home");
    ui_check_launch(1);
    expect(home_launcher_scenic() && home_launcher_page() == 0, "Home opens on the landscape");
    expect(!has_text(lv_screen_active(), "Daylight"), "The scenic Home has no wordmark");
    expect_text("73%"); // the charge in figures, beside the battery
    expect(!has_text(lv_screen_active(), "USB / charging"), "The scenic Home does not name the power source");

    // The sun crosses from left to right and the moon after it; the colours follow.
    static const struct { int hour, minute; const char *name; } times[] = {{5, 40, "0540"}, {6, 30, "0630"}, {7, 30, "0730"}, {9, 41, "0941"}, {12, 0, "1200"},
        {15, 0, "1500"}, {17, 0, "1700"}, {17, 50, "1750"}, {18, 30, "1830"}, {21, 0, "2100"}, {0, 0, "0000"}, {3, 0, "0300"}};
    int before = -1, x = 0, y = 0, radius = 0;
    for (const auto &time : times) {
        at_time(time.hour, time.minute);
        char clock[8];
        std::snprintf(clock, sizeof(clock), "%02d:%02d", time.hour, time.minute);
        expect_text(clock);
        home_scene_light(&x, &y, &radius);
        expect(x-radius > 170 && y-radius >= 26 && x+radius < width, "Home keeps the light clear of the clock and status");
        bool rises = time.hour == 18 || (time.hour == 6 && time.minute == 30); // the moon, then the sun, begins at the left again
        expect(before < 0 || (rises ? x < before : x > before), "The light moves to the right through the day and the night");
        before = x;
        save_png(directory / (std::string("scenic-") + time.name + ".png"));
    }
    at_time(12, 0);
    expect(home_scene_light(&x, &y, &radius) && x == 249 && y == 47, "Noon in the open sky to the right");
    expect_pixel(x, y + 6, 0xFFEB58, "The clock does not cross the noon sun");
    at_time(15, 0);
    expect(home_scene_light(&x, &y, &radius) && x > 200, "The afternoon sun is past the time");
    expect_pixel(x, y + 6, 0xFFEB58, "The sun is the kit's yellow");
    at_time(15, 46);
    expect(home_scene_light(&x, &y, &radius), "The sun remains visible before its vertical step");
    const int prior_x = x, prior_y = y;
    at_time(15, 47);
    expect(home_scene_light(&x, &y, &radius) && x == prior_x && y == prior_y + 2, "The light can move down without moving across");
    expect_pixel(x, y + radius, 0xFFEB58, "The vertical step redraws the sun below the clock text");
    at_time(18, 18);
    expect(home_scene_light(&x,&y,&radius) && radius==16 && home_scene_bright(x-8,y+4), "Crescent is visible above the peaks at dusk");
    expect_pixel(x-8, y+4, KIT_PAPER, "The moon is clear of the mountains");
    save_png(directory / "scenic-1818.png");
    at_time(0, 0);
    expect_pixel(4, 150, 0x162048, "The night's mountains are dark");
    const auto sound_before = cat_volume();
    const auto focus_before = model.view.focus_state;
    model.view.focus_state = FOCUS_IDLE;
    cat_set_volume(CAT_QUIET);
    cat_set_voice(cat_hears);
    cat_said_count = 0;
    cat_rest(1);
    cat_rest(0);
    expect(cat_do("sleep"), "Settle down at midnight");
    cat_ticks(22);
    tap(cat_number("x"),cat_number("y") - 14);
    expect(cat_field("doing")=="woken" && cat_said_count==1 && cat_said==CAT_SAYS_TRILL,
           "A nighttime tap wakes the sleeping cat with one trill");
    cat_ticks(18);
    tap(220,213);
    expect(cat_said_count==2 && cat_said==CAT_SAYS_PURR, "The Brush button gets a nighttime reply");
    cat_ticks(40);
    expect(cat_do("sneeze"),"Start an automatic activity at night");
    cat_ticks(40);
    expect(cat_said_count==2, "No automatic sound at night after the tap cooldown");
    cat_set_voice(nullptr);
    cat_set_volume(sound_before);
    model.view.focus_state = focus_before;
    at_time(9, 41);
    char date[48];
    home_launcher_date(&model.view, date, sizeof(date));
    expect(std::string(date) == (russian_run ? "\xD0\xA1\xD0\xA0 9 \xD0\x94\xD0\x95\xD0\x9A" : "WED 9 DEC"), "The ninth of December 2026 is a Wednesday");
    expect_text(date);
    expect_pixel(4, 2, 0x162E94, "The day's sky begins deep blue");

    // The lines on the sky open what they tell of, and the dock its five apps.
    tap(100, 40);
    expect_text("Set time");
    scenic_home_again();
    tap(100, 96);
    expect_text("Focus timer");
    scenic_home_again();
    expect_text("Feed");
    expect_text("Brush");
    expect_text("Nap");
    cat_rest(1);
    cat_rest(0);
    expect(cat_do("hungry"), "Create a hungry cat for the Feed button");
    auto served=now_ms;
    tap(40, 213);
    expect(cat_field("doing")=="eat", "Feed serves a meal");
    cat_ticks(18);
    tap(160, 213);
    expect(cat_number("food")==100 && cat_field("doing")!="eat", "Pet responds while the served meal still counts");
    cat_until_idle(directory,"meal",0);
    while (now_ms-served<120000 && !cat_number("pile")) cat_ticks(1);
    expect(cat_number("pile") && now_ms-served>=89000 && now_ms-served<=120000,
           "Served meal produces a pile within two minutes");
    cat_until_idle(directory,"after-meal",0);
    save_panel(directory/"scenic-pile.png");
    auto old_frame=pixels;
    cat_ticks(2);
    lv_refr_now(nullptr);
    int changed=0;
    for (int r=137;r<161;++r) for (int c=291;c<313;++c)
        changed+=old_frame[320*r+c]!=pixels[320*r+c];
    expect(changed>0,"The wisps move above a stationary pile");
    tap(cat_number("x"),cat_number("y")-18);
    expect(cat_number("pile") && cat_field("doing")!="idle","Tap the cat beside a pile without cleaning it");
    tap(301,175);
    expect(!cat_number("pile"),"Tap the pile separately from the cat");
    cat_until_idle(directory,"clean",0);
    for (const char *game : {"butterfly","star","knead","box","leaf","yarn"}) {
        tap(100,213);
        expect(cat_field("doing")==game && home_launcher_page()==0, game);
        cat_until_idle(directory,game,0);
    }
    tap(160,213);
    auto reaction = cat_field("doing");
    expect(reaction=="petted" || reaction=="pounce" || reaction=="roll" || reaction=="wave" || reaction=="stretch", "Pet gives a reaction");
    tap(220,213);
    expect(cat_field("doing")=="brush", "Brush starts grooming immediately");
    cat_ticks(5);
    save_png(directory/"scenic-brush.png");
    cat_until_idle(directory,"brushed",0);
    lv_area_t nap;
    lv_obj_get_coords(lv_obj_get_parent(wait_label("Nap")),&nap);
    tap(cat_number("x"),nap.y1);
    expect(cat_field("doing")=="sleep", "Nap wins at the boundary under the cat's feet");
    cat_ticks(18);
    tap(280,213);
    expect(cat_field("doing")=="woken", "Tap Nap again to wake the cat");
    cat_until_idle(directory,"awake",0);
    drag(280,60,213);
    expect(home_launcher_page()==1,"Swipe over the cat controls to get to games");
    drag(60,260,213);
    expect(home_launcher_page()==0 && cat_field("doing")!="sleep","A swipe over Nap did not put the cat to sleep");
    ui_check_launch(2);
    cat_set_enabled(false);
    scenic_home_again();
    static const char *const docked[] = {"Focus timer", "Notes", "Tasks", "Daily alarm", "Files"};
    for (int n = 0; n < 5; ++n) {
        tap(40 + n * 60, 221);
        for (int wait = 0; wait < 20 && !has_text(lv_screen_active(), docked[n]); ++wait) step(40);
        expect_text(docked[n]);
        scenic_home_again();
    }
    ui_check_launch(2);
    cat_set_enabled(true);
    scenic_home_again();
    expect_text("Pet");
    // The icons at the top right open the controls, which lead to the other apps in use.
    tap(290, 12);
    expect_text("Quick controls");
    expect_text("Switch app");
    press_system_key();
    expect(!has_text(lv_layer_top(), "Quick controls") && home_launcher_scenic(), "The key closes the controls over the scenic Home");

    // Nothing lies before the first page: it gives and goes back. The shelves follow it.
    drag(60, 260, 120);
    expect(home_launcher_page() == 0, "A stroke to the right on the first page stays there");
#ifdef CONFIG_DAYLIGHT_EMODOT
    move_finger(250, 120, 2);
    for (int n = 1; n <= 6; ++n) move_finger(250 - n * 20, 120);
    save_png(directory / "scenic-to-shelf.png");
    expect(ui_round_wallpaper().cells && ui_round_wallpaper().shift < -60, "Landscape follows the stroke");
    for (int n = 5; n >= 0; --n) move_finger(250 - n * 20, 120);
    lift_finger(250, 120);
    for (int n = 0; n < 30; ++n) step(20);
    lv_refr_now(nullptr);
    expect(ui_round_wallpaper().cells && ui_round_wallpaper().shift == 0, "Cancel restores the landscape");
#endif
    drag(260, 60, 120);
    constexpr int first_shelf = 2+FIDGET_PAGES;
    expect(home_launcher_page() == 1, "A stroke to the left opens Games");
    test_arcade(directory);
    expect(home_launcher_page() == 1, "Games returns to its Home page");
    drag(260, 60, 120);
    expect(home_launcher_page() == 2, "Anti-stress follows Games");
    test_fidgets(directory);
    drag(260, 60, 120);
    expect(home_launcher_page() == first_shelf, "A stroke to the left reaches the first app shelf");
    expect_text("Search apps");
    expect_text("Focus Timer");
    expect_text("Settings");
    expect_text(date);
    expect(icons_drawn_true(lv_screen_active()) >= 8, "A shelf shows its icons at double size");
    save_png(directory / "scenic-shelf-1.png");
#ifdef CONFIG_DAYLIGHT_EMODOT
    expect(!ui_round_wallpaper().cells, "Shelf has no lingering landscape");
#endif
    tap(123, 167); // the name beneath the second row's second icon
    expect_text("Calculator");
    ui_check_launch(1);
    expect(home_launcher_page() == 0, "Home is its first page again");
    const auto friend_volume=cat_volume();
    cat_set_volume(CAT_QUIET);
    model.view.focus_state=FOCUS_IDLE;
    expect(hatch_friends()!=0 && !(hatch_friends() & (hatch_friends()-1)), "One friend hatched today");
    // Wait for any existing activity to finish, then observe the first hello.
    for (int i=0;i<160 && cat_field("doing")!="friend";++i) step(125);
    expect(cat_field("doing")=="friend","Newly hatched friend greets the cat on Scenic Home");
    cat_ticks(8);
    expect(fidget_pending(),"Greeting has its own call");
    int16_t call[441];
    expect(fidget_pcm(call,441,true,0)>0,"The friend's greeting is audible");
    while (fidget_pcm(call,441,false,0)>0) {}
    cat_ticks(31);
    expect(cat_field("doing")=="friend" && std::stoi(cat_field("x"))<220,"Cat follows its new friend");
    lv_refr_now(nullptr);
    save_panel(directory/"hatch-home.png");
    bool returned=false;
    for (int i=0;i<60 && cat_field("doing")=="friend";++i) {
        cat_ticks(1);
        returned |= cat_number("x")==262;
    }
    expect(returned && cat_field("doing")!="friend","Friend leaves and cat returns");
    // Watch the next automatic hop without waking the speaker during Focus.
    auto old_deadline=model.deadline_ms;
    model.view.focus_state=FOCUS_RUNNING;
    model.deadline_ms=now_ms+1200000;
    int waited=0;
    while (waited<2200 && cat_field("doing")!="friend") { cat_ticks(1); ++waited; }
    expect(waited>600 && waited<2200,"A friend returns occasionally");
    cat_ticks(28);
    expect(cat_field("doing")=="friend" && cat_number("x")==262,"Cat watches the hop in place");
    expect(!fidget_pending(),"Focus silences automatic friend calls");
    tap(206,154);
    expect(fidget_pending() && cat_field("doing")=="friend","The friend replies to a deliberate tap in Focus");
    while (fidget_pcm(call,441,false,0)>0) {}
    tap(160,213);
    expect(cat_field("doing")!="friend","Owner care takes priority");
    model.deadline_ms=old_deadline;
    cat_set_volume(friend_volume);
    model.view.focus_state=focus_before;
    for (int i = 0; i < first_shelf; ++i) drag(260, 60, 120);
    tap(160, 211);
    for (int wait = 0; wait < 20 && !has_text(lv_screen_active(), "App Finder"); ++wait) step(40);
    expect_text("App Finder");
    ui_check_launch(1);
    for (int i = 0; i <= first_shelf; ++i) drag(260, 60, 120);
    expect(home_launcher_page() == first_shelf + 1, "The second shelf");
    expect_text("Stopwatch");
    save_png(directory / "scenic-shelf-2.png");
    drag(260, 60, 120);
    drag(260, 60, 120);
    expect(home_launcher_page() == first_shelf + 3, "The last shelf");
    expect_text("Resource Monitor");
    save_png(directory / "scenic-shelf-4.png");
    drag(260, 60, 120);
    expect(home_launcher_page() == first_shelf + 3, "Nothing lies after the last shelf");
    move_finger(250, 120, 2);
    for (int n = 1; n <= 6; ++n) move_finger(250 - n * 20, 120);
    save_png(directory / "scenic-swipe-end.png");
    lift_finger(130, 120);
    for (int n = 0; n < 30; ++n) step(20);
    drag(60, 260, 120);
    expect(home_launcher_page() == first_shelf + 2, "And back");
    // Half way between two pages both are on screen, and the icons at the top stay where they are.
    move_finger(250, 120, 2);
    for (int n = 1; n <= 4; ++n) move_finger(250 - n * 20, 120);
    save_png(directory / "scenic-swipe.png");
    for (int n = 3; n >= 0; --n) move_finger(250 - n * 20, 120);
    lift_finger(250, 120);
    for (int n = 0; n < 30; ++n) step(20);
    expect(home_launcher_page() == first_shelf + 2, "A stroke taken back leaves the page");
    while (home_launcher_page()) drag(60, 260, 120);

    // The cat is smaller than a fingertip: a tap a little beside it or over its head is still the cat's,
    // and so is a finger that rests on it, which is not a question about Home.
    at_time(15, 0);
    for (int side = -1; side <= 1; ++side) {
        expect(cat_do("swish"), "The cat sits and swishes its tail");
        int cx = cat_number("x"), cy = cat_number("y");
        if (side) tap(cx + side * 42, cy - 20);
        else tap(cx, cy - 60);
        auto reaction = cat_field("doing");
        expect(reaction == "petted" || reaction == "pounce" || reaction == "wave" ||
               reaction == "roll" || reaction == "stretch", "A tap near the cat gets a reaction");
        cat_ticks(40);
    }
    expect(cat_do("swish"), "The cat swishes again");
    tap(cat_number("x") - 60, cat_number("y") - 20);
    expect(cat_field("doing") == "swish", "A tap well away from the cat is not the cat's");
    hold_finger(cat_number("x") + 20, cat_number("y") - 24, 800);
    expect(cat_field("doing") == "chin", "Holding the cat gives a chin rub");
    save_png(directory / "scenic-chin.png");
    cat_until_idle(directory, "chin", 0);
    int start_x = cat_number("x"), start_y = cat_number("y") - 20;
    move_finger(start_x, start_y, 2);
    for (int i = 1; i <= 5; ++i) move_finger(start_x-i*6, start_y-i*2);
    lift_finger(start_x-30, start_y-10);
    cat_ticks(1);
    expect(cat_field("doing") == "stroke" && home_launcher_page()==0, "A short stroke pets without changing page");
    save_png(directory / "scenic-stroke.png");
    cat_until_idle(directory, "stroke", 0);
    drag(cat_number("x"), 42, cat_number("y") - 20);
    expect(home_launcher_page() == 1, "A full swipe starting on the cat still changes page");
    drag(60,260,120);
    expect(home_launcher_page() == 0, "Return from pet swipe");
    const struct { const char *name; int frame; } play[] = {
        {"butterfly",13},{"star",16},{"knead",9},{"box",19},{"leaf",25}
    };
    for (const auto &a : play) {
        expect(cat_do(a.name), a.name);
        cat_ticks(a.frame);
        expect(cat_field("doing") == a.name, a.name);
        save_png(directory / (std::string("scenic-") + a.name + ".png"));
        cat_until_idle(directory,a.name,0);
        expect(home_launcher_page() == 0 && cat_field("shown") == "1", "Play finishes back on Home");
    }
    expect(home_launcher_scenic() && !has_text(lv_screen_active(), "Home style"), "A finger resting on the cat is not a question about Home");
    cat_ticks(40);

    // A finger held on the sun, or near it, sends the cat up to it, seen from behind: up, paw over paw,
    // down again with its claws in the disc, and the marks stay a while.
    expect(home_scene_light(&x, &y, &radius), "The afternoon sun is within reach");
    hold_finger(x + radius + 60 < width ? x + radius + 60 : x - radius - 60, y, 800);
    expect_text("Home style");
    tap(160, 215);
    expect(home_launcher_scenic() && cat_field("doing") != "sky", "A finger held well away from the sun asks about Home");
    hold_finger(x + radius + 20, y - 8, 800);
    expect(home_launcher_scenic() && !has_text(lv_screen_active(), "Home style"), "A finger held on the sun is not a question about Home");
    expect(cat_field("doing") == "sky", "The cat goes for the sun it was shown");
    bool marked = false;
    for (int n = 0; n < 200 && cat_field("doing") == "sky"; ++n) {
        step(125);
        lv_refr_now(nullptr);
        if (!marked && pixels[static_cast<size_t>(y - 5) * width + x - 3] == ink565(0x162E94)) {
            marked = true;
            save_png(directory / "scenic-cat-slide.png");
            cat_ticks(8);
            save_png(directory / "scenic-cat-hang.png");
        }
    }
    expect(marked, "Its claws left marks on the sun");
    expect(cat_field("doing") != "sky", "And it is down again");
    cat_ticks(48);
    lv_refr_now(nullptr);
    expect(pixels[static_cast<size_t>(y - 5) * width + x - 3] != ink565(0x162E94), "The marks are gone in a few seconds");
    // The moon: only its lit part takes a mark.
    at_time(20, 30);
    expect(home_scene_light(&x, &y, &radius), "The evening moon is within reach");
    // The screen is small enough that resting a thumb on the crescent
    // can move its centre by a whole moon. A short touch is still a tap.
    hold_finger(x, y, 180);
    expect(home_launcher_page() == 0 && cat_field("doing") != "sky", "A short touch cannot start a climb");
    for (int dx = 0; dx <= 60; dx += 15) move_finger(x - dx, y);
    lift_finger(x - 60, y);
    for (int i = 0; i < 24; ++i) step(20);
    expect(home_launcher_page() == 1 && cat_field("doing") != "sky", "A short quick flick can leave the moon");
    drag(55, 240, 120);
    drag(x, x - 150, y);
    expect(home_launcher_page() == 1 && cat_field("doing") != "sky", "A deliberate swipe from the moon opens Games");
    drag(55, 240, 120);
    expect(home_launcher_page() == 0, "Back to the moon");
    at_time(4, 15);
    expect(home_scene_light(&x, &y, &radius), "Early morning crescent");
    touch(x - 9, y + 4, true);
    for (int i = 0; i < 24; ++i) {
        step(20);
        touch(x - 9 + (i < 12 ? -2*i : 2*(i-12)), y + (i%3)*5, true);
#ifdef CONFIG_DAYLIGHT_EMODOT
        expect(ui_round_wallpaper().shift == 0, "Landscape stays fixed during a hold");
#endif
        expect(home_launcher_page() == 0,
               "A thumb wobbling on the moon must not move Home");
    }
    expect(cat_field("doing") == "sky", "Holding the crescent starts the climb before release");
    touch(x - 85, y, true);
    touch(x - 85, y, false);
    step(40);
    expect(home_launcher_page() == 0 && !on_screen("Home style"), "The climb owns the rest of the contact");
    expect(cat_field("doing") == "sky", "The cat goes for the moon it was shown");
    for (int n = 0; n < 300 && cat_field("doing") == "sky"; ++n) step(125);
    expect(cat_field("doing") != "sky", "And comes down from the moon");
    cat_ticks(48);
    // A long press outside the sun still opens Home style.
    at_time(6, 10);
    expect(home_scene_light(&x, &y, &radius), "Even the early sun is clear of the peaks");
    hold_finger(160, 114, 800);
    expect_text("Home style");
    tap(160, 215);
    expect(home_launcher_scenic(), "Back from the question");

    // A finger held on a page asks which Home; the cards have the same question on their last page.
    at_time(9, 41);
    hold_finger(160, 114, 800); // above the cat's reach, wherever it is
    expect_text("Home style");
    expect_text("Scenic");
    expect_text("Cards");
    save_png(directory / "home-style.png");
    tap(160, 157);
    expect(home_launcher_style() == HOME_CARDS && !home_launcher_scenic(), "Cards chosen");
    expect_text("Daylight");
    drag(260, 60, 120);
    expect(home_launcher_page()==1,"Cards also opens Games on the first swipe");
    lv_refr_now(nullptr);
    save_panel(directory/"game-cards.png");
    tap(34,100);
    expect(arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_PAUSE,"Cards reopens Bubble Pop");
#ifdef CONFIG_DAYLIGHT_EMODOT
    round_touch(120,316,true); step(60); round_touch(120,316,false); step(80);
#else
    tap(35,33);
#endif
    expect(home_launcher_page()==1 && arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_OFF,"Back to Games on Cards");
    drag(260,60,120);
    expect(home_launcher_page()==2,"Anti-stress follows Games on Cards");
    lv_refr_now(nullptr);
    save_panel(directory/"fidget-cards.png");
    tap(55,100);
    expect(arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_PLAY,"Strings opens from Cards");
#ifdef CONFIG_DAYLIGHT_EMODOT
    round_touch(180,345,true); step(50); round_touch(180,345,false); step(80);
#else
    tap(20,24);
#endif
    expect(home_launcher_page()==2 && arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_OFF,"Back to Anti-stress on Cards");
    drag(260,60,120);
    expect(home_launcher_page()==3,"Second Anti-stress page on Cards");
    lv_refr_now(nullptr);
    save_panel(directory/"fidget-cards-2.png");
    tap(44,99);
    int toy=-1;
    expect(arcade_inspect(&toy,nullptr,nullptr)==ARCADE_PLAY && toy==ARCADE_COUNT+FIDGET_ORIGINAL,
           "Spinner opens from Cards");
    // Crossing from page 2 back to Ring Maze must keep the source page for Back.
#ifdef CONFIG_DAYLIGHT_EMODOT
    round_touch(180,344,true); step(50); round_touch(231,337,true); step(50);
    round_touch(231,337,false); step(80);
#else
    tap(20,210);
#endif
    expect(arcade_inspect(&toy,nullptr,nullptr)==ARCADE_PLAY && toy==ARCADE_COUNT+FIDGET_ORIGINAL-1,
           "Switch across Anti-stress pages");
#ifdef CONFIG_DAYLIGHT_EMODOT
    round_touch(180,345,true); step(50); round_touch(180,345,false); step(80);
#else
    tap(20,24);
#endif
    expect(home_launcher_page()==3 && arcade_inspect(nullptr,nullptr,nullptr)==ARCADE_OFF,"Return to more toys");
    drag(260,60,120);
    expect(home_launcher_page()==4,"Original second Cards page follows Anti-stress");
    hold_finger(160,120,800);
    expect(home_launcher_editing() && home_launcher_page()==1,"Edit the saved second page");
    expect(home_launcher_back() && home_launcher_page()==4,"Cancel restores the visual position");
    drag(60,260,120);
    drag(60,260,120);
    drag(60,260,120);
    drag(60,260,120);
    expect(home_launcher_page()==0,"Back on Cards Home");
    drag(60, 260, 100); // round to the cards' last page
    expect_text("Edit Home");
    expect_text("Home style");
    save_png(directory / "home-last-page.png");
    tap(160, 127);
    expect_text("Scenic");
    tap(160, 221);
    expect_text("Edit Home");
    tap(160, 127);
    tap(160, 98);
    expect(home_launcher_style() == HOME_SCENIC && home_launcher_scenic() && home_launcher_page() == 0, "Scenic chosen again");
    expect_text("09:41");
    save_png(directory / "scenic-home.png");
    expect(visits_schedule_check(),"Automatic visits need a fresh buddy and alternate host");
    // Just linked without rebuilding Home. The sixth tile is initially hidden.
    visits_simulate_ready();
    cat_ticks(2);
    expect(visits_available(),"Live friend makes Invite available");
    cat_ticks(14);
    expect(!visits_available(),"A stale friend can no longer be invited");
    visits_simulate_ready();
    cat_ticks(2);
    save_panel(directory / "visits-invite.png");
    tap(284,210);
    cat_ticks(2);
    expect(visits_finding(),"Sixth dock tile invites the other cat");
    visits_simulate_prompt(true);
    cat_ticks(3);
    save_panel(directory / "visits-wait.png");
    tap(154,136);
    cat_ticks(2);
    expect(!visits_waiting() && !visits_active(),"Sender can cancel");
    visits_simulate_prompt(false);
    cat_ticks(2);
    save_panel(directory / "visits-ask.png");
    tap(85,136);
    expect(!visits_asking() && !visits_active(),"Decline keeps the cat at home");
    cat_ticks(2);
    visits_simulate_prompt(false);
    cat_ticks(2);
    tap(235,136);
    expect(!visits_asking() && !visits_active(),"Allow still needs a live handshake");
    visits_simulate(true,false);
    cat_ticks(5);
    expect(visits_active() && !visits_away(),"Host a visiting cat");
    save_panel(directory / "visits-yarn.png");
    tap(235,152);
    cat_ticks(2);
    expect(visits_cheer_age()<1300,"Tap a cat to cheer the pair");
    save_panel(directory / "visits-cheer.png");
    tap(82,155);
    expect(visits_care_state().guest,"Touching the left cat selects the visitor");
    tap(40,210);
    expect(visits_care_state().action[0]==CAT_FEED && visits_care_state().action[1]==-1,
           "Feed only the visitor");
    tap(238,155);
    tap(280,210);
    expect(visits_care_state().action[1]==CAT_NAP && visits_care_state().action[0]==CAT_FEED,
           "The resident sleeps while the visitor eats");
    cat_ticks(3);
    save_panel(directory / "visits-care.png");
    tap(82,155);
    for(int action: {CAT_PLAY,CAT_PET,CAT_BRUSH,CAT_NAP}) {
        tap(40+60*action,210);
        cat_ticks(2);
        expect(visits_care_state().action[0]==action && visits_care_state().action[1]==CAT_NAP,
               "Only the selected cat changes activity");
        save_panel(directory / ("visits-action-"+std::to_string(action)+".png"));
    }
    cat_ticks(26);
    tap(280,210);
    expect(visits_care_state().action[0]==-1 && visits_care_state().action[1]==CAT_NAP,
           "Wake only the visitor");
    visits_simulate_pile(); cat_ticks(4);
    expect(cat_number("guest_pile"),"Receive a visitor's pile");
    save_panel(directory/"visits-guest-pile.png");
    visits_simulate(false,false);
    cat_ticks(4);
    expect(cat_number("guest_pile"),"Guest pile stays with the host after departure");
    expect(cat_do("poop"),"The host can still leave a pile");
    cat_until_idle(directory,"host-pile",0);
    expect(cat_number("guest_pile") && cat_number("pile"),"Both piles coexist");
    save_panel(directory/"scenic-two-piles.png");
    tap(24,174); cat_ticks(3);
    expect(!cat_number("guest_pile") && cat_number("pile"),"Clean only the guest pile");
    tap(301,173); cat_ticks(2);
    expect(!cat_number("pile"),"Clean the host pile");
    tap(40,213);
    cat_ticks(8);
    step(80000);
    visits_simulate(true,true);
    cat_ticks(84);
    expect(visits_active() && visits_away() && !cat_number("pile"),"The guest does not leave a pile at home");
    cat_ticks(3);
    save_panel(directory / "visits-bell.png");
    tap(160,154);
    expect(!visits_active(),"Bell returns the visiting cat immediately");
    cat_ticks(6);
    step(28000);
    expect(!cat_number("pile"),"Returning home does not repeat a delivered pile");
    visits_simulate(true,false);
    cat_ticks(3);
    cat_rest(1);
    expect(!visits_active(),"Dimming ends the visit");
    cat_rest(0);
    visits_simulate(false,false);
    cat_ticks(2);
    home_launcher_cards_only(true);
    ui_check_launch(2);
    ui_check_launch(1);
    expect_text("Daylight");
    std::puts("Scenic Home: sun and moon through the day, lines, dock, shelves, page turns, the cat at the sun and the choice of style passed.");
}

void bluetooth_stop_fault(const std::filesystem::path &directory)
{
    wf_request_t disable = {};
    disable.type = WF_DISABLE;
    wf_submit(&disable);
    from_home(73);
    tap_label("Turn Bluetooth on");
    wait_label("Turn Bluetooth off");
    dl_ble_sim_fail_stop();
    tap_label("Turn Bluetooth off");
    expect_text("Restart required");
    expect_text("Restart Daylight to use Bluetooth again.");
    expect(!has_text(lv_screen_active(), "One moment..."), "Failed teardown leaves the waiting state");
    expect(dl_radio_owner() == DL_RADIO_BLE && dl_ble_glance() == DL_BLE_FAULT,
           "Failed teardown keeps the controller owned and records a fault");
    wf_request_t start = {};
    start.type = WF_ENABLE;
    wf_submit(&start);
    step(100);
    expect(dl_radio_owner() == DL_RADIO_BLE, "Wi-Fi cannot take a controller with unconfirmed shutdown");
    save_png(directory / "bluetooth-restart-required.png");
    std::puts("Bluetooth stop fault keeps the radio owned and shows restart recovery.");
}

void screenshots(const std::filesystem::path &directory)
{
    home_launcher_cards_only(true); // the journeys below were written for the cards
    char code[9];
    wf_phone_password(code, 17);
    expect(std::strcmp(code, "00000017") == 0, "Phone hotspot password must retain all eight digits");
    wf_phone_password(code, 99999999);
    expect(std::strcmp(code, "99999999") == 0, "Eight-digit hotspot password upper bound");
    std::filesystem::create_directories(directory);
    setup(9 * 3600 + 41 * 60);
    expect_text("Daylight");
    check_power_readings();
    save_png(directory / "home.png");
    test_home_animation();
    launcher_workflows(directory);
    tap(76, 210);
    expect_text("Start session");
    tap(60, 155);
    expect(model.view.focus_preset == 5, "5-minute preset");
    tap(160, 155);
    tap(115, 207);
    expect(model.view.focus_state == FOCUS_RUNNING, "Start from touchscreen");
    step(378000);
    save_png(directory / "focus.png");
    tap(115, 207);
    expect_text("Resume");
    tap(115, 207);
    expect_text("Pause");
    step(1500000);
    expect_text("SESSION COMPLETE");
    expect(model.view.session_count == 1, "Single completion");
    tap(270, 207);
    expect(model.view.focus_state == FOCUS_IDLE, "Reset focus");
    tap(27, 21);
    tap(160, 160);
    expect(model.view.focus_state == FOCUS_RUNNING && last_action == ACT_RECOMMENDED, "Suggested session tile");
    tap(27, 21);
    // Present two example entries to test navigation without touching the host microphone.
    model.view.has_memo = true;
    model.view.memo_index = 2;
    model.view.memo_count = 2;
    std::snprintf(model.view.memo_detail, sizeof(model.view.memo_detail), "Ready to record");
    tap(240, 210);
    expect_text("Note 2 of 2");
    expect(last_action == ACT_MEMO_REFRESH, "Entering notes refreshes storage");
    tap_label("Internal / 1 min >");
    expect(last_action == ACT_MEMO_STORAGE && model.view.memo_on_sd, "Choose SD storage for Voice Notes");
    expect_text("SD card / 30 min >");
    tap(86, 207);
    expect(last_action == ACT_MEMO_STORAGE, "Recording stays disabled until the SD card is mounted");
    tap_label("SD card / 30 min >");
    expect(!model.view.memo_on_sd, "Return to internal Voice Notes storage");
    save_png(directory / "notes.png");
    model.view.memo_index=1;
    step(40);tap_label("Latest");
    expect(last_action==ACT_MEMO_LATEST,"Jump directly from an older note to the latest");
    model.view.memo_index=2;step(40);
    tap(31, 159);
    expect(last_action == ACT_MEMO_PREV, "Previous note");
    tap(289, 159);
    expect(last_action == ACT_MEMO_NEXT, "Next note");
    tap(230, 207);
    expect(last_action == ACT_MEMO_PLAY, "Play selected note");
    tap_label("Delete");
    expect_text("Delete this note?");
    save_png(directory / "delete-confirmation.png");
    tap(90, 165);
    expect(last_action == ACT_MEMO_PLAY, "Cancel delete leaves selected note intact");
    tap_label("Delete");
    tap(226, 165);
    expect(last_action == ACT_MEMO_DELETE, "Explicitly confirmed delete dispatches");
    model.view.memo_state = MEMO_PLAYING;
    step(40);
    expect_text("Stop");
    tap(86,207);
    expect(last_action == ACT_MEMO_STOP, "Playback stops from the left half of the expanded control");
    tap(230,207);
    expect(last_action == ACT_MEMO_STOP, "Playback stops from its own button");
    model.view.memo_state = MEMO_IDLE;
    model.view.has_memo = false;
    model.view.memo_count = model.view.memo_index = 0;
    step(40);
    tap(230,207);
    tap(31,159);
    expect(last_action == ACT_MEMO_RECORD, "Empty recorder offers Record across the full action row");
    tap(86, 207);
    expect(last_action == ACT_MEMO_RECORD, "Record action");
    model.view.memo_state = MEMO_RECORDING;
    model.view.memo_level = 76;
    model.view.memo_clipping = true;
    std::snprintf(model.view.memo_detail,sizeof(model.view.memo_detail),"%s 0:03 / 1:00",tr("Rec"));
    step(40);
    expect_text("Stop + save");
    expect_text("MICROPHONE CLIPPING");
    save_png(directory / "notes-recording.png");
    tap(230,207);
    expect(last_action == ACT_MEMO_STOP, "Recording stops from the right half of the expanded control");
    model.view.memo_state = MEMO_IDLE;
    model.view.memo_clipping = false;
    std::snprintf(model.view.memo_detail, sizeof(model.view.memo_detail), "%s", tr("Ready to record"));
    tap(27, 21);
    tap(160, 88);
    expect_text("Set time");
    save_png(directory / "clock.png");
    tap(200,90);
    tap(260,68); // Three is an invalid first hour digit.
    expect_text("--:--");
    tap(158,68); // 2
    tap(52,114); // 4 is unavailable after 2.
    expect_text("2-:--");
    tap(260,68); // 3
    tap(158,114); // 5
    tap(260,163); // 9
    expect_text("23:59");
    save_png(directory / "time-keypad.png");
    press_system_key();
    tap_label("Switch app");
    tap_label("Recent");
    save_png(directory / "recent.png");
    tap_label("Clock");
    expect_text("23:59");
    expect(!has_text(lv_screen_active(), "Switch app"), "Reselecting current recent app resumes the keypad");
    press_system_key();
    tap(205,124);
    tap(26,20);
    expect_text("23:59");
    tap(260,209);
    expect(model.view.edit_hour==23 && model.view.edit_minute==59,"Time keypad validates and applies four digits");
    tap(27,21);
    expect_text("Discard edits?");
    tap(84,160);
    expect_text("Save time");
    tap(27,21);
    tap(231,160);
    expect_text("Daylight");
    tap(160,88);
    int before_hold=model.view.edit_minute;
    move_finger(272,157,80);
    lift_finger(272,157);
    expect(model.view.edit_minute!=(before_hold+1)%60 && model.view.edit_minute!=before_hold,"Holding the minute stepper repeats");
    int previous = model.view.edit_hour;
    tap(120, 158);
    expect(model.view.edit_hour == (previous + 1) % 24, "Change clock hour");
    tap(160, 207);
    expect(model.view.hour == model.view.edit_hour, "Save clock");
    tap_label("Alarm");
    expect_text("Daily alarm");
    int original_alarm_minute=model.view.alarm_minute;
    tap(275, 142);
    tap_label("Every day");
    expect_text("Repeat alarm");
    save_png(directory / "alarm-schedule.png");
    tap_label("Weekdays");
    expect_text("Weekdays");
    expect_text("Revert edits");
    const int speaker_before = model.view.volume;
    tap_label("Sound 80%");
    expect_text("Alarm sound");
    expect(lv_obj_has_state(lv_obj_get_parent(wait_label("80%")), LV_STATE_CHECKED),
           "Alarm sound highlights its current volume");
    save_png(directory / "alarm-sound.png");
    tap_label("100%");
    expect(lv_obj_has_state(lv_obj_get_parent(wait_label("100%")), LV_STATE_CHECKED) &&
           !lv_obj_has_state(lv_obj_get_parent(wait_label("80%")), LV_STATE_CHECKED),
           "Selecting a new alarm volume updates the highlight");
    press_side_button();
    expect_text("Sound 100%");
    expect_text("Weekdays");
    expect_text("Revert edits");
    tap_label("Sound 100%");
    tap_label("Silent");
    tap_label("Back");
    expect_text("Sound off");
    expect(model.view.alarm_volume == 0 && model.view.volume == speaker_before &&
           model.view.edit_repeat == ALARM_WEEKDAYS && model.view.edit_minute == (original_alarm_minute + 1) % 60,
           "Silent saves only the alarm preference and preserves the time and weekday draft");
    tap_label("Sound off");
    expect(lv_obj_has_state(lv_obj_get_parent(wait_label("Silent")), LV_STATE_CHECKED),
           "Reopening alarm sound keeps Silent selected");
    tap_label("100%");
    tap_label("Back");
    expect_text("Sound 100%");
    save_png(directory / "alarm-weekdays.png");
    tap(241, 216);
    expect(model.view.edit_minute == original_alarm_minute && model.view.edit_repeat == ALARM_EVERY_DAY,
           "Revert keeps the stored alarm time and repeat pattern");
    tap(275, 142);
    tap(85, 216);
    expect_text("Alarm set");
    expect(model.view.alarm_minute == 1, "Save alarm time");
    tap(246, 216);
    expect(!model.view.alarm_enabled, "Disable daily alarm");
    tap_label("Turn on");
    expect(model.view.alarm_enabled && model.view.alarm_minute == 1, "Enable the saved daily alarm");
    save_png(directory / "alarm.png");
    int32_t seconds_to_alarm = model.view.alarm_hour * 3600 + model.view.alarm_minute * 60 -
        static_cast<int32_t>(local_epoch() % 86400);
    if (seconds_to_alarm <= 0) seconds_to_alarm += 86400;
    step(static_cast<uint32_t>(seconds_to_alarm) * 1000);
    expect_text("Dismiss alarm");
    save_png(directory / "alarm-ringing.png");
    tap(160, 177);
    expect(last_action == ACT_ALARM_DISMISS && !model.view.alarm_ringing, "Dismiss ringing alarm");
    step(1000);
    expect(!has_text(lv_layer_top(), "Dismiss alarm"), "Alarm overlay removed");
    tap_label("Clock");
    expect_text("Set time");
    tap(27, 21);
    open_settings();
    expect_text("Display and power");expect_text("Personalization");expect_text("Device");
    expect_text("Auto dim");
    {
        lang_t was = lang(), other = was == LANG_RUSSIAN ? LANG_ENGLISH : LANG_RUSSIAN;
        expect_text("Language");
        expect_text("ENGLISH / РУССКИЙ");
        expect_text(was == LANG_RUSSIAN ? "RU" : "EN");
        tap_setting("Language");
        expect(lang() == was, "Opening the language picker keeps the current language");
        save_png(directory / "language-choice.png");
        tap(38,22);
        expect(lang() == was, "Back from the language picker keeps the current language");
        tap_setting("Language");
        tap(154, other == LANG_RUSSIAN ? 135 : 76);
        expect(lang() == other && settings_int("daylight", "lang_v1", -1) == other, "A tap on Language changes it and keeps it");
        expect(settings_int("dl_keys", "lang_v1", 0) == (other == LANG_RUSSIAN), "The keyboard's letters follow the language");
        lv_obj_t *title = find_label(lv_screen_active(), "Settings");
        expect(title && !std::strcmp(lv_label_get_text(title), other == LANG_RUSSIAN ? "Настройки" : "Settings"),
               "Settings is built again in the other language");
        expect_text(other == LANG_RUSSIAN ? "RU" : "EN");
        expect_text("ENGLISH / РУССКИЙ");
        expect_text("Auto dim");
        if (!russian_run) save_png(directory / "settings-russian.png");
        tap_setting("Language");
        tap(154, was == LANG_RUSSIAN ? 135 : 76);
        expect(lang() == was && settings_int("daylight", "lang_v1", -1) == was, "A second tap comes back");
        expect_text(was == LANG_RUSSIAN ? "RU" : "EN");
        // The rest of the suite types in Latin letters whatever the language.
        keyboard_letters(false);
    }
    int initial_brightness = model.view.brightness;
    tap_setting("Brightness");tap_label("20%");
    expect(model.view.brightness==20,"Brightness preset applies immediately");
    tap_setting("Brightness");tap_label("100%");
    expect(model.view.brightness==100,"Full brightness preset");
    model.view.brightness=initial_brightness;step(40);
    tap_setting("-");
    expect(model.view.brightness == initial_brightness - 10, "Brightness down");
    tap_setting("+");
    expect(model.view.brightness == initial_brightness, "Brightness up");
    lv_point_t toggle;
    int before_scroll = show_setting("Auto dim", toggle);
    auto *settings_pane = settings_list(wait_label("Auto dim"));
    auto *heading = wait_label("Settings");
    lv_area_t header_before, header_after;lv_obj_get_coords(heading, &header_before);
    settings_drag(toggle.x, toggle.y, std::max<int>(52, toggle.y - 80));
    lv_obj_get_coords(heading, &header_after);
    expect(lv_obj_get_scroll_y(settings_pane) > before_scroll + 20 && model.view.auto_dim &&
           header_before.y1 == header_after.y1, "A drag on Auto dim scrolls the list under the fixed heading and keeps its setting");
    tap_setting("Auto dim");
    expect(!model.view.auto_dim && setting_says("Auto dim", false), "Dim toggle off");
    tap_setting("Auto dim");
    save_png(directory / "settings.png");
    // Stay awake: off until asked for, and only a matter of outside power.
    expect_text("Stay awake");expect_text("WHILE USB IS CONNECTED");
    expect(!model.view.plugged_awake, "Stay awake starts off");
    tap_setting("Stay awake");
    expect(model.view.plugged_awake && model.view.auto_dim && setting_says("Stay awake", true), "Stay awake toggle on");
    save_png(directory / "settings-awake.png");
    expect(standby_want(standby_dims(true, true, true), 600000, false, false) == SCREEN_LIT, "Plugged in and asked to, the display stays lit");
    expect(standby_want(standby_dims(true, true, false), 600000, false, false) == SCREEN_OFF, "On battery it still turns off");
    expect(standby_want(standby_dims(true, false, true), 61000, false, false) == SCREEN_DIM, "Without the setting it dims when plugged in");
    expect(standby_want(standby_dims(false, false, false), 600000, false, false) == SCREEN_LIT, "Auto dim off keeps it lit anywhere");
    tap_setting("Stay awake");
    expect(!model.view.plugged_awake, "Stay awake toggle off");
#ifdef CONFIG_DAYLIGHT_EMODOT
    tap_setting("Touch shortcuts");
    expect_text("Hold Home and speak");
    save_png(directory / "shortcuts.png");
    tap(27,21);
    tap_setting("Update");
    expect_text("Check");
    expect_text("Installed");
    save_png(directory / "settings-emodot.png");
#else
    tap_setting("Standby");
    expect_text("Desk standby");
    tap_label("Desk standby");
    expect(model.view.desk_standby, "Desk standby is opt-in");
    save_png(directory / "standby.png");
    tap_label("Sleep until alarm");
    expect_text("Sleep until alarm?");
    save_png(directory / "standby-confirm.png");
    tap(90, 167);
    expect(last_action != ACT_SLEEP_UNTIL_ALARM, "Cancel keeps the device awake");
    tap_label("Desk standby");
    expect(!model.view.desk_standby, "Desk standby can be turned off");
#endif
    tap(27, 21);
    expect_text("Settings");
    tap(27, 21);
    expect_text("Daylight");
    test_controls(directory);
    test_switcher(directory);
    char core_report[224];
    expect(ui_check_core(core_report,sizeof(core_report)),core_report);
    std::puts(core_report);
    step(40);
    all_programs(directory);
    test_voice_shortcuts(directory);
    test_storage_navigation(directory);
    test_document_tools(directory);
    test_keyboard(directory);
    test_status_icons(directory);
    test_in_place();
    test_gestures(directory);
    test_resume();
    test_notices(directory);
    test_letters(directory);
    test_lock(directory);
    test_cat(directory);
#ifndef CONFIG_DAYLIGHT_EMODOT
    test_update(directory);
#endif
    inspect_editors(directory);
    utility_workflows();
    everyday_network_workflows(directory);
    bluetooth_workflow(directory);
    test_media_browsers(directory);
    test_everyday_files_media();
    test_side_button();
    test_browser(directory);
    test_scenic_home(directory);
#ifdef CONFIG_DAYLIGHT_EMODOT
    // Advancing through a full day of checks also advances the cat's daily needs.
    test_update(directory);
#endif
    bluetooth_stop_fault(directory);
    std::puts("Touch navigation, quick controls, app reordering, power states, day/night motion and idle checks passed.");
    audit_write(directory);
}

void interact()
{
    if (SDL_Init(SDL_INIT_VIDEO) != 0) throw std::runtime_error(SDL_GetError());
#ifdef CONFIG_DAYLIGHT_EMODOT
    auto panel_touch = round_touch;
#else
    auto panel_touch = touch;
#endif
    SDL_AudioSpec format{};
    format.freq=22050;
    format.format=AUDIO_S16SYS;
    format.channels=1;
    format.samples=512;
    format.callback=[](void *, Uint8 *data, int bytes) {
        static bool playing=false;
        std::memset(data,0,bytes);
        if (!playing && !fidget_pending()) return;
        size_t count=bytes/sizeof(int16_t);
        playing=fidget_pcm(reinterpret_cast<int16_t *>(data),count,!playing,0)==count;
    };
    auto audio=SDL_InitSubSystem(SDL_INIT_AUDIO)==0 ? SDL_OpenAudioDevice(nullptr,0,&format,nullptr,0) : 0;
    if (audio) SDL_PauseAudioDevice(audio,0);
    auto *window = SDL_CreateWindow(window_title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                    panel_width * scale, panel_height * scale, 0);
    if (!window) throw std::runtime_error(SDL_GetError());
    auto *renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) throw std::runtime_error(SDL_GetError());
    auto *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565,
                                      SDL_TEXTUREACCESS_STREAMING, panel_width, panel_height);
    if (!texture) throw std::runtime_error(SDL_GetError());
    std::time_t time = std::time(nullptr);
    const std::tm *local = std::localtime(&time);
    setup(local->tm_hour * 3600 + local->tm_min * 60 + local->tm_sec);

    auto then = std::chrono::steady_clock::now();
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT || (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE)) {
                running = false;
            } else if (event.type == SDL_KEYDOWN && !event.key.repeat && event.key.keysym.sym == SDLK_p) {
                ui_system_button();
            } else if ((event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) &&
                       event.button.button == SDL_BUTTON_LEFT) {
                panel_touch(event.button.x / scale, event.button.y / scale, event.type == SDL_MOUSEBUTTONDOWN);
            } else if (event.type == SDL_MOUSEMOTION && pressed) {
                panel_touch(event.motion.x / scale, event.motion.y / scale, true);
            } else if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_EXPOSED) {
                dirty = true;
            }
        }
        auto current = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(current - then);
        then += elapsed;
        step(static_cast<uint32_t>(elapsed.count()));
        if (dirty) {
            SDL_UpdateTexture(texture, nullptr, panel_pixels(), panel_width * sizeof(uint16_t));
            SDL_RenderCopy(renderer, texture, nullptr, nullptr);
            SDL_RenderPresent(renderer);
            dirty = false;
        }
        SDL_Delay(12);
    }
    if (audio) SDL_CloseAudioDevice(audio);
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
}
} // namespace

int main(int argc, char **argv)
{
    try {
        if (argc == 1) interact();
        else if (argc == 3 && std::strcmp(argv[1], "--screenshots") == 0) screenshots(argv[2]);
        else if (argc == 5 && std::strcmp(argv[1], "--screenshots") == 0 && std::strcmp(argv[3], "--lang") == 0 && std::strcmp(argv[4], "ru") == 0) {
            russian_run = true;
            try { screenshots(argv[2]); } catch (...) { save_png(std::filesystem::path(argv[2]) / "failure.png"); audit_write(argv[2]); if (russian_run) { std::fprintf(stderr, "  the screen says:\n"); dump_labels(lv_screen_active()); dump_labels(lv_layer_top()); } throw; }
        }
        else if (argc == 4 && std::strcmp(argv[1], "--open") == 0) {
            // Opens one app over and over, for a profiler: daylight-sim --open ID TIMES
            setup(7 * 3600 + 60);
            auto started = std::chrono::steady_clock::now();
            int times = std::atoi(argv[3]);
            for (int i = 0; i < times; ++i) {
                ui_check_launch(static_cast<unsigned>(std::atoi(argv[2])));
                ui_check_launch(1);
            }
            auto spent = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started);
            std::printf("%d opens, %.1f us each\n", times, times ? spent.count() / double(times) : 0.0);
        }
        else throw std::runtime_error("Usage: daylight-sim [--screenshots DIR [--lang ru] | --open ID TIMES]");
    } catch (const std::exception &error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
