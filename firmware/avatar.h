#ifndef COLDCHAIN_AVATAR_H
#define COLDCHAIN_AVATAR_H

#include "oled_fb.h"

typedef enum {
    AVATAR_ARMED = 0, AVATAR_ALARM = 1, AVATAR_UNLOCKED = 2
} avatar_state_t;

typedef enum {
    AVATAR_EV_NONE = 0, AVATAR_EV_NET_REPORT, AVATAR_EV_LOADING, AVATAR_EV_MUSIC,
    AVATAR_EV_LED_TOGGLE, AVATAR_EV_FAN_TOGGLE, AVATAR_EV_BUZZER, AVATAR_EV_ERROR
} avatar_event_t;

/* Idle states are still: only blink_q8, eye_dy_q8 (event look-up), shake_q8
 * (alarm) and exclaim_q8 move. The one-shot unlock squash is derived from
 * state_since_ms in the renderer, so it needs no stored animation value. */
typedef struct {
    avatar_state_t state;
    avatar_event_t event;
    uint32_t event_until_ms;
    int32_t blink_q8, eye_dy_q8, shake_q8, exclaim_q8;
    uint32_t next_blink_ms;
    uint32_t anim_ms;
    uint32_t blink_rng;       /* Per-avatar sequence seeded by avatar_init(now_ms). */
    uint32_t state_since_ms;  /* Entry time; repeated state samples do not reset it. */
} avatar_t;

void avatar_init(avatar_t *a, uint32_t now_ms);
void avatar_set_state(avatar_t *a, avatar_state_t st, uint32_t now_ms);
/* Repeating an active event does not extend it. NONE cancels it. */
void avatar_post_event(avatar_t *a, avatar_event_t ev, uint32_t now_ms, uint32_t duration_ms);
void avatar_tick(avatar_t *a, uint32_t now_ms);
/* Draw on a blank square, size 64 or 128, clipped to the framebuffer. */
void avatar_render(const avatar_t *a, oled_fb_t *fb, int x0, int y0, int size);

#endif
