/*
 * voice_drv.h — WM8978 音频编解码器中文语音播报驱动（IMA-ADPCM 16kHz -> I2S2 DMA）
 *
 * 设计要点：
 *   - 非阻塞：voice_drv_play() 仅投递待播 ID，由独立低开销后台线程解包并送入双缓冲 DMA，
 *     绝不阻塞 app_monitor_task (50ms) 或 MQTT 线程。
 *   - 素材：6 段中文语音（合计 ~89.3 KiB Flash），经 4-bit IMA-ADPCM 解码后复制到立体声 L/R。
 */
#ifndef VOICE_DRV_H
#define VOICE_DRV_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 语音素材编号（与 voice_prompts.h 的 voice_id_t 严格一致） */
#define VOICE_ID_BOOT          0   /* 冷链监测仪已启动 */
#define VOICE_ID_TEMP_ALARM    1   /* 警告，温度异常 */
#define VOICE_ID_TILT_ALARM    2   /* 警告，箱体倾倒 */
#define VOICE_ID_IMPACT_ALARM  3   /* 警告，剧烈撞击 */
#define VOICE_ID_UNLOCKED      4   /* 签收解锁成功 */
#define VOICE_ID_REARMED       5   /* 已重新布防 */
#define VOICE_ID_COUNT         6

/* 初始化 WM8978 / I2S2 / 16KB 播放双缓冲及后台播报线程；0 成功，负值失败 */
int voice_drv_init(void);

/* 释放播报线程与音频资源 */
void voice_drv_deinit(void);

/* 是否已就绪（WM8978 初始化且播放器打开成功） */
int voice_drv_is_ready(void);

/* 报警优先；同优先级新提示可抢占旧提示。0 已入队，-1 未就绪/非法 ID。 */
int voice_drv_play(int voice_id);

/* 投递音量（0..100，WM8978 映射 0..60）；绑定音乐时提示音使用独立配置。 */
int voice_drv_set_vol(int vol);

/* Internal audio_service bridge. All callbacks run with the shared audio
 * mutex held. The owner alone calls fill/start/end, never from an ISR. */
typedef enum { VOICE_MUSIC_OFF, VOICE_MUSIC_HOLD, VOICE_MUSIC_READY } voice_music_mode_t;
typedef struct {
    void (*prompt)(int active);
    voice_music_mode_t (*mode)(uint32_t *epoch, int running);
    int (*fill)(int16_t *pcm, size_t frames);
    void (*started)(void);
    void (*ended)(int failed);
} voice_music_ops_t;

int voice_drv_lock(void);
int voice_drv_try_lock(void);
void voice_drv_unlock(void);
/* Caller holds the lock for bind and set_vol_locked. NULL detaches music. */
void voice_drv_bind_music(const voice_music_ops_t *ops);
void voice_drv_set_vol_locked(int vol);
int voice_drv_volume(void);

#ifdef __cplusplus
}
#endif

#endif /* VOICE_DRV_H */
