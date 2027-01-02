/* Run from firmware/:
 * gcc -std=c99 -Wall -Wextra -Werror -O2 -I. -Iinclude -Istubs \
 *     host_test/test_display.c oled_fb.c avatar.c display.c -o test_display && ./test_display
 */
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "display.h"
#include "oled.h"

static int g_pass;
static int g_fail;

static void check_int(const char *name, int got, int expected)
{
    if (got == expected) {
        ++g_pass;
        printf("  [PASS] %s\n", name);
    } else {
        ++g_fail;
        printf("  [FAIL] %s got=%d expected=%d\n", name, got, expected);
    }
}

typedef struct {
    uint8_t before[16];
    oled_fb_t fb;
    uint8_t after[16];
} guarded_t;

static void guard_init(guarded_t *g)
{
    memset(g, 0xa5, sizeof(*g));
    fb_clear(&g->fb);
}

static int guard_ok(const guarded_t *g)
{
    for (int i = 0; i < 16; ++i) {
        if (g->before[i] != 0xa5 || g->after[i] != 0xa5) {
            return 0;
        }
    }
    return 1;
}

static int lit(const oled_fb_t *f, int x, int y, int w, int h)
{
    int n = 0;
    for (int j = 0; j < h; ++j) {
        for (int i = 0; i < w; ++i) {
            n += fb_get_pixel(f, x + i, y + j);
        }
    }
    return n;
}

static void test_primitives(void)
{
    guarded_t g;
    oled_fb_t *f = &g.fb;
    puts("\n== Geometry and dirty pages ==");
    guard_init(&g);
    check_int("clear resets dirty mask", f->dirty, 0);
    fb_set_pixel(f, -1, 0, 1);
    fb_set_pixel(f, 0, -1, 1);
    fb_set_pixel(f, 128, 63, 1);
    fb_set_pixel(f, 127, 64, 1);
    fb_mark_page_dirty(f, -1);
    fb_mark_page_dirty(f, 8);
    check_int("outside writes ignored", f->dirty, 0);
    check_int("outside reads zero", fb_get_pixel(f, -1, 22) | fb_get_pixel(f, 128, 63), 0);
    fb_set_pixel(f, 127, 63, 3);
    check_int("bottom right maps to bit 7", f->px[7][127], 0x80);
    check_int("single pixel dirty mask", f->dirty, 0x80);
    fb_clear_dirty(f, 7);
    check_int("clear one dirty bit", fb_page_is_dirty(f, 7), 0);
    fb_set_pixel(f, 127, 63, 0);
    check_int("clearing a bit also invalidates", f->dirty, 0x80);
    fb_clear(f);
    fb_fill_rect(f, -3, 7, 6, 10, 1);
    check_int("clipped fill", lit(f, 0, 0, 128, 64), 30);
    check_int("fill spans three pages", f->dirty, 7);
    check_int("partial top page", f->px[0][2], 0x80);
    check_int("partial bottom page", f->px[2][2], 1);
    fb_fill_rect(f, -1, -3, INT_MAX, INT_MAX, 1);
    check_int("oversize fill clips to panel", lit(f, 0, 0, 128, 64), 8192);
    fb_fill_rect(f, 125, 1, INT_MAX, INT_MAX, 0);
    check_int("clearing preserves neighboring bits", f->px[0][125], 1);
    fb_clear(f);
    fb_fill_circle(f, 10, 10, -1, 1);
    fb_fill_round_rect(f, 0, 0, 11, 11, -1, 1);
    fb_fill_circle(f, 11, 11, 0, 1);
    check_int("negative and zero radii", lit(f, 0, 0, 128, 64), 1);
    fb_fill_circle(f, 0, 0, 3, 1);
    check_int("quarter disk", lit(f, 0, 0, 4, 4), 11);
    fb_fill_round_rect(f, 16, 6, 17, 11, 99, 1);
    check_int("round corner empty", fb_get_pixel(f, 16, 6), 0);
    check_int("round rectangle center", fb_get_pixel(f, 24, 11), 1);
    check_int("round rectangle right edge", fb_get_pixel(f, 32, 11), 1);
    check_int("round rectangle bounded", fb_get_pixel(f, 33, 11), 0);
    fb_clear(f);
    fb_line(f, 29, 51, 12, 2, 1);
    check_int("steep line both endpoints", fb_get_pixel(f, 29, 51) + fb_get_pixel(f, 12, 2), 2);
    check_int("one pixel per major step", lit(f, 0, 0, 128, 64), 50);
    fb_line(f, INT_MIN, 0, INT_MAX, 0, 1);
    check_int("clipped long line", lit(f, 0, 0, 128, 1), 128);
    fb_line(f, 0, 1, 0, 1, 1);
    check_int("point line", fb_get_pixel(f, 0, 1), 1);
    fb_clear(f);
    fb_arc(f, 30, 20, 8, 2, 0, 90, 1);
    check_int("arc begins on right", fb_get_pixel(f, 38, 20), 1);
    check_int("arc clockwise to bottom", fb_get_pixel(f, 30, 28), 1);
    check_int("arc no upper or western bits", lit(f, 0, 0, 30, 64) + lit(f, 30, 0, 98, 20), 0);
    check_int("band thickness", fb_get_pixel(f, 37, 20) && !fb_get_pixel(f, 36, 20), 1);
    fb_arc(f, 65, 20, 8, 1, 315, 45, 1);
    check_int("arc crosses zero", fb_get_pixel(f, 73, 20) && !fb_get_pixel(f, 65, 28), 1);
    fb_arc(f, 85, 20, 6, 2, 90, 360, 1);
    check_int("major arc includes top and left", fb_get_pixel(f, 85, 14) + fb_get_pixel(f, 79, 20), 2);
    fb_arc(f, 0, 0, 6, 1, 0, 360, 1);
    fb_arc(f, 127, 63, 10, 4, -180, 180, 1);
    fb_fill_round_rect(f, 123, 59, 17, 15, 5, 1);
    fb_fill_circle(f, -5, 61, 8, 1);
    fb_line(f, INT_MIN, INT_MIN, INT_MAX, INT_MAX, 0);
    fb_arc(f, INT_MIN, INT_MAX, INT_MAX, 1, INT_MIN, INT_MAX, 1);
    check_int("primitive sentinels", guard_ok(&g), 1);
}

static void test_blit(void)
{
    oled_fb_t src;
    guarded_t g;
    guard_init(&g);
    fb_clear(&src);
    fb_fill_rect(&src, 0, 0, 2, 4, 1);
    fb_fill_rect(&g.fb, 0, 0, 4, 4, 1);
    fb_blit(&g.fb, -1, 0, &src, 0, -1, 5, 5);
    check_int("clipped blit preserves alignment and copies zeros", lit(&g.fb, 0, 0, 4, 4), 7);
    fb_blit(&g.fb, 127, 63, &src, 0, 0, INT_MAX, INT_MAX);
    check_int("blit clips bottom right", fb_get_pixel(&g.fb, 127, 63), 1);
    fb_blit(&src, 1, 1, &src, 0, 0, 6, 6);
    check_int("overlapping self copy", lit(&src, 1, 1, 6, 6), 8);
    fb_blit(&g.fb, INT_MIN, 0, &src, 0, 0, INT_MAX, 1);
    check_int("blit sentinels", guard_ok(&g), 1);
}

static void test_font(void)
{
    const char sample[] = "AZ09.:%-_/+ !";
    oled_fb_t f;
    fb_clear(&f);
    fb_draw_text(&f, 0, 0, sample, 1, 1);
    printf("\n== 5x7 font: [%s] ==\n", sample);
    for (int y = 0; y < 7; ++y) {
        for (int x = 0; x < fb_text_width(sample, 1); ++x) {
            putchar(fb_get_pixel(&f, x, y) ? '#' : ' ');
        }
        putchar('\n');
    }
    check_int("space is blank", lit(&f, 11 * 6, 0, 5, 7), 0);
    check_int("A five columns", memcmp(f.px[0], (uint8_t[]){126, 17, 17, 17, 126}, 5), 0);
    check_int("0 five columns", memcmp(f.px[0] + 12, (uint8_t[]){62, 81, 73, 69, 62}, 5), 0);
    check_int("! one central column", memcmp(f.px[0] + 72, (uint8_t[]){0, 0, 95, 0, 0}, 5), 0);
    int ok = 1;
    for (int c = 0x21; c <= 0x7e; ++c) {
        fb_clear(&f);
        fb_draw_char(&f, 0, 0, (char)c, 1, 1);
        ok &= lit(&f, 0, 0, 5, 7) > 0 && lit(&f, 0, 7, 6, 1) == 0 && f.px[0][5] == 0;
    }
    check_int("94 non-space printable glyphs fit", ok, 1);
    fb_clear(&f);
    fb_draw_text(&f, 0, 0, " \x01\x7f\xff", 1, 1);
    check_int("nonprintables treated as spaces", f.dirty, 0);
    fb_draw_text(&f, 0, 2, "!!", 2, 1);
    check_int("scale two advances twelve pixels", f.px[1][4] == f.px[1][16] && f.px[1][4], 1);
    check_int("scaled width", fb_text_width("!!", 2), 22);
    check_int("scaled glyph marks both pages", f.dirty, 3);
    /* Mixed Chinese/ASCII line: one 12 px cell height for every glyph. */
    fb_clear(&f);
    check_int("two CJK glyphs advance 24 px", fb_draw_text_cn(&f, 0, 0, "温度", 64, 1), 24);
    check_int("CJK glyphs paint pixels", lit(&f, 0, 0, 24, 12) > 40, 1);
    check_int("mixed line width 24 + 6 + 6 + 2 + 6", fb_draw_text_cn(&f, 0, 0, "温度28.1", 64, 1), 44);
    int digit_rows = 0;
    for (int y = 0; y < 12; ++y) {
        digit_rows += lit(&f, 24, y, 20, 1) > 0;
    }
    check_int("12 px digits keep the baseline in an 8-row band", digit_rows >= 8, 1);
    check_int("whole glyph dropped instead of clipped",
              fb_draw_text_cn(&f, 0, 0, "温度28.1", 43, 1), 38);
    check_int("negative reading fits beside the label",
              fb_text_width_cn("温度-18.5"), 49);
}

static int avatar_in_bounds(const avatar_t *a, int x0, int y0, int size)
{
    guarded_t g;
    guard_init(&g);
    avatar_render(a, &g.fb, x0, y0, size);
    int count = 0;
    for (int y = 0; y < FB_HEIGHT; ++y) {
        for (int x = 0; x < FB_WIDTH; ++x) {
            if (fb_get_pixel(&g.fb, x, y)) {
                if (x < x0 || x >= x0 + size || y < y0 || y >= y0 + size) {
                    return 0;
                }
                ++count;
            }
        }
    }
    return count > 0 && guard_ok(&g);
}

static void test_avatar(void)
{
    avatar_t a;
    oled_fb_t first, second;
    puts("\n== Avatar ==");
    avatar_init(&a, 0);
    check_int("default armed", a.state, AVATAR_ARMED);
    for (int i = 1; i <= 20; ++i) {
        avatar_tick(&a, (uint32_t)i * 50);
    }
    fb_clear(&first);
    avatar_render(&a, &first, 0, 0, 64);
    for (int i = 21; i <= 24; ++i) {
        avatar_tick(&a, (uint32_t)i * 50);
    }
    fb_clear(&second);
    avatar_render(&a, &second, 0, 0, 64);
    check_int("armed idle holds still between blinks",
              memcmp(first.px, second.px, sizeof(first.px)), 0);
    avatar_tick(&a, a.next_blink_ms);
    check_int("blink closed", a.blink_q8, 256);
    avatar_tick(&a, 3100);
    check_int("blink opens", a.blink_q8, 0);
    avatar_post_event(&a, AVATAR_EV_NET_REPORT, 3100, 600);
    avatar_post_event(&a, AVATAR_EV_NET_REPORT, 3200, 600);
    check_int("duplicate event does not extend lifetime", a.event_until_ms, 3700);
    avatar_post_event(&a, AVATAR_EV_LOADING, 3200, 1000);
    check_int("new event replaces current", a.event, AVATAR_EV_LOADING);
    for (int i = 1; i <= 18; ++i) {
        avatar_tick(&a, 3200 + 50 * i);
    }
    check_int("eye movement converges in Q8", a.eye_dy_q8 <= -508 && a.eye_dy_q8 >= -512, 1);
    avatar_tick(&a, 4200);
    check_int("expiry at deadline", a.event, AVATAR_EV_NONE);
    avatar_set_state(&a, AVATAR_ALARM, 4200);
    avatar_tick(&a, 4250);
    check_int("alarm state", a.state, AVATAR_ALARM);
    check_int("exclamation first easing step", a.exclaim_q8, 64);
    check_int("alarm shake", a.shake_q8 != 0, 1);
    for (int i = 1; i <= 20; ++i) {
        avatar_tick(&a, 4250 + 50 * i);
    }
    check_int("exclamation converges", a.exclaim_q8, 256);
    avatar_set_state(&a, AVATAR_UNLOCKED, 5250);
    avatar_tick(&a, 5550); /* past the 300 ms entry squash */
    fb_clear(&first);
    avatar_render(&a, &first, 0, 0, 64);
    avatar_tick(&a, 5700);
    fb_clear(&second);
    avatar_render(&a, &second, 0, 0, 64);
    check_int("unlocked face holds still after entry squash",
              memcmp(first.px, second.px, sizeof(first.px)), 0);
    avatar_init(&a, UINT32_MAX - 39);
    avatar_post_event(&a, AVATAR_EV_MUSIC, UINT32_MAX - 39, 100);
    avatar_tick(&a, 10);
    check_int("clock rollover keeps active event", a.event, AVATAR_EV_MUSIC);
    check_int("rollover dt=50", a.eye_dy_q8, -128);
    avatar_tick(&a, 60);
    check_int("rollover expiry", a.event, AVATAR_EV_NONE);
    avatar_post_event(&a, AVATAR_EV_ERROR, 61, 300);
    avatar_set_state(&a, AVATAR_ALARM, 62);
    avatar_set_state(&a, AVATAR_ARMED, 63);
    check_int("brief alarm preserves unexpired error", a.event, AVATAR_EV_ERROR);
    int bounded = 1;
    for (int st = AVATAR_ARMED; st <= AVATAR_UNLOCKED; ++st) {
        avatar_set_state(&a, (avatar_state_t)st, 100);
        for (int ev = AVATAR_EV_NONE; ev <= AVATAR_EV_ERROR; ++ev) {
            uint32_t t = 100 + (unsigned)(st * 8 + ev) * 200;
            avatar_post_event(&a, (avatar_event_t)ev, t, 500);
            avatar_tick(&a, t);
            bounded &= avatar_in_bounds(&a, 27, 0, 64) && avatar_in_bounds(&a, 45, -13, 64);
            bounded &= avatar_in_bounds(&a, 0, 0, 128) && avatar_in_bounds(&a, -24, -43, 128);
        }
    }
    check_int("all poses and badges fit offset 64/128 viewports", bounded, 1);
}

/* The only vendor symbol the display owner needs. Record one whole tick. */
enum { PAGE_BYTES = FB_WIDTH + 3, WIRE_CAP = FB_PAGES * PAGE_BYTES };
static struct { uint8_t data, cmd; } g_wire[WIRE_CAP];
static int g_bytes;
static int g_page_writes;
static uint8_t g_panel[FB_PAGES][FB_WIDTH];

void OledWrByte(uint8_t dat, uint8_t cmd)
{
    if (g_bytes < WIRE_CAP) {
        g_wire[g_bytes].data = dat;
        g_wire[g_bytes].cmd = cmd;
    }
    if (cmd == 0 && (dat & 0xf0) == 0xb0) {
        ++g_page_writes;
    }
    ++g_bytes;
}

static const oled_fb_t *frame(void)
{
    const oled_fb_t *f = NULL;
    display_get_fb(&f);
    return f;
}

/* Decode commands, check every data byte and replay the resulting panel.
 * A transfer is three command bytes (page, column high nibble, column low
 * nibble) followed by a run of data bytes for consecutive columns -- whole
 * page or window, in any order. Return the exact page bit mask, or -1 for
 * any invalid/missing/incomplete transfer. */
static int wire_mask(void)
{
    const oled_fb_t *f = frame();
    if (g_bytes > WIRE_CAP) {
        return -1;
    }
    int mask = 0;
    int i = 0;
    while (i < g_bytes) {
        if (i + 3 >= g_bytes) {
            return -1;
        }
        int p = g_wire[i].data - 0xb0;
        if (g_wire[i].cmd != 0 || (unsigned)p >= FB_PAGES || (mask & (1 << p))) {
            return -1;
        }
        if (g_wire[i + 1].cmd != 0 || (g_wire[i + 1].data & 0xf0) != 0x10 ||
            g_wire[i + 2].cmd != 0 || (g_wire[i + 2].data & 0xf0) != 0x00) {
            return -1;
        }
        int col = ((g_wire[i + 1].data & 0x0f) << 4) | (g_wire[i + 2].data & 0x0f);
        if (col >= FB_WIDTH) {
            return -1;
        }
        mask |= 1 << p;
        i += 3;
        int n = 0;
        while (i < g_bytes && g_wire[i].cmd == 1) {
            if (col + n >= FB_WIDTH || g_wire[i].data != f->px[p][col + n]) {
                return -1;
            }
            g_panel[p][col + n] = g_wire[i].data;
            ++n;
            ++i;
        }
        if (n == 0) {
            return -1;
        }
    }
    return memcmp(g_panel, f->px, sizeof(g_panel)) == 0 ? mask : -1;
}

static int tick(uint32_t now)
{
    g_bytes = 0;
    g_page_writes = 0;
    display_tick(now);
    return wire_mask();
}

/* Compare the entire row including margins: stale tails and wrapping must fail. */
static int row_matches(int line, int split, const char *expected)
{
    oled_fb_t ref;
    int left = split ? 64 : 0;
    fb_clear(&ref);
    fb_draw_text_cn(&ref, split ? 64 : 0, split ? line * 16 + 2 : line * 16 + 4, expected,
                    split ? FB_WIDTH - 64 : FB_WIDTH, 1);
    for (int p = 2 * line; p < 2 * line + 2; ++p) {
        if (memcmp(&frame()->px[p][left], &ref.px[p][left], FB_WIDTH - left)) {
            return 0;
        }
    }
    return 1;
}

/* Metric row: CJK label on the left, reading flush to the right edge. */
static int metric_matches(int line, const char *label, const char *value)
{
    oled_fb_t ref;
    fb_clear(&ref);
    fb_draw_text_cn(&ref, 64, line * 16 + 2, label, FB_WIDTH - 64, 1);
    if (value[0]) {
        int right = FB_WIDTH - fb_text_width_cn(value);
        fb_draw_text_cn(&ref, right, line * 16 + 2, value, FB_WIDTH - 64, 1);
    }
    for (int p = 2 * line; p < 2 * line + 2; ++p) {
        if (memcmp(&frame()->px[p][64], &ref.px[p][64], FB_WIDTH - 64)) {
            return 0;
        }
    }
    return 1;
}

static void test_display(void)
{
    puts("\n== Composition and wire protocol ==");
    memset(g_panel, 0xa5, sizeof(g_panel));
    display_init(100);
    check_int("init all dirty", display_dirty_pages(), 8);
    display_set_text_line(0, "ABCDEFGHIJKLMNOPQRS");
    display_set_text_line(1, "T:21.9C");
    display_set_text_line(3, "BOTTOM");
    check_int("no I/O before owner tick", g_bytes, 0);
    check_int("8 page addresses, column zero, 128 bytes match each page", tick(100), 0xff);
    check_int("first tick wire byte count", g_bytes, 1048);
    check_int("all flags cleared after write", display_dirty_pages(), 0);
    check_int("left avatar present", lit(frame(), 0, 0, 64, 64) > 0, 1);
    check_int("split right row clipped to ten", row_matches(0, 1, "ABCDEFGHIJ"), 1);
    check_int("split second row", row_matches(1, 1, "T:21.9C"), 1);
    check_int("split fourth row", row_matches(3, 1, "BOTTOM"), 1);
    check_int("unchanged frame no writes", tick(100), 0);
    display_set_text_line(1, "T:21.9C");
    check_int("resubmitting unchanged text no writes", tick(100), 0);
    g_bytes = 0;
    check_int("force clean page", display_flush_page(3), 128);
    check_int("forced page transfer", wire_mask(), 1 << 3);
    g_bytes = 0;
    check_int("invalid pages return zero", display_flush_page(-1) + display_flush_page(8), 0);
    check_int("invalid pages no writes", g_bytes, 0);
    display_set_text_line(4, "OUT");
    display_set_text_line(-1, "OUT");
    display_set_text_line(1, NULL);
    check_int("invalid lines ignored", display_dirty_pages(), 0);
    display_set_text_line(1, "X");
    check_int("line 1 invalidates pages 2,3 only", frame()->dirty, 0x0c);
    check_int("line update wire mask", tick(100), 0x0c);
    check_int("old suffix removed", row_matches(1, 1, "X"), 1);
    display_set_mode(DISPLAY_MODE_TEXT, 100);
    check_int("mode switch full refresh", tick(100), 0xff);
    check_int("TEXT keeps original 16 columns", row_matches(0, 0, "ABCDEFGHIJKLMNOP"), 1);
    check_int("TEXT clears avatar and margins", row_matches(2, 0, ""), 1);
    check_int("TEXT bottom row", row_matches(3, 0, "BOTTOM"), 1);
    display_set_text_line(2, "0123456789ABCDEFmore");
    check_int("only TEXT pages 4,5", tick(150), 0x30);
    check_int("TEXT truncates long line", row_matches(2, 0, "0123456789ABCDEF"), 1);
    check_int("no wrap to last line", row_matches(3, 0, "BOTTOM"), 1);
    check_int("static text skips writes", tick(200), 0);
}

static void test_metric_rows(void)
{
    puts("\n== Metric rows: only 温度 and 湿度, label left, reading right-aligned ==");
    display_init(0);
    display_set_metric(1, "温度", "28.8");
    display_set_metric(2, "湿度", "25.1");
    check_int("two metric rows flush the right column", tick(0), 0xff);
    check_int("temperature row is line 1", metric_matches(1, "温度", "28.8"), 1);
    check_int("humidity row is line 2", metric_matches(2, "湿度", "25.1"), 1);
    check_int("top and bottom rows stay empty",
              lit(frame(), 64, 0, 64, 16) + lit(frame(), 64, 48, 64, 16), 0);
    /* 28.8 needs 20 px and starts at x=108, 9.5 needs 14 and starts at x=114:
     * both end at the panel edge, so only the wide reading reaches x=108..110. */
    display_set_metric(2, "湿度", "9.5");
    tick(5);
    check_int("wide and narrow readings share the right edge",
              lit(frame(), 108, 18, 3, 12) > 0 && lit(frame(), 108, 34, 3, 12) == 0, 1);
    display_set_metric(2, "湿度", "-18.5");
    check_int("negative reading repaints its row only", tick(10), 0x30);
    check_int("negative reading row", metric_matches(2, "湿度", "-18.5"), 1);
    display_set_text_line(1, "T:28.8C");
    check_int("text line clears an older reading", tick(20), 0x0c);
    check_int("text row replaces the metric", row_matches(1, 1, "T:28.8C"), 1);
}

static void test_priority(void)
{
    puts("\n== Priority and repeated ticks ==");
    display_init(0);
    display_set_metric(1, "温度", "25.0");
    display_set_metric(2, "湿度", "50.0");
    display_set_lock_state(1, 1);
    display_post_event(AVATAR_EV_MUSIC, 2, 500);
    check_int("alarm immediate flush", tick(2), 0xff);
    check_int("alarm keeps temperature visible", metric_matches(1, "温度", "25.0"), 1);
    check_int("alarm keeps humidity visible", metric_matches(2, "湿度", "50.0"), 1);
    check_int("alarm retains split avatar", lit(frame(), 0, 0, 64, 64) > 0, 1);
    display_post_event(AVATAR_EV_ERROR, 10, 150);
    tick(20);
    check_int("error leaves temperature alone", metric_matches(1, "温度", "25.0"), 1);
    check_int("error leaves humidity alone", metric_matches(2, "湿度", "50.0"), 1);
    check_int("error adds no text rows",
              lit(frame(), 64, 0, 64, 16) + lit(frame(), 64, 48, 64, 16), 0);
    display_set_lock_state(2, 40);
    display_post_event(AVATAR_EV_NET_REPORT, 45, 500);
    tick(50);
    check_int("decoration queued behind error leaves readings alone",
              metric_matches(1, "温度", "25.0") && metric_matches(2, "湿度", "50.0"), 1);
    display_set_mode(DISPLAY_MODE_SPLIT, 200);
    int ok = 1, partial = 0, total = 0;
    for (int i = 0; i < 100; ++i) {
        uint32_t now = 200 + (uint32_t)i * 50;
        if (i % 25 == 0) {
            display_set_lock_state((i / 25) % 3, now);
        }
        if (i % 8 == 0) {
            display_post_event(AVATAR_EV_LOADING, now, 300);
        }
        int mask = tick(now);
        ok &= mask >= 0 && display_dirty_pages() == 0;
        partial += mask > 0 && mask < 0xff;
        total += g_bytes;
    }
    check_int("100 ticks reconstructed byte-for-byte and clean", ok, 1);
    check_int("animation generates partial refreshes", partial > 0, 1);
    printf("  100 ticks: partial=%d bytes=%d\n", partial, total);
}

static void test_blink_intervals(void)
{
    avatar_t a, replay;
    uint32_t onset = UINT32_MAX - 1000u;
    uint32_t min = UINT32_MAX, max = 0;
    int same = 1, closes = 1;
    avatar_init(&a, onset);
    avatar_init(&replay, onset);
    for (int i = 0; i < 32; ++i) {
        uint32_t interval = a.next_blink_ms - onset;
        if (interval < min) {
            min = interval;
        }
        if (interval > max) {
            max = interval;
        }
        onset = a.next_blink_ms;
        same &= replay.next_blink_ms == onset;
        avatar_tick(&a, onset);
        closes &= a.blink_q8 == 256;
        avatar_tick(&a, onset + 150);
        closes &= a.blink_q8 == 0;
        avatar_tick(&replay, onset);
        avatar_tick(&replay, onset + 150);
    }
    check_int("same seed reproduces 32 blink intervals across wrap", same, 1);
    check_int("blink intervals vary", min < max, 1);
    check_int("blink onset spacing 1500..4500 ms", min >= 1500 && max <= 4500, 1);
    check_int("each scheduled blink closes and reopens", closes, 1);
}

/* Count occupied columns and rows, independent of bounce displacement. */
static int face_size(const oled_fb_t *f, int width, int height)
{
    int w = 0, h = 0;
    for (int i = 0; i < 64; ++i) {
        w += lit(f, i, 0, 1, 64) > 0;
        h += lit(f, 0, i, 64, 1) > 0;
    }
    return w == width && h == height;
}

/* Count pixels that differ outside the given box (x, y, w, h). */
static int diff_outside(const oled_fb_t *p, const oled_fb_t *q,
                        int x, int y, int w, int h)
{
    int n = 0;
    for (int j = 0; j < FB_HEIGHT; ++j) {
        for (int i = 0; i < FB_WIDTH; ++i) {
            int inside = i >= x && i < x + w && j >= y && j < y + h;
            if (!inside && fb_get_pixel(p, i, j) != fb_get_pixel(q, i, j)) {
                ++n;
            }
        }
    }
    return n;
}

static void test_entry_phases(void)
{
    avatar_t a;
    oled_fb_t first, second;
    const uint32_t start = UINT32_MAX - 250u;
    avatar_init(&a, start);
    avatar_set_state(&a, AVATAR_ALARM, start);
    avatar_tick(&a, start + 499);
    fb_clear(&first);
    avatar_render(&a, &first, 0, 0, 64);
    avatar_set_state(&a, AVATAR_ALARM, start + 500);
    avatar_tick(&a, start + 500);
    fb_clear(&second);
    avatar_render(&a, &second, 0, 0, 64);
    /* The glyph is carved out of the cloud's top lobe: lighting it only
     * removes pixels inside its own 10 x 14 box at (27, 2). */
    check_int("alarm glyph carves the cloud through 499 ms",
              lit(&first, 27, 2, 10, 14) < lit(&second, 27, 2, 10, 14), 1);
    check_int("alarm flash only edits the glyph box",
              diff_outside(&first, &second, 27, 2, 10, 14), 0);
    check_int("flash phases differ", memcmp(first.px, second.px, sizeof(first.px)) != 0, 1);
    avatar_tick(&a, start + 1000);
    fb_clear(&first);
    avatar_render(&a, &first, 0, 0, 64);
    check_int("alarm glyph returns at 1000 ms",
              lit(&first, 27, 2, 10, 14) < lit(&second, 27, 2, 10, 14), 1);

    avatar_init(&a, start);
    avatar_set_state(&a, AVATAR_UNLOCKED, start);
    avatar_tick(&a, start + 100);
    fb_clear(&first);
    avatar_render(&a, &first, 0, 0, 64);
    check_int("unlock compressed 63x49", face_size(&first, 63, 49), 1);
    check_int("compressed face confined to left half", avatar_in_bounds(&a, 0, 0, 64), 1);
    avatar_set_state(&a, AVATAR_UNLOCKED, start + 150);
    avatar_tick(&a, start + 200);
    fb_clear(&second);
    avatar_render(&a, &second, 0, 0, 64);
    check_int("unlock stretched 55x57", face_size(&second, 55, 57), 1);
    check_int("stretched face confined to left half", avatar_in_bounds(&a, 0, 0, 64), 1);
    check_int("squash and rebound differ", memcmp(first.px, second.px, sizeof(first.px)) != 0, 1);
    avatar_tick(&a, start + 300);
    fb_clear(&first);
    avatar_render(&a, &first, 0, 0, 64);
    check_int("normal proportions restored after 300 ms", face_size(&first, 59, 53), 1);
}

static void test_animation_traffic(void)
{
    int idle = 0, partial = 0, full = 0, pages = 0, exact = 1, priority = 1;
    int alarm_top_writes = 0;
    display_init(0);
    display_set_text_line(0, "STATUS");
    check_int("initial full refresh before 200 animation ticks", tick(0), 0xff);
    for (int i = 1; i <= 200; ++i) {
        uint32_t now = (uint32_t)i * 50;
        int state = i <= 80 ? AVATAR_ARMED : i <= 140 ? AVATAR_ALARM : AVATAR_UNLOCKED;
        display_set_lock_state(state, now);
        oled_fb_t before = *frame();
        int mask = tick(now);
        int expected = 0;
        for (int p = 0; p < FB_PAGES; ++p) {
            if (memcmp(before.px[p], frame()->px[p], FB_WIDTH)) {
                expected |= 1 << p;
            }
        }
        exact &= mask == expected && display_dirty_pages() == 0;
        priority &= row_matches(0, 1, "STATUS");
        if (state == AVATAR_ALARM && (mask & 1)) {
            ++alarm_top_writes;
        }
        idle += mask == 0;
        partial += mask > 0 && mask < 0xff;
        full += mask == 0xff;
        pages += g_page_writes;
    }
    check_int("200 ticks send exactly the changed pages", exact, 1);
    check_int("alarm text remains steady while glyph flashes", priority, 1);
    /* The cloud now fills the panel: every alarm tick shifts the outline
     * through the glyph page, so all 60 alarm ticks repaint it. */
    check_int("alarm shake touches the top page every tick", alarm_top_writes, 60);
    check_int("animation skips idle frames and avoids constant full refresh",
              idle > 0 && partial > 0 && full < 100, 1);
    printf("  200 ticks: idle=%d partial=%d full=%d pages=%d bytes=%d\n",
           idle, partial, full, pages, pages * PAGE_BYTES);
}

int main(void)
{
    test_primitives();
    test_blit();
    test_font();
    test_avatar();
    test_display();
    test_metric_rows();
    test_priority();
    puts("\n== Blink, alarm flash and unlock transition ==");
    test_blink_intervals();
    test_entry_phases();
    test_animation_traffic();
    printf("\n==== SUMMARY: PASS=%d FAIL=%d ====\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
