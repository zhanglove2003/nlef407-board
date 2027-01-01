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

#define LOG_TAG "[coldchain/voice]"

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

static volatile int g_ready = 0;
static volatile int g_task_running = 0;
static volatile int g_pending_voice = -1;
static osThreadId_t g_voice_tid = NULL;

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

    while (g_task_running && g_pending_voice < 0 && tail_zero_bufs < VOICE_TAIL_BUFFERS) {
        if (AudioPlayerGetSendStatus() == 1) {
            uint8_t *dst;
            AudioPlayerSendStatusClear();
            dst = AudioPlayerGetDmaAddr(0);
            if (dst != NULL) {
                if (fill_dma_buffer(&ctx, dst) == 0u) {
                    tail_zero_bufs++;
                }
            }
        } else {
            osDelay(10);
        }
    }

    (void)AudioPlayerStop();
}

static void voice_task(void *arg)
{
    (void)arg;

    while (g_task_running) {
        int vid = g_pending_voice;
        if (vid >= 0) {
            g_pending_voice = -1;
            play_clip_blocking(vid);
        } else {
            osDelay(20);
        }
    }
}

int voice_drv_init(void)
{
    osThreadAttr_t attr;
    int ret;

    if (g_ready) {
        return 0;
    }

    ret = AudioInit();
    if (ret != AUDIO_RET_OK) {
        printf("%s AudioInit(WM8978 0x1A) failed ret=%d\r\n", LOG_TAG, ret);
        return -1;
    }

    /* MX_I2S2_Init() 默认即为 16000Hz，与 VOICE_SAMPLE_RATE 一致，无需调 AudioSetSamplerate */
    (void)AudioSPKvolSet(APP_VOICE_SPK_VOL);

    ret = AudioPlayerOpen();
    if (ret != AUDIO_RET_OK) {
        printf("%s AudioPlayerOpen failed ret=%d\r\n", LOG_TAG, ret);
        return -1;
    }

    memset(&attr, 0, sizeof(attr));
    attr.name = "coldchain_voice";
    attr.stack_size = VOICE_TASK_STACK;
    attr.priority = osPriorityNormal;

    g_task_running = 1;
    g_voice_tid = osThreadNew(voice_task, NULL, &attr);
    if (g_voice_tid == NULL) {
        g_task_running = 0;
        (void)AudioPlayerClose();
        printf("%s osThreadNew(voice) failed\r\n", LOG_TAG);
        return -1;
    }

    g_ready = 1;
    printf("%s init ok: wm8978=1 rate=%dHz vol=%d clips=%d\r\n",
           LOG_TAG, VOICE_SAMPLE_RATE, APP_VOICE_SPK_VOL, VOICE_COUNT);
    return 0;
}

void voice_drv_deinit(void)
{
    g_task_running = 0;
    g_pending_voice = -1;
    if (g_ready) {
        g_ready = 0;
        (void)AudioPlayerStop();
        (void)AudioPlayerClose();
    }
}

int voice_drv_is_ready(void)
{
    return g_ready ? 1 : 0;
}

int voice_drv_play(int voice_id)
{
    if (!g_ready || voice_id < 0 || voice_id >= VOICE_COUNT) {
        return -1;
    }
    g_pending_voice = voice_id;
    return 0;
}

int voice_drv_set_vol(int vol)
{
    if (vol < 0) {
        vol = 0;
    } else if (vol > 100) {
        vol = 100;
    }
    if (!g_ready) {
        return -1;
    }
    return AudioSPKvolSet(vol);
}
