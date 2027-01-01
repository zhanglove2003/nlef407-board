/* 监测任务独占的控制台状态；不访问硬件、不取系统时间、不自动递增版本。 */
#ifndef DEVICE_CTRL_H
#define DEVICE_CTRL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVICE_CTRL_PREEMPTED (-2)
#define DEVICE_CTRL_DEFAULT_TIMEOUT_MS 60000

typedef struct {
    int lock_state; /* 0 布防，1 报警，2 解锁；由监测任务同步 */
    int alarm_active;
    int default_led; /* 包含报警闪烁相位 */
    int default_fan;
    int manual_active;
    int manual_led; /* -1 跟随默认输出，0 强制关，1 强制开 */
    int manual_fan; /* 同上，两路共用租约 */
    uint32_t lease_deadline_ms;
    int led_out;
    int fan_out;
    int buzzer_on; /* 由监测任务维护，不参与人工租约 */
    uint32_t state_version;
    uint32_t boot_id;
    int music_state; /* 0 停止，1 播放，2 暂停，3 预取 */
    char music_track_id[33];
    int music_volume;
    int manual_timeout_ms;
} device_ctrl_t;

void device_ctrl_init(device_ctrl_t *c, uint32_t boot_id, uint32_t now_ms);
/* sync_defaults/note_alarm 抢占前若有租约，调用方按原 cmd_id 发 (timeout, preempted_by_alarm)。 */
void device_ctrl_sync_defaults(device_ctrl_t *c, int lock_state, int alarm_active, int default_led, int default_fan);
/* 续租前先 tick，返回 1 时由调用方按旧 cmd_id 发 (timeout, none)，两种事件均需 bump。 */
int device_ctrl_tick(device_ctrl_t *c, uint32_t now_ms);
/* 0 成功；-1 参数非法；-2 报警抢占。timeout_ms=0 使用默认租期。 */
int device_ctrl_apply_led(device_ctrl_t *c, int on, int timeout_ms, uint32_t now_ms);
int device_ctrl_apply_fan(device_ctrl_t *c, int on, int timeout_ms, uint32_t now_ms);
int device_ctrl_apply_lock(device_ctrl_t *c, int lock_value, uint32_t now_ms);
void device_ctrl_note_alarm(device_ctrl_t *c, int alarm_active, uint32_t now_ms);
void device_ctrl_set_music(device_ctrl_t *c, int music_state, const char *track_id, int volume);
/* 调用方在整条命令实际改变状态后调用一次，不因每个字段或报警闪烁递增。 */
uint32_t device_ctrl_bump_version(device_ctrl_t *c);
int device_ctrl_outputs_changed(const device_ctrl_t *c, int led, int fan);

#ifdef __cplusplus
}
#endif

#endif /* DEVICE_CTRL_H */
