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
    /* The 1-bit panel has no page flipping: every changed pixel costs a serial
     * page rewrite, and the whole-cloud breathing / eye wander / bounce used
     * to dirty all eight pages several times a second on the real board. That
     * read as a TV-style scan sweep, so the idle states now hold a still pose.
     * Only blink, event look-up, alarm shake and the one-shot unlock squash
     * reach the screen. */
    int k = elapsed >= 200 ? Q8 : (int)((elapsed * Q8 + 199) / 200);
    int fast = k * 3 > Q8 ? Q8 : k * 3;
    int look_up = !alarm && a->event != AVATAR_EV_NONE;
    int shake = (now_ms & 64u) ? 2 * Q8 : -2 * Q8;

    a->blink_q8 = ease(a->blink_q8, blink, fast);
    a->eye_dy_q8 = ease(a->eye_dy_q8, look_up ? -2 * Q8 : 0, k);
    a->shake_q8 = ease(a->shake_q8, alarm ? shake : 0, fast);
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

/* Badges live in the top-right corner, clear of the band that holds the
 * cloud's top lobe. A cleared nook keeps the glyph legible where the
 * unlock squash pose (up to 63 x 57) would otherwise touch it. */
static void badge(const avatar_t *a, oled_fb_t *fb, int x, int y, int s)
{
    if (a->event == AVATAR_EV_NONE) {
        return;
    }
    fb_fill_round_rect(fb, x, y, 20 * s, 13 * s, 4 * s, 0);
    switch (a->event) {
        case AVATAR_EV_LOADING:
            for (int i = 0; i < 3; ++i) {
                int active = i == (int)((a->anim_ms / 180) % 3);
                fb_fill_circle(fb, x + (5 + i * 6) * s, y + 5 * s, (1 + active) * s, 1);
            }
            break;
        case AVATAR_EV_NET_REPORT:
            fb_fill_rect(fb, x + 5 * s, y + 2 * s, 11 * s, 7 * s, 1);
            fb_line(fb, x + 5 * s, y + 2 * s, x + 10 * s, y + 6 * s, 0);
            fb_line(fb, x + 10 * s, y + 6 * s, x + 15 * s, y + 2 * s, 0);
            break;
        case AVATAR_EV_MUSIC:
            y += ((a->anim_ms / 200) & 1u) ? s : 0;
            fb_fill_circle(fb, x + 6 * s, y + 7 * s, 2 * s, 1);
            fb_fill_rect(fb, x + 7 * s, y + s, 2 * s, 7 * s, 1);
            fb_fill_rect(fb, x + 9 * s, y + s, 4 * s, 2 * s, 1);
            break;
        case AVATAR_EV_LED_TOGGLE:
            fb_fill_circle(fb, x + 8 * s, y + 4 * s, 3 * s, 1);
            fb_fill_rect(fb, x + 7 * s, y + 8 * s, 3 * s, s, 1);
            break;
        case AVATAR_EV_FAN_TOGGLE:
            fb_draw_char(fb, x + 6 * s, y + s, '*', s, 1);
            break;
        case AVATAR_EV_BUZZER:
            fb_arc(fb, x + 5 * s, y + 5 * s, 4 * s, 2 * s, -35, 35, 1);
            fb_arc(fb, x + 5 * s, y + 5 * s, 8 * s, 2 * s, -35, 35, 1);
            break;
        case AVATAR_EV_ERROR:
            fb_draw_char(fb, x + 6 * s, y + s, '!', s, 1);
            break;
        default:
            break;
    }
}

/* One-shot unlock keyframes in local pixels: 0 -> +4 (wide and short)
 * -> -3 (tall and narrow) -> 0, clamped to +-2 when rendered. After the
 * 300 ms entry pop the unlocked face holds still with its smile eyes. */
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

/* Bloub cloud mascot (github.com/meowsora/bloub): the silhouette below is
 * the blue cloud traced on a 64 x 56 grid, one [left, right] column span
 * per row, eyes excluded. Rows are resampled around (32, 32) so the one-shot
 * unlock squash and alarm shake deform the same outline instead of redrawing
 * a different one. */
enum { CLOUD_ROWS = 56, CLOUD_HALF_W = 29, CLOUD_HALF_H = 26 };

static const uint8_t cloud_spans[CLOUD_ROWS][2] = {
    {22, 30}, {20, 33}, {18, 35}, {16, 36}, {15, 37}, {14, 45},
    {14, 49}, {13, 51}, {12, 52}, {12, 53}, {11, 54}, {11, 55},
    {11, 56}, {11, 56}, {10, 57}, { 9, 57}, { 8, 57}, { 7, 58},
    { 5, 58}, { 4, 58}, { 4, 58}, { 3, 57}, { 2, 58}, { 2, 58},
    { 1, 59}, { 1, 60}, { 1, 61}, { 0, 61}, { 0, 62}, { 0, 62},
    { 0, 63}, { 0, 63}, { 0, 63}, { 0, 63}, { 0, 63}, { 0, 63},
    { 1, 63}, { 1, 63}, { 2, 63}, { 2, 62}, { 3, 62}, { 3, 62},
    { 4, 61}, { 5, 61}, { 6, 60}, { 7, 59}, { 9, 58}, {11, 57},
    {14, 56}, {18, 54}, {19, 52}, {20, 44}, {21, 43}, {23, 42},
    {25, 39}, {27, 37}
};

/* Eye centres on the same 64-unit canvas, in tenths of a pixel. */
static const int16_t cloud_eye_x[2] = { 315, 455 };
static const int16_t cloud_eye_y[2] = { 270, 292 };

/* Place a tenths-of-a-pixel coordinate on the scaled cloud: the distance
 * from the centre scales with the axis half-extent, then rounds to pixels. */
static int cloud_pos(int v10, int half, int base)
{
    int d = (v10 - 320) * half;
    d = d >= 0 ? (d + base / 2) / base : (d - base / 2) / base;
    return (320 + d + 5) / 10;
}

/* Resample the traced spans onto the 2*hw+1 by 2*hh+1 box centred on (32, 32). */
static void cloud_body(oled_fb_t *fb, int x0, int y0, int s, int hw, int hh,
                       int dx, int dy)
{
    int w = 2 * hw + 1;
    int h = 2 * hh + 1;
    for (int k = 0; k < h; ++k) {
        int sy = (2 * k + 1) * 28 / h;
        int first = -1, last = -1;
        for (int i = 0; i < w; ++i) {
            int sx = (2 * i + 1) * 32 / w;
            if (sx >= cloud_spans[sy][0] && sx <= cloud_spans[sy][1]) {
                first = first < 0 ? i : first;
                last = i;
            }
        }
        if (first < 0) {
            continue;
        }
        int x = 32 - hw + first + dx;
        int y = 32 - hh + k + dy;
        fb_fill_rect(fb, x0 + x * s, y0 + y * s, (last - first + 1) * s, s, 1);
    }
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
    int squash = happy ? pixels(unlock_squash_q8(age_ms), 2) : 0;
    int dx = alarm ? pixels(a->shake_q8, 2) : 0;
    int hw = CLOUD_HALF_W + squash;
    int hh = CLOUD_HALF_H - squash;
    /* Clamped offsets keep the outline and the eyes inside [0,64) on each
     * local axis at both scales. The framebuffer clips physical panel edges. */
    cloud_body(fb, x0, y0, s, hw, hh, dx, 0);
    int look_y = !alarm && a->event != AVATAR_EV_NONE
                     ? pixels(a->eye_dy_q8, 2) : 0;
    for (int i = 0; i < 2; ++i) {
        int ex = x0 + (cloud_pos(cloud_eye_x[i], hw, CLOUD_HALF_W) + dx) * s;
        int ey = y0 + (cloud_pos(cloud_eye_y[i], hh, CLOUD_HALF_H) + look_y) * s;
        if (happy) {
            fb_arc(fb, ex, ey + 2 * s, 6 * s, 2 * s, 195, 345, 0);
        } else if (!alarm && a->blink_q8 >= 3 * Q8 / 4) {
            fb_fill_rect(fb, ex - 4 * s, ey - s, 8 * s, 2 * s, 0);
        } else {
            fb_fill_round_rect(fb, ex - 3 * s, ey - 6 * s, 6 * s, 12 * s, 3 * s, 0);
        }
    }
    if (alarm) {
        fb_arc(fb, x0 + (38 + dx) * s, y0 + 44 * s, 4 * s, 2 * s, 0, 360, 0);
        if ((age_ms / ALARM_FLASH_MS) % 2 == 0) {
            int rise = pixels(a->exclaim_q8, 1) > 0 ? 0 : 1;
            /* The glyph is carved out of the cloud's top lobe; shake moves
             * the cloud, not the glyph box. */
            fb_draw_text(fb, x0 + 27 * s, y0 + (2 + rise) * s, "!", 2 * s, 0);
        }
    } else {
        badge(a, fb, x0 + 44 * s, y0, s);
    }
}
