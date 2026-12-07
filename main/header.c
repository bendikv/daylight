#include "header.h"
#include "app_icons.h"
#include "kit.h"
#include "status_icons.h"

enum { EDGE = 312, GAP = 6, TITLE_AT = 52, ACTION_TALL = 37, CLOCK_WIDE = 30 };

static int wide(const char *text, const lv_font_t *font)
{
    lv_point_t size;
    lv_text_get_size(&size, text, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

/* How much room the title has to spare with the status icons status_wide
   wide: negative when it would have to end in dots. */
static int title_slack(const header_t *header, int status_wide)
{
    int right = EDGE - (header->app ? 16 + GAP + 2 : 0) - (header->clock ? CLOCK_WIDE + GAP : 0) - status_wide - GAP;
    int count = 0, small = 0;
    for (int i = 0; i < 2; ++i) {
        const char *text = header->action[i].text;
        if (!text) continue;
        int w = wide(text, KIT_SMALL) + 12;
        small += (w < 42 ? 42 : w) + (count++ ? 4 : 0);
    }
    if (count) right -= small + GAP; /* the actions at their narrowest */
    return right - TITLE_AT - wide(header->title, KIT_TITLE);
}

header_parts_t header_create(lv_obj_t *parent, const header_t *header)
{
    header_parts_t parts = {0};
    /* The plug's place is given up before a title is cut short. */
    bool narrow = title_slack(header, STATUS_ICONS_WIDE) < 0;
    parts.back = kit_button(parent, 7, 1, 42, 40, "<", KIT_INK, KIT_PAPER, header->back, header->back_user);

    /* From the right edge inwards: icon, time, status. */
    int right = EDGE;
    if (header->app) {
        right -= 16;
        app_icon_create(parent, header->app, right, 12, 1);
        right -= GAP + 2;
    }
    if (header->clock) {
        right -= CLOCK_WIDE;
        parts.clock = kit_label(parent, right, 17, "", KIT_SMALL, KIT_MUTED);
        lv_obj_set_width(parts.clock, CLOCK_WIDE);
        lv_obj_set_style_text_align(parts.clock, LV_TEXT_ALIGN_RIGHT, 0);
        right -= GAP;
    }
    right -= narrow ? STATUS_ICONS_NARROW : STATUS_ICONS_WIDE;
    parts.status = status_icons_create(parent, right, 13, !narrow);
    right -= GAP;

    /* Actions sit against the status icons. In the body font when the title
       leaves room, otherwise in the small one, never narrower than a finger. */
    int count = 0, widths[2] = {0, 0};
    for (int i = 0; i < 2; ++i) count += header->action[i].text != NULL;
    int title_wide = wide(header->title, KIT_TITLE), room = right - (TITLE_AT + title_wide + GAP);
    for (int pass = 0; pass < 2 && count; ++pass) {
        int total = (count - 1) * 4;
        for (int i = 0; i < 2; ++i) {
            const char *text = header->action[i].text;
            if (!text) continue;
            int w = pass == 0 ? wide(text, KIT_BODY) + 14 : wide(text, KIT_SMALL) + 12;
            widths[i] = w < 42 ? 42 : w;
            total += widths[i];
        }
        if (total <= room || pass == 1) {
            int x = right - total;
            right = x - GAP;
            for (int i = 0; i < 2; ++i) {
                const header_action_t *action = &header->action[i];
                if (!action->text) continue;
                parts.action[i] = kit_button(parent, x, 2, widths[i], ACTION_TALL, action->text, action->fill,
                                             action->ink, action->tapped, action->user);
                x += widths[i] + 4;
            }
            break;
        }
    }
    parts.title = kit_fitted(parent, TITLE_AT, 9, right - TITLE_AT, header->title, KIT_TITLE, KIT_PAPER);
    return parts;
}
