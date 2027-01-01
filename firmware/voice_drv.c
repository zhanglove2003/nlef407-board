/*
 * voice_drv.c — WM8978 中文语音播报实现（IMA-ADPCM 4-bit 16kHz 单声道 -> 立体声 I2S2 DMA）
 *
 * 对照厂商 device/board/newland/nlef407/liteos_m/drivers/audio/src/core/audio_dev.c：
 *   - AudioInit() 默认初始化 WM8978(I2C1 0x1A) 与 I2S2 (16000Hz, 16-bit Philips stereo)
 *   - AudioSPKvolSet(0..100) 内部按 0.6*val 映射至 WM8978 0..60
 *   - AudioPlayerOpen() 分配 2 × 8192B 双缓冲 DMA（每缓冲 2048 个立体声帧 = 128ms @ 16kHz）
 *   - 播完后追加 2 个静音缓冲（256ms）再 AudioPlayerStop()，避免尾字被截断
 *   - 保持播放器打开不频繁 close/malloc，防止堆碎片与爆音
 */
#include "voice_drv.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "audio.h"
#include "cmsis_os2.h"
#include "voice_prompts.h"

#define LOG_TAG "[AUDIO]"

#ifndef APP_VOICE_SPK_VOL
#define APP_VOICE_SPK_VOL 80
#endif

#define VOICE_TASK_STACK   3072
#define VOICE_DMA_FRAMES   (I2S_TX_DMA_BUF_SIZE / 4) /* 16-bit stereo: 4 bytes per frame (2048 frames) */
#define VOICE_TAIL_BUFFERS 2

/* 标准 IMA-ADPCM 解码查表 */
static const int8_t k_ima_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

static const int16_t k_ima_step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

typedef struct {
    const uint8_t *data;
    uint32_t byte_len;
    uint32_t sample_count;
    uint32_t sample_pos;
    int32_t predictor;
    int8_t step_index;
} ima_decode_ctx_t;

/* One persistent mutex also serializes audio_stream cursors with the HTTP
 * producer. No socket, I2C transaction or DMA completion wait under it. */
static osMutexId_t g_lock;
static const voice_music_ops_t *g_music;
static int g_running, g_ready, g_alive;
static int g_alarm = -1, g_prompt = -1;
static int g_volume = APP_VOICE_SPK_VOL;

int voice_drv_lock(void)
{
    return g_lock && osMutexAcquire(g_lock, osWaitForever) == osOK ? 0 : -1;
}

int voice_drv_try_lock(void)
{
    return g_lock && osMutexAcquire(g_lock, 0) == osOK ? 0 : -1;
}

void voice_drv_unlock(void)
{
    (void)osMutexRelease(g_lock);
}

void voice_drv_bind_music(const voice_music_ops_t *ops)
{
    g_music = ops;
}

static int is_alarm(int id)
{
    return id >= VOICE_ID_TEMP_ALARM && id <= VOICE_ID_IMPACT_ALARM;
}

static int clip_active(int id)
{
    if (voice_drv_lock()) {
        return 0;
    }
    int active = g_running && g_alarm < 0 && (is_alarm(id) || g_prompt < 0);
    voice_drv_unlock();
    return active;
}

static int16_t ima_decode_nibble(ima_decode_ctx_t *ctx, uint8_t nibble)
{
    int32_t step = k_ima_step_table[ctx->step_index];
    int32_t diff = step >> 3;
    int32_t pred = ctx->predictor;
    int32_t idx;

    if (nibble & 4u) {
        diff += step;
    }
    if (nibble & 2u) {
        diff += step >> 1;
    }
    if (nibble & 1u) {
        diff += step >> 2;
    }
    if (nibble & 8u) {
        pred -= diff;
    } else {
        pred += diff;
    }
    if (pred > 32767) {
        pred = 32767;
    } else if (pred < -32768) {
        pred = -32768;
    }

    idx = (int32_t)ctx->step_index + k_ima_index_table[nibble & 0x0Fu];
    if (idx < 0) {
        idx = 0;
    } else if (idx > 88) {
        idx = 88;
    }

    ctx->predictor = pred;
    ctx->step_index = (int8_t)idx;
    return (int16_t)pred;
}

static void ima_init_ctx(ima_decode_ctx_t *ctx, const voice_clip_t *clip)
{
    ctx->data = clip->data;
    ctx->byte_len = clip->byte_len;
    ctx->sample_count = clip->sample_count;
    ctx->sample_pos = 0;
    ctx->predictor = 0;
    ctx->step_index = 0;
}

/* 填充一个 8192B 立体声 DMA 缓冲；返回本缓冲解码出的有效样本数（0 表示已播完并填满静音） */
static uint32_t fill_dma_buffer(ima_decode_ctx_t *ctx, uint8_t *dma_buf)
{
    int16_t *pcm = (int16_t *)(void *)dma_buf;
    uint32_t written = 0;
    uint32_t i;

    for (i = 0; i < VOICE_DMA_FRAMES; i++) {
        if (ctx->sample_pos < ctx->sample_count) {
            uint32_t byte_idx = ctx->sample_pos >> 1;
            int16_t sample = 0;

            if (byte_idx < ctx->byte_len) {
                uint8_t packed = ctx->data[byte_idx];
                uint8_t nibble = ((ctx->sample_pos & 1u) == 0u) ? (uint8_t)(packed & 0x0Fu)
                                                                : (uint8_t)((packed >> 4) & 0x0Fu);
                sample = ima_decode_nibble(ctx, nibble);
            }
            ctx->sample_pos++;
            pcm[i * 2] = sample;
            pcm[i * 2 + 1] = sample;
            written++;
        } else {
            pcm[i * 2] = 0;
            pcm[i * 2 + 1] = 0;
        }
    }
    return written;
}

static void play_clip_blocking(int voice_id)
{
    const voice_clip_t *clip;
    ima_decode_ctx_t ctx;
    uint8_t *buf1;
    uint8_t *buf2;
    int tail_zero_bufs = 0;
    unsigned idle = 0;

    if (voice_id < 0 || voice_id >= VOICE_COUNT) {
        return;
    }
    clip = &VOICE_CLIPS[voice_id];
    ima_init_ctx(&ctx, clip);

    buf1 = AudioPlayerGetDmaAddr(1);
    buf2 = AudioPlayerGetDmaAddr(2);
    if (buf1 == NULL || buf2 == NULL) {
        printf("%s DMA buffer null, skip play(%s)\r\n", LOG_TAG, clip->name);
        return;
    }

    printf("%s play[%d] %s (%lu samples)\r\n", LOG_TAG, voice_id, clip->name,
           (unsigned long)clip->sample_count);

    /* 启动 DMA 前预填充双缓冲 */
    if (fill_dma_buffer(&ctx, buf1) == 0u) {
        tail_zero_bufs++;
    }
    if (fill_dma_buffer(&ctx, buf2) == 0u) {
        tail_zero_bufs++;
    }

    AudioPlayerSendStatusClear();
    if (AudioPlayerStart() != AUDIO_RET_OK) {
        printf("%s AudioPlayerStart failed\r\n", LOG_TAG);
        return;
    }

    while (clip_active(voice_id) && tail_zero_bufs < VOICE_TAIL_BUFFERS) {
        if (AudioPlayerGetSendStatus() == 1) {
            uint8_t *dst;
            idle = 0;
            AudioPlayerSendStatusClear();
            dst = AudioPlayerGetDmaAddr(0);
            if (!dst) {
                break;
            }
            if (fill_dma_buffer(&ctx, dst) == 0u) {
                tail_zero_bufs++;
            }
        } else {
            if (++idle >= 100) { /* No transfer for one second. */
                printf(LOG_TAG " prompt DMA timeout\r\n");
                break;
            }
            osDelay(10);
        }
    }

    (void)AudioPlayerStop();
}

typedef struct {
    uint32_t epoch;
    int active;
    int paused;
    unsigned idle;
    int silent;
} player_t;

static void stop_music(player_t *p)
{
    if (p->active) {
        (void)AudioPlayerStop();
    }
    *p = (player_t){0};
}

static int refill(player_t *p, int index)
{
    uint8_t *buf = AudioPlayerGetDmaAddr(index);
    if (!buf) {
        return -1;
    }
    int valid = g_music->fill((int16_t *)(void *)buf, VOICE_DMA_FRAMES);
    p->silent = valid ? 0 : p->silent + 1;
    return valid < 0 ? -1 : 0;
}

/* One bounded step, under the same mutex as commands and ring publication.
 * Two consecutive silent fills mean even the last partial half has played. */
static void music_step(player_t *p)
{
    uint32_t epoch = 0;
    voice_music_mode_t mode = g_music ? g_music->mode(&epoch, p->active) : VOICE_MUSIC_OFF;
    if (mode == VOICE_MUSIC_OFF || (p->active && p->epoch != epoch)) {
        stop_music(p);
        return;
    }
    if (mode == VOICE_MUSIC_HOLD) {
        if (p->active && !p->paused) {
            if (AudioPlayerPause() != AUDIO_RET_OK) {
                goto failed;
            }
            p->paused = 1;
        }
        return;
    }
    if (p->paused) {
        /* Preserve both pre-rendered halves and the pending transfer flag. */
        if (AudioPlayerStart() != AUDIO_RET_OK) {
            goto failed;
        }
        p->paused = 0;
        p->idle = 0;
        g_music->started();
        return;
    }
    if (!p->active) {
        p->epoch = epoch;
        if (refill(p, 1) || refill(p, 2)) {
            goto failed;
        }
        if (p->silent >= VOICE_TAIL_BUFFERS) {
            p->silent = 0;
            g_music->ended(0);
            return;
        }
        AudioPlayerSendStatusClear();
        if (AudioPlayerStart() != AUDIO_RET_OK) {
            goto failed;
        }
        p->active = 1;
        g_music->started();
    } else if (AudioPlayerGetSendStatus() == 1) {
        p->idle = 0;
        AudioPlayerSendStatusClear();
        if (refill(p, 0)) {
            goto failed;
        }
        if (p->silent >= VOICE_TAIL_BUFFERS) {
            stop_music(p);
            g_music->ended(0);
        }
    } else if (++p->idle >= 200) {
        goto failed;
    }
    return;

failed:
    stop_music(p);
    g_music->ended(1);
}

static void voice_task(void *arg)
{
    player_t music = {0};
    int applied = -1;
    (void)arg;
    int opened = AudioInit() == AUDIO_RET_OK && AudioPlayerOpen() == AUDIO_RET_OK;
    (void)voice_drv_lock();
    g_ready = opened && g_running;
    while (g_running && opened) {
        int id = g_alarm >= 0 ? g_alarm : g_prompt;
        int volume = id >= 0 && g_music ? APP_VOICE_SPK_VOL : g_volume;
        if (id >= 0) {
            stop_music(&music);
        }
        if (volume != applied) {
            voice_drv_unlock();
            if (AudioSPKvolSet(volume) == AUDIO_RET_OK) {
                applied = volume;
            } else {
                osDelay(5);
            }
            (void)voice_drv_lock();
            continue; /* Recheck commands delivered during I2C. */
        }
        if (id >= 0) {
            if (g_alarm >= 0) {
                g_alarm = -1;
            } else {
                g_prompt = -1;
            }
            voice_drv_unlock();
            play_clip_blocking(id);
            (void)voice_drv_lock();
            if (g_music && g_alarm < 0 && g_prompt < 0) {
                g_music->prompt(0);
            }
        } else {
            music_step(&music);
            voice_drv_unlock();
            osDelay(5);
            (void)voice_drv_lock();
        }
    }
    g_ready = 0;
    voice_drv_unlock();
    if (opened) {
        stop_music(&music);
        (void)AudioPlayerClose();
    } else {
        printf(LOG_TAG " audio init/open failed\r\n");
    }
    (void)voice_drv_lock();
    g_alive = 0;
    g_running = 0;
    voice_drv_unlock();
}

int voice_drv_init(void)
{
    /* Init/deinit are serialized by the application lifecycle. */
    if (!g_lock) {
        g_lock = osMutexNew(NULL);
    }
    if (voice_drv_lock()) {
        return -1;
    }
    if (g_alive) {
        int ready = g_ready;
        voice_drv_unlock();
        return ready ? 0 : -1;
    }
    const osThreadAttr_t attr = {
        .name = "coldchain_voice", .stack_size = VOICE_TASK_STACK, .priority = osPriorityNormal
    };
    g_volume = APP_VOICE_SPK_VOL;
    g_running = g_alive = 1;
    if (!osThreadNew(voice_task, NULL, &attr)) {
        g_running = g_alive = 0;
    }
    for (int i = 0; g_alive && !g_ready && i < 80; ++i) {
        voice_drv_unlock();
        osDelay(1);
        (void)voice_drv_lock();
    }
    int ready = g_ready;
    if (!ready) {
        g_running = 0;
    }
    voice_drv_unlock();
    return ready ? 0 : -1;
}

void voice_drv_deinit(void)
{
    if (voice_drv_lock()) {
        return;
    }
    g_running = g_ready = 0;
    g_prompt = g_alarm = -1;
    /* Vendor close itself delays 100 ticks. Never reopen over a live owner. */
    for (int i = 0; g_alive && i < 100; ++i) {
        voice_drv_unlock();
        osDelay(5);
        (void)voice_drv_lock();
    }
    voice_drv_unlock();
}

int voice_drv_is_ready(void)
{
    if (voice_drv_lock()) {
        return 0;
    }
    int ready = g_ready;
    voice_drv_unlock();
    return ready;
}

int voice_drv_play(int voice_id)
{
    if (voice_id < 0 || voice_id >= VOICE_COUNT || voice_drv_lock()) {
        return -1;
    }
    if (!g_ready) {
        voice_drv_unlock();
        return -1;
    }
    if (is_alarm(voice_id)) {
        g_alarm = voice_id;
    } else {
        g_prompt = voice_id;
    }
    if (g_music) {
        g_music->prompt(1);
    }
    voice_drv_unlock();
    return 0;
}

void voice_drv_set_vol_locked(int vol)
{
    g_volume = vol < 0 ? 0 : (vol > 100 ? 100 : vol);
}

int voice_drv_set_vol(int vol)
{
    if (voice_drv_lock()) {
        return -1;
    }
    int ready = g_ready;
    if (ready) {
        voice_drv_set_vol_locked(vol);
    }
    voice_drv_unlock();
    return ready ? 0 : -1;
}

int voice_drv_volume(void)
{
    if (voice_drv_lock()) {
        return 0;
    }
    int volume = g_volume;
    voice_drv_unlock();
    return volume;
}
