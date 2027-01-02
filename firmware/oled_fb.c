#include "oled_fb.h"
#include "font5x7.h"
#include "font_cn12.h"

#include <limits.h>
#include <string.h>

void fb_clear(oled_fb_t *fb)
{
    memset(fb, 0, sizeof(*fb));
}

void fb_mark_all_dirty(oled_fb_t *fb)
{
    fb->dirty = UINT8_MAX;
}

void fb_mark_page_dirty(oled_fb_t *fb, int page)
{
    if ((unsigned)page < FB_PAGES) {
        fb->dirty |= (uint8_t)(1u << page);
    }
}

int fb_page_is_dirty(const oled_fb_t *fb, int page)
{
    return (unsigned)page < FB_PAGES && (fb->dirty & (1u << page)) != 0;
}

void fb_clear_dirty(oled_fb_t *fb, int page)
{
    if ((unsigned)page < FB_PAGES) {
        fb->dirty &= (uint8_t)~(1u << page);
    }
}

void fb_set_pixel(oled_fb_t *fb, int x, int y, int on)
{
    if ((unsigned)x >= FB_WIDTH || (unsigned)y >= FB_HEIGHT) {
        return;
    }
    int page = y / 8;
    uint8_t mask = (uint8_t)(1u << (y % 8));
    if (on) {
        fb->px[page][x] |= mask;
    } else {
        fb->px[page][x] &= (uint8_t)~mask;
    }
    fb_mark_page_dirty(fb, page);
}

int fb_get_pixel(const oled_fb_t *fb, int x, int y)
{
    if ((unsigned)x >= FB_WIDTH || (unsigned)y >= FB_HEIGHT) {
        return 0;
    }
    return (fb->px[y / 8][x] >> (y % 8)) & 1;
}

/* Compute half-open bounds before narrowing, even for far-offscreen inputs. */
static int clip(int64_t value, int limit)
{
    return value < 0 ? 0 : value > limit ? limit : (int)value;
}

static void fill_box(oled_fb_t *fb, int64_t x, int64_t y, int w, int h, int on)
{
    int left = clip(x, FB_WIDTH);
    int right = clip(x + w, FB_WIDTH);
    int top = clip(y, FB_HEIGHT);
    int bottom = clip(y + h, FB_HEIGHT);
    if (right <= left || bottom <= top) {
        return;
    }
    for (int page = top / 8; page * 8 < bottom; ++page) {
        int lo = clip(top - page * 8, 8);
        int hi = clip(bottom - page * 8, 8);
        uint8_t mask = (uint8_t)((1u << hi) - (1u << lo));
        for (int i = left; i < right; ++i) {
            if (on) {
                fb->px[page][i] |= mask;
            } else {
                fb->px[page][i] &= (uint8_t)~mask;
            }
        }
        fb_mark_page_dirty(fb, page);
    }
}

void fb_fill_rect(oled_fb_t *fb, int x, int y, int w, int h, int on)
{
    fill_box(fb, x, y, w, h, on);
}

/* All pixels within radius r of a closed core rectangle. A point gives a disk. */
static void rounded(oled_fb_t *fb, int64_t left, int64_t top, int64_t right,
                    int64_t bottom, int r, int on)
{
    int x0 = clip(left - r, FB_WIDTH);
    int x1 = clip(right + r + 1, FB_WIDTH);
    int y0 = clip(top - r, FB_HEIGHT);
    int y1 = clip(bottom + r + 1, FB_HEIGHT);
    for (int y = y0; y < y1; ++y) {
        int64_t dy = y < top ? top - y : y > bottom ? y - bottom : 0;
        int64_t span2 = (int64_t)r * r - dy * dy;
        for (int x = x0; x < x1; ++x) {
            int64_t dx = x < left ? left - x : x > right ? x - right : 0;
            if (dx * dx <= span2) {
                fb_set_pixel(fb, x, y, on);
            }
        }
    }
}

void fb_fill_circle(oled_fb_t *fb, int cx, int cy, int r, int on)
{
    if (r >= 0) {
        rounded(fb, cx, cy, cx, cy, r, on);
    }
}

void fb_fill_round_rect(oled_fb_t *fb, int x, int y, int w, int h, int r, int on)
{
    if (w <= 0 || h <= 0 || r < 0) {
        return;
    }
    r = clip(r, ((w < h ? w : h) - 1) / 2);
    if (r == 0) {
        fb_fill_rect(fb, x, y, w, h, on);
        return;
    }
    rounded(fb, (int64_t)x + r, (int64_t)y + r,
            (int64_t)x + w - 1 - r, (int64_t)y + h - 1 - r, r, on);
}

static int64_t magnitude(int64_t n)
{
    return n < 0 ? -n : n;
}

void fb_line(oled_fb_t *fb, int x0, int y0, int x1, int y1, int on)
{
    /* Bresenham in major/minor coordinates. Skip invisible major steps
     * analytically so clipping never changes the error phase or runs for
     * billions of iterations when a line starts far outside the panel. */
    int steep = magnitude((int64_t)y1 - y0) > magnitude((int64_t)x1 - x0);
    int u0 = steep ? y0 : x0, v0 = steep ? x0 : y0;
    int u1 = steep ? y1 : x1, v1 = steep ? x1 : y1;
    if (u0 > u1) {
        int temp = u0;
        u0 = u1;
        u1 = temp;
        temp = v0;
        v0 = v1;
        v1 = temp;
    }
    if (u0 == u1) {
        fb_set_pixel(fb, x0, y0, on);
        return;
    }
    int u = clip(u0, steep ? FB_HEIGHT : FB_WIDTH);
    int end = clip((int64_t)u1 + 1, steep ? FB_HEIGHT : FB_WIDTH);
    if (u >= end) {
        return;
    }
    int step = v1 >= v0 ? 1 : -1;
    uint64_t du = (int64_t)u1 - u0;
    uint64_t dv = magnitude((int64_t)v1 - v0);
    uint64_t error = (uint64_t)((int64_t)u - u0) * dv + du / 2;
    int64_t v = v0 + step * (int64_t)(error / du);
    error %= du;
    for (; u < end; ++u) {
        fb_set_pixel(fb, steep ? (int)v : u, steep ? u : (int)v, on);
        error += dv;
        if (error >= du) {
            error -= du;
            v += step;
        }
    }
}

static int sin_q8(int angle)
{
    /* Quarter-wave sine table, one sample per degree, rounded to Q8. */
    static const int16_t quarter[91] = {
          0,   4,   9,  13,  18,  22,  27,  31,  36,  40,  44,  49,  53,
         58,  62,  66,  71,  75,  79,  83,  88,  92,  96, 100, 104, 108,
        112, 116, 120, 124, 128, 132, 136, 139, 143, 147, 150, 154, 158,
        161, 165, 168, 171, 175, 178, 181, 184, 187, 190, 193, 196, 199,
        202, 204, 207, 210, 212, 215, 217, 219, 222, 224, 226, 228, 230,
        232, 234, 236, 237, 239, 241, 242, 243, 245, 246, 247, 248, 249,
        250, 251, 252, 253, 254, 254, 255, 255, 255, 256, 256, 256, 256,
    };
    angle %= 360;
    int a = angle % 180;
    int value = quarter[a <= 90 ? a : 180 - a];
    return angle < 180 ? value : -value;
}

void fb_arc(oled_fb_t *fb, int cx, int cy, int r, int thickness,
            int start_deg, int end_deg, int on)
{
    if (r < 0 || thickness <= 0) {
        return;
    }
    int64_t sweep = (int64_t)end_deg - start_deg;
    if (sweep == 0) {
        return;
    }
    int full = magnitude(sweep) >= 360;
    int start = (start_deg % 360 + 360) % 360;
    int end = (end_deg % 360 + 360) % 360;
    int wide = (end - start + 360) % 360 > 180;
    int ax = sin_q8(start + 90), ay = sin_q8(start);
    int bx = sin_q8(end + 90), by = sin_q8(end);
    int64_t outer2 = (int64_t)r * r;
    int64_t inner2 = thickness > r ? -1 : (int64_t)(r - thickness) * (r - thickness);
    int x0 = clip((int64_t)cx - r, FB_WIDTH);
    int x1 = clip((int64_t)cx + r + 1, FB_WIDTH);
    int y0 = clip((int64_t)cy - r, FB_HEIGHT);
    int y1 = clip((int64_t)cy + r + 1, FB_HEIGHT);
    for (int y = y0; y < y1; ++y) {
        int64_t dy = (int64_t)y - cy;
        for (int x = x0; x < x1; ++x) {
            int64_t dx = (int64_t)x - cx;
            int64_t d2 = dx * dx + dy * dy;
            if (d2 <= inner2 || d2 > outer2) {
                continue;
            }
            /* Screen y grows downwards. A major arc takes the union of
             * the clockwise half-planes; a minor arc their intersection. */
            int after = ax * dy >= ay * dx;
            int before = dx * by >= dy * bx;
            if (full || (wide ? after || before : after && before)) {
                fb_set_pixel(fb, x, y, on);
            }
        }
    }
}

static void glyph(oled_fb_t *fb, int64_t x, int y, char c, int scale, int on)
{
    if (c < 0x20 || c > 0x7e || scale < 1) {
        return;
    }
    const uint8_t *columns = FONT5X7[c - 0x20];
    for (int i = 0; i < 5; ++i) {
        for (int j = 0; j < 7; ++j) {
            if (columns[i] & (1u << j)) {
                fill_box(fb, x + (int64_t)i * scale, (int64_t)y + (int64_t)j * scale,
                         scale, scale, on);
            }
        }
    }
}

void fb_draw_char(oled_fb_t *fb, int x, int y, char c, int scale, int on)
{
    glyph(fb, x, y, c, scale, on);
}

void fb_draw_text(oled_fb_t *fb, int x, int y, const char *s, int scale, int on)
{
    if (!s || scale < 1) {
        return;
    }
    int64_t cursor = x;
    while (*s && cursor < FB_WIDTH) {
        glyph(fb, cursor, y, *s++, scale, on);
        cursor += (int64_t)6 * scale;
    }
}

int fb_text_width(const char *s, int scale)
{
    if (!s || !*s || scale < 1) {
        return 0;
    }
    int64_t width = -scale;
    while (*s++) {
        width += (int64_t)6 * scale;
        if (width >= INT_MAX) {
            return INT_MAX;
        }
    }
    return (int)width;
}

static const g12_glyph_t *g12_find(uint32_t cp)
{
    for (size_t i = 0; i < G12_GLYPH_COUNT; ++i) {
        if (k_g12_glyphs[i].cp == cp) {
            return &k_g12_glyphs[i];
        }
    }
    return NULL;
}

/* Decode one UTF-8 scalar value; malformed bytes advance by one. */
static uint32_t utf8_next(const char **ps)
{
    const unsigned char *p = (const unsigned char *)*ps;
    uint32_t cp = *p;
    int extra = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
    if (extra == 0 || (cp >= 0xC0 && cp < 0xC2)) {
        *ps = (const char *)p + 1;
        return cp;
    }
    uint32_t mask = 0xFFu >> (extra + 2);
    uint32_t value = cp & mask;
    int i = 0;
    for (; i < extra; ++i) {
        if ((p[1 + i] & 0xC0u) != 0x80u) {
            break;
        }
        value = (value << 6) | (p[1 + i] & 0x3Fu);
    }
    if (i != extra) {
        *ps = (const char *)p + 1 + i;
        return 0xFFFDu;
    }
    *ps = (const char *)(p + 1 + extra);
    return value;
}

int fb_draw_text_cn(oled_fb_t *fb, int x, int y, const char *s, int max_w, int on)
{
    if (!s || max_w <= 0) {
        return 0;
    }
    int64_t cursor = x;
    int64_t limit = (int64_t)x + max_w;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        const g12_glyph_t *g = g12_find(cp);
        if (g) {
            if (cursor + g->adv > limit) {
                break;
            }
            for (int row = 0; row < 12; ++row) {
                uint16_t bits = g->row[row];
                for (int col = 0; col < 16; ++col) {
                    if (bits & (1u << (15 - col))) {
                        fb_set_pixel(fb, (int)cursor + col, y + row, on);
                    }
                }
            }
            cursor += g->adv;
        } else if (cp < 0x80) {
            if (cursor + 6 > limit) {
                break;
            }
            glyph(fb, cursor, y, (char)cp, 1, on);
            cursor += 6;
        }
        /* Unknown CJK: skipped, layout of the remaining glyphs is unaffected. */
    }
    return (int)(cursor - x);
}

int fb_text_width_cn(const char *s)
{
    if (!s || !*s) {
        return 0;
    }
    int64_t width = 0;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        const g12_glyph_t *g = g12_find(cp);
        if (g) {
            width += g->adv;
        } else if (cp < 0x80) {
            width += 6;
        }
        if (width >= INT_MAX) {
            return INT_MAX;
        }
    }
    return (int)width;
}

/* Clip a shared interval of offsets to both buffers without shifting it. */
static void blit_span(int dst, int src, int count, int limit, int *first, int *end)
{
    int low = dst < src ? dst : src;
    int high = dst > src ? dst : src;
    *first = clip(-(int64_t)low, count);
    *end = clip((int64_t)limit - high, count);
}

void fb_blit(oled_fb_t *dst, int dx, int dy, const oled_fb_t *src,
             int sx, int sy, int w, int h)
{
    int x0, x1, y0, y1;
    if (w <= 0 || h <= 0) {
        return;
    }
    blit_span(dx, sx, w, FB_WIDTH, &x0, &x1);
    blit_span(dy, sy, h, FB_HEIGHT, &y0, &y1);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    /* As with memmove, read a source pixel before it can be overwritten. */
    for (int j = y0; j < y1; ++j) {
        int y = dy > sy ? y1 - 1 - (j - y0) : j;
        for (int i = x0; i < x1; ++i) {
            int x = dx > sx ? x1 - 1 - (i - x0) : i;
            fb_set_pixel(dst, dx + x, dy + y, fb_get_pixel(src, sx + x, sy + y));
        }
    }
}
