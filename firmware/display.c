#include "display.h"
#include "avatar.h"
#include "oled_fb.h"
#include "oled.h"

/* Four 16 px row slots; split-mode readings use 12 px glyphs centred in the
 * slot (y = 16*line + 2) across the right column x=64..127. Labels are two
 * 12 px CJK glyphs, values are right-aligned so every number lines up. */
enum { LINES = 4, TEXT_COLS = 16, SPLIT_TEXT_X = 64, SPLIT_TEXT_W = FB_WIDTH - SPLIT_TEXT_X,
       SPLIT_GLYPH_Y = 2 };

/* Keep both pagesets in static storage, not on the monitor task stack.
 * g_fb is the published image plus pending invalidations; g_frame is scratch. */
static oled_fb_t g_fb;
static oled_fb_t g_frame;
static avatar_t g_avatar;
static display_mode_t g_mode;
static char g_lines[LINES][TEXT_COLS + 1];
static char g_values[LINES][TEXT_COLS + 1];

void display_init(uint32_t now_ms)
{
    fb_clear(&g_fb);
    fb_mark_all_dirty(&g_fb);
    g_mode = DISPLAY_MODE_SPLIT;
    avatar_init(&g_avatar, now_ms);
    for (int i = 0; i < LINES; ++i) {
        g_lines[i][0] = '\0';
        g_values[i][0] = '\0';
    }
}

void display_set_mode(display_mode_t m, uint32_t now_ms)
{
    (void)now_ms;
    if ((m == DISPLAY_MODE_TEXT || m == DISPLAY_MODE_SPLIT) && m != g_mode) {
        g_mode = m;
        fb_mark_all_dirty(&g_fb);
    }
}

void display_set_lock_state(int lock_state, uint32_t now_ms)
{
    if (lock_state >= AVATAR_ARMED && lock_state <= AVATAR_UNLOCKED) {
        avatar_set_state(&g_avatar, (avatar_state_t)lock_state, now_ms);
    }
}

/* Copy into a fixed cell, reporting whether any byte changed. */
static int store_cell(char *out, const char *text)
{
    int n = 0, changed = 0;
    while (n < TEXT_COLS && text[n]) {
        changed |= out[n] != text[n];
        out[n] = text[n];
        ++n;
    }
    changed |= out[n] != '\0';
    out[n] = '\0';
    return changed;
}

static void mark_line_dirty(int line)
{
    fb_mark_page_dirty(&g_fb, 2 * line);
    fb_mark_page_dirty(&g_fb, 2 * line + 1);
}

void display_set_text_line(int line, const char *text)
{
    if ((unsigned)line >= LINES || !text) {
        return;
    }
    int changed = store_cell(g_lines[line], text);
    changed |= store_cell(g_values[line], "");
    if (changed) {
        mark_line_dirty(line);
    }
}

void display_set_metric(int line, const char *label, const char *value)
{
    if ((unsigned)line >= LINES || !label) {
        return;
    }
    int changed = store_cell(g_lines[line], label);
    changed |= store_cell(g_values[line], value ? value : "");
    if (changed) {
        mark_line_dirty(line);
    }
}

void display_post_event(avatar_event_t ev, uint32_t now_ms, uint32_t duration_ms)
{
    /* A decorative update cannot dismiss an active error or queue behind an alarm. */
    int decoration = ev != AVATAR_EV_ERROR && ev != AVATAR_EV_NONE;
    int error_active = g_avatar.event == AVATAR_EV_ERROR &&
                       (uint32_t)(now_ms - g_avatar.event_until_ms) > INT32_MAX;
    if (decoration && (g_avatar.state == AVATAR_ALARM || error_active)) {
        return;
    }
    avatar_post_event(&g_avatar, ev, now_ms, duration_ms);
}

static void compose_frame(void)
{
    int split = g_mode == DISPLAY_MODE_SPLIT;
    int x = split ? SPLIT_TEXT_X : 0;
    int w = split ? SPLIT_TEXT_W : FB_WIDTH;
    fb_clear(&g_frame);
    if (split) {
        avatar_render(&g_avatar, &g_frame, 0, 0, 64);
    }
    for (int i = 0; i < LINES; ++i) {
        int y = 16 * i + (split ? SPLIT_GLYPH_Y : 4);
        const char *value = g_values[i];
        fb_draw_text_cn(&g_frame, x, y, g_lines[i], w, 1);
        if (value[0]) {
            int vw = fb_text_width_cn(value);
            if (vw > w) {
                vw = w;
            }
            fb_draw_text_cn(&g_frame, x + w - vw, y, value, w, 1);
        }
    }
}

/* Rewrite one column window of a page through the vendor byte channel. The
 * column pointer commands are the same 0x10/0x00 encoding display_flush_page
 * has always used, only starting at `first` instead of column 0. */
static int flush_window(int page, int first, int last)
{
    OledWrByte((uint8_t)(0xb0 | page), 0);
    OledWrByte((uint8_t)(0x10 | ((first >> 4) & 0x0f)), 0);
    OledWrByte((uint8_t)(0x00 | (first & 0x0f)), 0);
    for (int x = first; x <= last; ++x) {
        OledWrByte(g_fb.px[page][x], 1);
    }
    fb_clear_dirty(&g_fb, page);
    return last - first + 1;
}

int display_flush_page(int page)
{
    if ((unsigned)page >= FB_PAGES) {
        return 0;
    }
    /* Full page from x=0. Do not use the vendor low-column helper (+1). */
    return flush_window(page, 0, FB_WIDTH - 1);
}

void display_tick(uint32_t now_ms)
{
    int full[FB_PAGES], first[FB_PAGES], last[FB_PAGES];
    avatar_tick(&g_avatar, now_ms);
    compose_frame();
    /* Compare the completed frame, not the intermediate clear/redraw writes.
     * Keep the changed column span per page so that a small edit (a blink,
     * a badge, one digit) rewrites only those columns. */
    for (int page = 0; page < FB_PAGES; ++page) {
        /* A pending invalidation (init, mode switch, line edit) means the
         * panel content for that page is unknown: resend it whole, as before. */
        full[page] = fb_page_is_dirty(&g_fb, page);
        first[page] = -1;
        last[page] = -1;
        for (int x = 0; x < FB_WIDTH; ++x) {
            if (g_frame.px[page][x] != g_fb.px[page][x]) {
                g_fb.px[page][x] = g_frame.px[page][x];
                if (first[page] < 0) {
                    first[page] = x;
                }
                last[page] = x;
            }
        }
    }
    /* Subpixel animation often leaves the bitmap unchanged. Only the final
     * diff plus explicit invalidations may produce panel traffic. */
    for (int page = 0; page < FB_PAGES; ++page) {
        if (full[page]) {
            display_flush_page(page);
        } else if (first[page] >= 0) {
            flush_window(page, first[page], last[page]);
        }
    }
}

int display_dirty_pages(void)
{
    int count = 0;
    for (int page = 0; page < FB_PAGES; ++page) {
        count += fb_page_is_dirty(&g_fb, page);
    }
    return count;
}

void display_get_fb(const oled_fb_t **out)
{
    if (out) {
        *out = &g_fb;
    }
}
