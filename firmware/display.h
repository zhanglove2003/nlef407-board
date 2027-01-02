#ifndef COLDCHAIN_DISPLAY_H
#define COLDCHAIN_DISPLAY_H

#include "avatar.h"

typedef enum { DISPLAY_MODE_SPLIT = 0, DISPLAY_MODE_TEXT = 1 } display_mode_t;

/* Single owner only. Initialize the vendor panel before the first tick.
 * Four 16-pixel row slots, y = 16*line.
 * SPLIT: left 64x64 avatar, right column x=64..127 for label + right-aligned
 *        value (12 px glyphs in a 12-row cell, labels and readings same size).
 * TEXT: full 128 px wide ASCII lines, 5x7 centred in each row.
 * Alarms and errors only change the avatar; no extra status text is drawn. */
void display_init(uint32_t now_ms);
void display_set_mode(display_mode_t m, uint32_t now_ms);
void display_set_lock_state(int lock_state, uint32_t now_ms);
void display_set_text_line(int line, const char *text);
/* Metric row: CJK label on the left, reading right-aligned to the panel edge.
 * Clears the free-text content of that line; an empty value draws the label only.
 * The split screen only uses lines 1 (温度) and 2 (湿度) so the pair is centred. */
void display_set_metric(int line, const char *label, const char *value);
void display_post_event(avatar_event_t ev, uint32_t now_ms, uint32_t duration_ms);
void display_tick(uint32_t now_ms);

/* Owner-only forced refresh; returns data bytes (128), or 0 for invalid page. */
int display_flush_page(int page);
int display_dirty_pages(void);
void display_get_fb(const oled_fb_t **out);

#endif
