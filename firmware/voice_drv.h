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

/* 非阻塞触发播放指定语音（新事件可抢占当前正在播放的语音）；0 已入队，-1 未就绪/非法 ID */
int voice_drv_play(int voice_id);

/* 设置扬声器音量（0..100，内部映射 WM8978 0..60） */
int voice_drv_set_vol(int vol);

#ifdef __cplusplus
}
#endif

#endif /* VOICE_DRV_H */
