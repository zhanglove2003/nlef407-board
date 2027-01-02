#include "display.h"
#include "avatar.h"
#include "oled_fb.h"
#include "oled.h"

enum { LINES = 4, TEXT_COLS = 16, SPLIT_COLS = 10 };

/* Keep both pagesets in static storage, not on the monitor task stack.
 * g_fb is the published image plus pending invalidations; g_frame is scratch. */
static oled_fb_t g_fb;
static oled_fb_t g_frame;
static avatar_t g_avatar;
static display_mode_t g_mode;
static char g_lines[LINES][TEXT_COLS + 1];

void display_init(uint32_t now_ms)
{
    fb_clear(&g_fb);
    fb_mark_all_dirty(&g_fb);
    g_mode = DISPLAY_MODE_SPLIT;
    avatar_init(&g_avatar, now_ms);
    for (int i = 0; i < LINES; ++i) {
        g_lines[i][0] = '\0';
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

void display_set_text_line(int line, const char *text)
{
    if ((unsigned)line >= LINES || !text) {
        return;
    }
    char *out = g_lines[line];
    int n = 0, changed = 0;
    while (n < TEXT_COLS && text[n]) {
        changed |= out[n] != text[n];
        out[n] = text[n];
        ++n;
    }
    changed |= out[n] != '\0';
    out[n] = '\0';
    if (changed) {
        fb_mark_page_dirty(&g_fb, 2 * line);
        fb_mark_page_dirty(&g_fb, 2 * line + 1);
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

static const char *line_text(int line)
{
    if (line == 0) {
        if (g_avatar.state == AVATAR_ALARM) {
            return "ALARM!";
        }
        if (g_avatar.event == AVATAR_EV_ERROR) {
            return "ERROR!";
        }
    }
    return g_lines[line];
}

static void compose_frame(void)
{
    int split = g_mode == DISPLAY_MODE_SPLIT;
    fb_clear(&g_frame);
    if (split) {
        avatar_render(&g_avatar, &g_frame, 0, 0, 64);
    }
    for (int i = 0; i < LINES; ++i) {
        const char *text = line_text(i);
        char short_line[SPLIT_COLS + 1];
        if (split) {
            int n = 0;
            while (n < SPLIT_COLS && text[n]) {
                short_line[n] = text[n];
                ++n;
            }
            short_line[n] = '\0';
            text = short_line;
        }
        fb_draw_text(&g_frame, split ? 66 : 0, 4 + 16 * i, text, 1, 1);
    }
}

int display_flush_page(int page)
{
    if ((unsigned)page >= FB_PAGES) {
        return 0;
    }
    /* Full page from x=0. Do not use the vendor low-column helper (+1). */
    OledWrByte((uint8_t)(0xb0 | page), 0);
    OledWrByte(0x10, 0);
    OledWrByte(0x00, 0);
    for (int x = 0; x < FB_WIDTH; ++x) {
        OledWrByte(g_fb.px[page][x], 1);
    }
    fb_clear_dirty(&g_fb, page);
    return FB_WIDTH;
}

void display_tick(uint32_t now_ms)
{
    avatar_tick(&g_avatar, now_ms);
    compose_frame();
    /* Compare the completed frame, not the intermediate clear/redraw writes. */
    for (int page = 0; page < FB_PAGES; ++page) {
        int changed = 0;
        for (int x = 0; x < FB_WIDTH; ++x) {
            if (g_frame.px[page][x] != g_fb.px[page][x]) {
                g_fb.px[page][x] = g_frame.px[page][x];
                changed = 1;
            }
        }
        if (changed) {
            fb_mark_page_dirty(&g_fb, page);
        }
    }
    /* Subpixel animation often leaves the bitmap unchanged. Only the final
     * diff plus explicit invalidations may produce panel traffic. */
    if (!g_fb.dirty) {
        return;
    }
    for (int page = 0; page < FB_PAGES; ++page) {
        if (fb_page_is_dirty(&g_fb, page)) {
            display_flush_page(page);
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
