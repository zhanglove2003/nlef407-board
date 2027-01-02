#include "avatar.h"

enum {
    Q8 = 256, BLINK_MIN_MS = 1500, BLINK_MAX_MS = 4500, BLINK_HOLD_MS = 150,
    ALARM_FLASH_MS = 500, SQUASH_STEP_MS = 100
};

/* Deadlines are at most half a 32-bit clock cycle in the future. */
static int reached(uint32_t now, uint32_t deadline)
{
    return (uint32_t)(now - deadline) <= INT32_MAX;
}

/* A local LCG keeps idle motion repeatable without libc rand or shared state. */
static uint32_t blink_interval(avatar_t *a)
{
    a->blink_rng = a->blink_rng * 1664525u + 1013904223u;
    return BLINK_MIN_MS + a->blink_rng % (BLINK_MAX_MS - BLINK_MIN_MS + 1u);
}

void avatar_init(avatar_t *a, uint32_t now_ms)
{
    *a = (avatar_t){
        .state = AVATAR_ARMED,
        .event = AVATAR_EV_NONE,
        .blink_rng = now_ms,
        .state_since_ms = now_ms,
        .anim_ms = now_ms
    };
    a->next_blink_ms = now_ms + blink_interval(a);
}

void avatar_set_state(avatar_t *a, avatar_state_t st, uint32_t now_ms)
{
    if ((unsigned)st > AVATAR_UNLOCKED || st == a->state) {
        return;
    }
    a->state = st;
    a->state_since_ms = now_ms;
    if (st == AVATAR_ARMED) {
        a->next_blink_ms = now_ms + blink_interval(a);
    }
    a->blink_q8 = 0;
    if (st == AVATAR_ALARM && a->event != AVATAR_EV_ERROR) {
        a->event = AVATAR_EV_NONE;
    }
}

void avatar_post_event(avatar_t *a, avatar_event_t ev, uint32_t now_ms, uint32_t duration_ms)
{
    if ((unsigned)ev > AVATAR_EV_ERROR) {
        return;
    }
    if (ev == AVATAR_EV_NONE || duration_ms == 0) {
        a->event = AVATAR_EV_NONE;
        return;
    }
    if (ev == a->event && !reached(now_ms, a->event_until_ms)) {
        return;
    }
    a->event = ev;
    a->event_until_ms = now_ms + (duration_ms > INT32_MAX ? INT32_MAX : duration_ms);
}

/* Signed triangle in [-1, 1] Q8. Periods divide 2^32, so phase wraps cleanly. */
static int triangle(uint32_t now, uint32_t period)
{
    int phase = (int)((now % period) * (4 * Q8) / period);
    return phase < 2 * Q8 ? phase - Q8 : 3 * Q8 - phase;
}

static int32_t ease(int32_t cur, int target, int k)
{
    /* Round towards the target, including the last fractional unit. */
    int32_t delta = (target - cur) * k;
    return cur + (delta + (delta < 0 ? 1 - Q8 : Q8 - 1)) / Q8;
}

void avatar_tick(avatar_t *a, uint32_t now_ms)
{
    uint32_t elapsed = now_ms - a->anim_ms;
    a->anim_ms = now_ms;
    if (a->event != AVATAR_EV_NONE && reached(now_ms, a->event_until_ms)) {
        a->event = AVATAR_EV_NONE;
    }

    int armed = a->state == AVATAR_ARMED;
    int alarm = a->state == AVATAR_ALARM;
    int blink = 0;
    if (armed && reached(now_ms, a->next_blink_ms)) {
        if (now_ms - a->next_blink_ms < BLINK_HOLD_MS) {
            blink = Q8;
        } else {
            /* Measure onset to onset, not from the end of the closed hold.
             * Skip stale deadlines after a long pause instead of replaying them. */
            uint32_t next = a->next_blink_ms + blink_interval(a);
            a->next_blink_ms = reached(now_ms, next) ? now_ms + blink_interval(a) : next;
        }
    }
    /* At the nominal 50 ms tick, k=64/256. Catch up without replaying frames. */
    int k = elapsed >= 200 ? Q8 : (int)((elapsed * Q8 + 199) / 200);
    int fast = k * 3 > Q8 ? Q8 : k * 3;
    int look_up = !alarm && a->event != AVATAR_EV_NONE;
    int shake = (now_ms & 64u) ? 2 * Q8 : -2 * Q8;
    int bounce = 2 * (triangle(now_ms, 1024) + Q8);

    a->breath_q8 = ease(a->breath_q8, armed ? 2 * triangle(now_ms, 4096) : 0, k);
    a->blink_q8 = ease(a->blink_q8, blink, fast);
    a->eye_dx_q8 = ease(a->eye_dx_q8, armed ? 2 * triangle(now_ms, 2048) : 0, k);
    a->eye_dy_q8 = ease(a->eye_dy_q8, look_up ? -2 * Q8 : 0, k);
    a->shake_q8 = ease(a->shake_q8, alarm ? shake : 0, fast);
    a->bounce_q8 = ease(a->bounce_q8, a->state == AVATAR_UNLOCKED ? bounce : 0, k);
    a->exclaim_q8 = ease(a->exclaim_q8, alarm ? Q8 : 0, k);
}

/* Round and constrain all animated offsets before mapping the 64-unit canvas. */
static int pixels(int32_t q8, int limit)
{
    if (q8 >= limit * Q8) {
        return limit;
    }
    if (q8 <= -limit * Q8) {
        return -limit;
    }
    return (q8 + (q8 < 0 ? -Q8 / 2 : Q8 / 2)) / Q8;
}

static void badge(const avatar_t *a, oled_fb_t *fb, int x, int y, int s)
{
    switch (a->event) {
        case AVATAR_EV_LOADING:
            for (int i = 0; i < 3; ++i) {
                int active = i == (int)((a->anim_ms / 180) % 3);
                fb_fill_circle(fb, x + (5 + i * 7) * s, y + 5 * s, (1 + active) * s, 1);
            }
            break;
        case AVATAR_EV_NET_REPORT:
            fb_fill_rect(fb, x + 3 * s, y + 2 * s, 11 * s, 7 * s, 1);
            fb_line(fb, x + 3 * s, y + 2 * s, x + 8 * s, y + 6 * s, 0);
            fb_line(fb, x + 8 * s, y + 6 * s, x + 13 * s, y + 2 * s, 0);
            break;
        case AVATAR_EV_MUSIC:
            y += ((a->anim_ms / 200) & 1u) ? s : 0;
            fb_fill_circle(fb, x + 5 * s, y + 7 * s, 2 * s, 1);
            fb_fill_rect(fb, x + 6 * s, y + s, 2 * s, 7 * s, 1);
            fb_fill_rect(fb, x + 8 * s, y + s, 4 * s, 2 * s, 1);
            break;
        case AVATAR_EV_LED_TOGGLE:
            fb_fill_circle(fb, x + 7 * s, y + 4 * s, 3 * s, 1);
            fb_fill_rect(fb, x + 6 * s, y + 8 * s, 3 * s, s, 1);
            break;
        case AVATAR_EV_FAN_TOGGLE:
            fb_draw_char(fb, x + 4 * s, y + s, '*', s, 1);
            break;
        case AVATAR_EV_BUZZER:
            fb_arc(fb, x + 3 * s, y + 5 * s, 4 * s, 2 * s, -35, 35, 1);
            fb_arc(fb, x + 3 * s, y + 5 * s, 8 * s, 2 * s, -35, 35, 1);
            break;
        case AVATAR_EV_ERROR:
            fb_draw_char(fb, x + 4 * s, y + s, '!', s, 1);
            break;
        default:
            break;
    }
}

/* One-shot unlock keyframes in local pixels: 0 -> +4 (wide and short)
 * -> -3 (tall and narrow) -> 0. The ongoing bounce is independent. */
static int unlock_squash_q8(uint32_t age_ms)
{
    if (age_ms >= 3 * SQUASH_STEP_MS) {
        return 0;
    }
    int t = (int)(age_ms % SQUASH_STEP_MS) * Q8 / SQUASH_STEP_MS;
    if (age_ms < SQUASH_STEP_MS) {
        return 4 * t;
    }
    if (age_ms < 2 * SQUASH_STEP_MS) {
        return 4 * Q8 - 7 * t;
    }
    return -3 * Q8 + 3 * t;
}

void avatar_render(const avatar_t *a, oled_fb_t *fb, int x0, int y0, int size)
{
    if ((size != 64 && size != 128) || x0 <= -size || y0 <= -size ||
        x0 >= FB_WIDTH || y0 >= FB_HEIGHT) {
        return;
    }
    int s = size / 64;
    int alarm = a->state == AVATAR_ALARM;
    int happy = a->state == AVATAR_UNLOCKED;
    uint32_t age_ms = a->anim_ms - a->state_since_ms;
    int squash = happy ? pixels(unlock_squash_q8(age_ms), 4) : 0;
    int breath = a->state == AVATAR_ARMED ? pixels(a->breath_q8, 2) : 0;
    int cx = x0 + (32 + (alarm ? pixels(a->shake_q8, 2) : 0)) * s;
    /* Counter-shift the center to keep the bottom edge on the bounce path. */
    int cy = y0 + (36 + squash - (happy ? pixels(a->bounce_q8, 4) : 0)) * s;
    int rx = (25 + breath + squash) * s;
    int ry = (21 + breath - squash) * s;
    /* Clamped offsets keep face and accessories inside [0,64) on each
     * local axis at both scales. The framebuffer clips physical panel edges. */
    fb_fill_round_rect(fb, cx - rx, cy - ry, 2 * rx, 2 * ry, 15 * s, 1);
    for (int side = -1; side <= 1; side += 2) {
        int x = cx + (11 * side + (alarm ? 0 : pixels(a->eye_dx_q8, 2))) * s;
        int y = cy + (-3 + (alarm ? 0 : pixels(a->eye_dy_q8, 2))) * s;
        if (happy) {
            fb_arc(fb, x, y + 2 * s, 6 * s, 3 * s, 195, 345, 0);
        } else if (!alarm && a->blink_q8 >= 3 * Q8 / 4) {
            fb_fill_rect(fb, x - 5 * s, y, 10 * s, 2 * s, 0);
        } else {
            int radius = (alarm ? 6 : 5) * s;
            fb_fill_circle(fb, x, y, radius, 0);
            fb_fill_circle(fb, x - 2 * s, y - 2 * s, s, 1);
        }
    }
    if (alarm) {
        fb_arc(fb, cx, cy + 10 * s, 4 * s, 2 * s, 0, 360, 0);
        if ((age_ms / ALARM_FLASH_MS) % 2 == 0) {
            int rise = pixels(a->exclaim_q8, 1) > 0 ? 0 : s;
            /* Shake the face, not the glyph: its top page can stay clean. */
            fb_draw_text(fb, x0 + (32 - 5) * s, y0 + rise, "!", 2 * s, 1);
        }
    } else {
        fb_arc(fb, cx, cy + 4 * s, (happy ? 9 : 6) * s, 2 * s, 25, 155, 0);
        badge(a, fb, x0, y0, s);
    }
}
