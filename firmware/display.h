#ifndef COLDCHAIN_DISPLAY_H
#define COLDCHAIN_DISPLAY_H

#include "avatar.h"

typedef enum { DISPLAY_MODE_SPLIT = 0, DISPLAY_MODE_TEXT = 1 } display_mode_t;

/* Single owner only. Initialize the vendor panel before the first tick.
 * SPLIT: left 64x64 avatar; right 10 ASCII characters at x=66.
 * TEXT: 16 ASCII characters at x=0. Both: scale 1, y=4+16*line.
 * Line 0 is temporarily replaced by ALARM! then ERROR! in priority order. */
void display_init(uint32_t now_ms);
void display_set_mode(display_mode_t m, uint32_t now_ms);
void display_set_lock_state(int lock_state, uint32_t now_ms);
void display_set_text_line(int line, const char *text);
void display_post_event(avatar_event_t ev, uint32_t now_ms, uint32_t duration_ms);
void display_tick(uint32_t now_ms);

/* Owner-only forced refresh; returns data bytes (128), or 0 for invalid page. */
int display_flush_page(int page);
int display_dirty_pages(void);
void display_get_fb(const oled_fb_t **out);

#endif
