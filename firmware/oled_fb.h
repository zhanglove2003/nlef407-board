/* SSD1306 page layout: bit 0 is the top of each 8-row page. */
#ifndef COLDCHAIN_OLED_FB_H
#define COLDCHAIN_OLED_FB_H

#include <stdint.h>

#define FB_WIDTH 128
#define FB_HEIGHT 64
#define FB_PAGES 8

typedef struct {
    uint8_t px[FB_PAGES][FB_WIDTH];
    uint8_t dirty;
} oled_fb_t;

/* Reset pixels and dirty mask. Mark all pages explicitly for a panel reset. */
void fb_clear(oled_fb_t *fb);
void fb_mark_all_dirty(oled_fb_t *fb);
void fb_mark_page_dirty(oled_fb_t *fb, int page);
int fb_page_is_dirty(const oled_fb_t *fb, int page);
void fb_clear_dirty(oled_fb_t *fb, int page);

void fb_set_pixel(oled_fb_t *fb, int x, int y, int on);
int fb_get_pixel(const oled_fb_t *fb, int x, int y);
void fb_fill_rect(oled_fb_t *fb, int x, int y, int w, int h, int on);
void fb_fill_circle(oled_fb_t *fb, int cx, int cy, int r, int on);
void fb_fill_round_rect(oled_fb_t *fb, int x, int y, int w, int h, int r, int on);
void fb_line(oled_fb_t *fb, int x0, int y0, int x1, int y1, int on);
/* Clockwise from +x; thickness extends inward. A 360 degree sweep is a ring. */
void fb_arc(oled_fb_t *fb, int cx, int cy, int r, int thickness,
            int start_deg, int end_deg, int on);

/* Transparent glyphs; 6*scale advance, width excludes the final spacer. */
void fb_draw_char(oled_fb_t *fb, int x, int y, char c, int scale, int on);
void fb_draw_text(oled_fb_t *fb, int x, int y, const char *s, int scale, int on);
int fb_text_width(const char *s, int scale);
/* Mixed UTF-8 line drawn from y on a 12-row cell: CJK glyphs advance 12 px,
 * digits and symbols (font_cn12.h) are the same 12 px font size, baseline
 * aligned; letters without a glyph fall back to 5x7 at y. A glyph that would
 * cross max_w is dropped rather than clipped. Returns drawn width. */
int fb_draw_text_cn(oled_fb_t *fb, int x, int y, const char *s, int max_w, int on);
/* Advance width of the same string, for right-aligned columns. */
int fb_text_width_cn(const char *s);
/* Copy both zero and one bits, clipping both ends; self-overlap is allowed. */
void fb_blit(oled_fb_t *dst, int dx, int dy, const oled_fb_t *src,
             int sx, int sy, int w, int h);

#endif
