/*
 * app_monitor.h — 冷链监测仪 监测/状态机模块
 *
 * 职责：
 *   - 500ms 周期采集 SHT31 温湿度 + LIS2DH12 三轴加速度 + NFC 解锁口令轮询
 *   - N=5 滑动平均（同时输出 temp_raw 与 temp_filtered）
 *   - 合加速度 / pitch / roll / tilt_angle 计算，撞击与连续 3 次倾斜越界判定
 *   - 三态状态机 ARMED(0) / ALARM(1) / UNLOCKED(2) 及 LED/蜂鸣器/OLED 行为
 *   - 接收云端命令（布防/解锁/消音/测试鸣叫/阈值）并线程安全地暴露遥测数据
 *
 * 线程模型：
 *   - app_monitor_task() 独占所有外设（I2C/PWM/GPIO/OLED），50ms 节拍循环
 *   - 其它线程（MQTT）只能通过本文件的加锁接口读写状态
 */
#ifndef APP_MONITOR_H
#define APP_MONITOR_H

#include <stddef.h>
#include <stdint.h>
#include "cmd_meta.h"

#ifdef __cplusplus
extern "C" {
#endif

/* lock_state 取值（与契约一致） */
#define APP_LOCK_ARMED     0
#define APP_LOCK_ALARM     1
#define APP_LOCK_UNLOCKED  2

/* 云端 cmd_lock_state 取值 */
#define APP_CMD_LOCK_REARM   0
#define APP_CMD_LOCK_UNLOCK  2

/* 云端 cmd_buzzer 取值 */
#define APP_CMD_BUZZER_MUTE  0
#define APP_CMD_BUZZER_TEST  1

/* 遥测快照（上报字段严格对应物模型） */
typedef struct {
    double temp_raw;      /* ℃ 原始温度 */
    double temp_filtered; /* ℃ N=5 滑动平均 */
    double humidity;      /* %RH */
    double tilt_angle;    /* ° max(|pitch|,|roll|) */
    double accel_g;       /* g 合加速度 */
    int lock_state;       /* 0 ARMED / 1 ALARM / 2 UNLOCKED */
    int alarm_type;       /* 0 无 / 1 温度 / 2 湿度 / 3 倾倒 / 4 撞击 */
    int buzzer_on;        /* 0 静音 / 1 鸣叫 */
    uint32_t boot_id, state_version;
    int led_state, fan_state, manual_active;
    int music_state;
    char music_track_id[CMD_ID_MAX_LEN + 1];
    int music_volume;
    /* 以下为本地调试/OLED 用扩展字段，不上报 */
    int temp_valid, accel_valid;
    double pitch;
    double roll;
    double ax;
    double ay;
    double az;
} app_telemetry_t;

/* 阈值配置（默认 2.0 / 30.0 / 35.0，湿度默认不启用） */
typedef struct {
    double temp_min;
    double temp_max;
    double tilt_max;
    double humi_min;
    double humi_max;
} app_thresholds_t;

/* 初始化状态机与硬件驱动（在监测任务入口调用），返回 0 成功 */
int app_monitor_init(void);
void app_monitor_deinit(void);

/* 监测主循环（永不返回），作为 e_shell 案例入口或线程函数 */
void app_monitor_task(void *arg);

/* 遥测/阈值读取（线程安全） */
void app_monitor_get_telemetry(app_telemetry_t *out);
void app_monitor_get_thresholds(app_thresholds_t *out);

/* 所有任务使用同一单调时基。MQTT 收包时即记录，不以解析时间代替。 */
uint32_t app_monitor_now_ms(void);
int app_monitor_submit_cmd(const cmd_meta_t *cmd); /* 深拷贝，满/停机返回负值 */

/* One publisher. Event tickets and state/sample generations are independent.
 * Confirm exactly the immutable snapshot that was published successfully. */
typedef struct {
    app_telemetry_t tel;
    cmd_ack_t ack;
    uint32_t ticket, generation, sample_id;
    int changed, has_sample;
} app_post_t;
int app_monitor_peek_post(app_post_t *out); /* 1: FIFO event; 0: current state */
void app_monitor_peek_state(app_post_t *out, int resync); /* reconnect discards cached sample */
void app_monitor_post_sent(const app_post_t *post);
int app_monitor_format_post(char *buf, size_t cap, uint32_t id, const app_post_t *post);

/* KEY1 先请求让出网络；MQTT 在建链前占用、断开后释放。 */
int app_monitor_mqtt_begin(void);
int app_monitor_mqtt_pause_requested(void);
void app_monitor_mqtt_end(void);
int app_monitor_mqtt_idle(void); /* 0: shutdown pending; do not release resources */

/* 兼容单字段入口：0 仅表示已入队。 */
int app_monitor_cmd_lock(int cmd_lock_state);   /* 0 重新布防 / 2 远程解锁 */
int app_monitor_cmd_buzzer(int cmd_buzzer);     /* 0 消音 / 1 测试鸣叫 */
int app_monitor_set_temp_min(double v);
int app_monitor_set_temp_max(double v);
int app_monitor_set_tilt_max(double v);

/* 状态变化（lock_state / alarm_type / buzzer_on）立即上报标志：读取并清零 */
int app_monitor_consume_report_flag(void);

/* 本地事件类型（shell 自检/调试用：注入模拟传感器值，仅测试用，默认不启用） */
void app_monitor_debug_inject(int enable);

#ifdef __cplusplus
}
#endif

#endif /* APP_MONITOR_H */
