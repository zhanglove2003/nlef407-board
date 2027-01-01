/*
 * app_monitor.c — 冷链监测仪 监测/状态机实现
 *
 * 时序（基础节拍 APP_TICK_MS=50ms）：
 *   - 每 50ms ：KEY0 扫描（连续按下 2000ms 触发恢复布防）、蜂鸣器序列推进、LED 输出
 *   - 每 500ms：SHT31/LIS2DH12 采样、NFC 轮询、滑动平均/倾角/撞击判定、状态机迁移、
 *               OLED 多行刷新
 *
 * 三态行为（严格遵循设计规范 §4，仅驱动暖白 LED PF9 / HDF pin 89，不争用系统心跳蓝灯 PF10）：
 *   ARMED(0)   : 暖白 LED 熄灭（表示锁定），蜂鸣器静音；任一告警条件成立 -> ALARM
 *   ALARM(1)   : 暖白 LED 以 500ms 完整周期快闪（250ms 亮 / 250ms 灭）；
 *                蜂鸣器 4kHz 间歇鸣叫（250ms 响 / 250ms 停，cmd_buzzer=0 可消音）；
 *                alarm_type 锁存触发原因（更高优先级的新告警可刷新），OLED 显示具体告警文本
 *   UNLOCKED(2): 暖白 LED 常亮；进入时短鸣两声（100ms 响 / 100ms 停 ×2）；
 *                清除 alarm_type；不再触发新告警
 *   恢复布防   : KEY0 长按 >= 2000ms，或云端 cmd_lock_state=0；重置滤波器与倾角计数
 */
#include "app_monitor.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "cmsis_os2.h"
#include "hdf_log.h"
#include "iot_mqtt.h"
#include "sensor_drv.h"
#include "voice_drv.h"

/* 让算法模块使用 app_config.h 中的集中配置 */
#define ALGO_FILTER_N            APP_FILTER_N
#define ALGO_IMPACT_HIGH_G       APP_IMPACT_HIGH_G
#define ALGO_IMPACT_LOW_G        APP_IMPACT_LOW_G
#define ALGO_TILT_CONFIRM_COUNT  APP_TILT_CONFIRM_COUNT
#include "algo_core.h"

#define LOG_TAG "[coldchain/mon]"

#define MON_STACK_SIZE   (8 * 1024)

/* ========================================================================= */
/* 业务状态结构体（文件作用域，避免占用小栈）                                 */
/* ========================================================================= */
typedef struct {
    app_telemetry_t tel;
    app_thresholds_t th;
    int pending_lock_cmd;   /* -1 无，0 重新布防，2 解锁 */
    int pending_buzzer_cmd; /* -1 无，0 消音，1 测试鸣叫 */
    int report_flag;        /* 1 = 需要立即上报 */
} monitor_shared_t;

/* 蜂鸣器序列 */
typedef struct {
    uint8_t on;
    uint8_t ticks;
} beep_step_t;

#define BEEP_TYPE_NONE   0
#define BEEP_TYPE_UNLOCK 1
#define BEEP_TYPE_TEST   2

static const beep_step_t k_unlock_seq[] = {
    {1, APP_UNLOCK_BEEP_ON_MS / APP_TICK_MS},   /* 响 100ms */
    {0, APP_UNLOCK_BEEP_OFF_MS / APP_TICK_MS},  /* 停 100ms */
    {1, APP_UNLOCK_BEEP_ON_MS / APP_TICK_MS},   /* 响 100ms */
    {0, APP_UNLOCK_BEEP_OFF_MS / APP_TICK_MS},  /* 停 100ms */
};
static const beep_step_t k_test_seq[] = {
    {1, APP_TEST_BEEP_MS / APP_TICK_MS},        /* 测试鸣叫 300ms */
};

static osMutexId_t g_mutex = NULL;
static monitor_shared_t g_sh;

/* 以下变量仅监测任务访问 */
static int g_state = APP_LOCK_ARMED;
static int g_alarm_type = ALGO_ALARM_NONE;
static int g_muted = 0;
static algo_movavg_t g_ma;
static algo_movavg_t g_ma_humi;
static algo_tilt_t g_tilt;
static algo_accel_t g_acc;
static int g_tilt_confirmed = 0;
static int g_has_temp = 0;
static int g_has_accel = 0;
static double g_temp_filtered = 0.0;
static double g_humi = 0.0;

static int g_beep_type = BEEP_TYPE_NONE;
static int g_beep_idx = 0;
static int g_beep_left = 0;

static int g_key_ticks = 0;
static int g_key_fired = 0;

static int g_debug_inject = 0;
static uint32_t g_sample_count = 0;

static app_telemetry_t g_prev_mirror;
static char g_oled_cache[APP_OLED_LINES][APP_OLED_COLS + 1];
static int g_oled_valid = 0;

/* ========================================================================= */
/* 加锁小工具                                                                 */
/* ========================================================================= */
static void sh_lock(void)
{
    if (g_mutex != NULL) {
        osMutexAcquire(g_mutex, osWaitForever);
    }
}

static void sh_unlock(void)
{
    if (g_mutex != NULL) {
        osMutexRelease(g_mutex);
    }
}

static int alarm_priority(int alarm_type)
{
    switch (alarm_type) {
        case ALGO_ALARM_IMPACT: return 4;
        case ALGO_ALARM_TILT:   return 3;
        case ALGO_ALARM_TEMP:   return 2;
        case ALGO_ALARM_HUMI:   return 1;
        default:                return 0;
    }
}

/* ========================================================================= */
/* 蜂鸣器序列控制                                                             */
/* ========================================================================= */
static const beep_step_t *beep_seq(int type, int *count)
{
    if (type == BEEP_TYPE_UNLOCK) {
        *count = (int)(sizeof(k_unlock_seq) / sizeof(k_unlock_seq[0]));
        return k_unlock_seq;
    }
    if (type == BEEP_TYPE_TEST) {
        *count = (int)(sizeof(k_test_seq) / sizeof(k_test_seq[0]));
        return k_test_seq;
    }
    *count = 0;
    return NULL;
}

static void beep_start(int type)
{
    const beep_step_t *seq;
    int count = 0;

    seq = beep_seq(type, &count);
    if (seq == NULL || count == 0) {
        return;
    }
    g_beep_type = type;
    g_beep_idx = 0;
    g_beep_left = seq[0].ticks > 0 ? seq[0].ticks : 1;
    (void)buzzer_set(seq[0].on);
}

static void beep_tick(void)
{
    const beep_step_t *seq;
    int count = 0;

    if (g_beep_type == BEEP_TYPE_NONE) {
        return;
    }
    if (g_beep_left > 0) {
        g_beep_left--;
    }
    if (g_beep_left > 0) {
        return;
    }
    seq = beep_seq(g_beep_type, &count);
    g_beep_idx++;
    if (seq == NULL || g_beep_idx >= count) {
        g_beep_type = BEEP_TYPE_NONE;
        return;
    }
    g_beep_left = seq[g_beep_idx].ticks > 0 ? seq[g_beep_idx].ticks : 1;
    (void)buzzer_set(seq[g_beep_idx].on);
}

/* ========================================================================= */
/* 状态机核心：处理锁存命令 + 采样 + 告警判定                                  */
/* ========================================================================= */
static void handle_pending_commands(int *lock_cmd, int *beep_cmd, app_thresholds_t *th)
{
    sh_lock();
    *lock_cmd = g_sh.pending_lock_cmd;
    *beep_cmd = g_sh.pending_buzzer_cmd;
    g_sh.pending_lock_cmd = -1;
    g_sh.pending_buzzer_cmd = -1;
    *th = g_sh.th;
    sh_unlock();
}

static void apply_lock_command(int lock_cmd, const char *source)
{
    if (lock_cmd == APP_CMD_LOCK_REARM) {
        int was = g_state;
        g_state = APP_LOCK_ARMED;
        g_alarm_type = ALGO_ALARM_NONE;
        g_muted = 0;
        if (g_beep_type == BEEP_TYPE_UNLOCK) {
            g_beep_type = BEEP_TYPE_NONE;
        }
        algo_movavg_reset(&g_ma);
        algo_movavg_reset(&g_ma_humi);
        algo_tilt_init(&g_tilt);
        g_tilt_confirmed = 0;
        (void)buzzer_set(0);
        (void)voice_drv_play(VOICE_ID_REARMED);
        printf("%s rearm by %s (was state=%d)\r\n", LOG_TAG, source, was);
    } else if (lock_cmd == APP_CMD_LOCK_UNLOCK) {
        if (g_state != APP_LOCK_UNLOCKED) {
            int was = g_state;
            g_state = APP_LOCK_UNLOCKED;
            g_alarm_type = ALGO_ALARM_NONE;
            g_muted = 0;
            algo_tilt_init(&g_tilt);
            g_tilt_confirmed = 0;
            /* 进入 UNLOCKED：短鸣两声 100ms/100ms + 语音提示 */
            beep_start(BEEP_TYPE_UNLOCK);
            (void)voice_drv_play(VOICE_ID_UNLOCKED);
            printf("%s unlock by %s (was state=%d)\r\n", LOG_TAG, source, was);
        }
    }
}

static void voice_play_for_alarm(int alarm_type)
{
    if (alarm_type == ALGO_ALARM_TEMP) {
        (void)voice_drv_play(VOICE_ID_TEMP_ALARM);
    } else if (alarm_type == ALGO_ALARM_TILT) {
        (void)voice_drv_play(VOICE_ID_TILT_ALARM);
    } else if (alarm_type == ALGO_ALARM_IMPACT) {
        (void)voice_drv_play(VOICE_ID_IMPACT_ALARM);
    }
}

/* 调试注入：无实物传感器时按 20 个采样点(10s)循环演示 正常→高温→正常→撞击→正常→倾倒 */
static void debug_inject_sample(double *t_raw, double *humi, double *ax, double *ay, double *az)
{
    uint32_t phase = (g_sample_count / 20u) % 6u;

    switch (phase) {
        case 1: /* 高温越限 */
            *t_raw = 33.5 + 0.2 * (double)(g_sample_count % 5u);
            *humi = 60.0;
            *ax = 0.0; *ay = 0.0; *az = 1.0;
            break;
        case 3: /* 剧烈撞击：合加速度 > 2.2g */
            *t_raw = 25.0;
            *humi = 55.0;
            *ax = 0.0; *ay = 0.0; *az = 2.6;
            break;
        case 5: /* 倾倒：tilt = 60°（连续保持） */
            *t_raw = 25.0;
            *humi = 55.0;
            *ax = 0.0; *ay = 0.5; *az = 0.866;
            break;
        default: /* 正常 */
            *t_raw = 25.0;
            *humi = 55.0;
            *ax = 0.0; *ay = 0.0; *az = 1.0;
            break;
    }
}

static void monitor_sample(void)
{
    double t_raw = 0.0, humi = 0.0;
    double ax = 0.0, ay = 0.0, az = 1.0;
    double filtered = 0.0;
    int have_temp_now = 0;
    int have_accel_now = 0;
    int lock_cmd = -1;
    int beep_cmd = -1;
    int nfc_ret;
    app_thresholds_t th;

    g_sample_count++;

    /* 1. 取出云端/按键/解锁命令与最新阈值 */
    handle_pending_commands(&lock_cmd, &beep_cmd, &th);

    /* 2. 蜂鸣器命令：0=消音（ALARM 中关闭蜂鸣器，仍保持 ALARM 状态），1=测试鸣叫 */
    if (beep_cmd == APP_CMD_BUZZER_MUTE) {
        g_muted = 1;
        if (g_beep_type != BEEP_TYPE_NONE) {
            g_beep_type = BEEP_TYPE_NONE;
        }
        (void)buzzer_set(0);
        printf("%s buzzer muted by cloud\r\n", LOG_TAG);
    } else if (beep_cmd == APP_CMD_BUZZER_TEST) {
        beep_start(BEEP_TYPE_TEST);
        printf("%s buzzer test beep\r\n", LOG_TAG);
    }

    /* 3. 采集温湿度（失败则沿用上一次有效值） */
    if (g_debug_inject) {
        debug_inject_sample(&t_raw, &humi, &ax, &ay, &az);
        have_temp_now = 1;
        have_accel_now = 1;
    } else {
        int ret = sht3x_read(&t_raw, &humi);
        if (ret == 0 && isfinite(t_raw) && isfinite(humi)) {
            have_temp_now = 1;
        } else {
            HDF_LOGW("%s SHT31 read failed ret=%d, keep last value", LOG_TAG, ret);
        }
        if (lis2dh12_read_g(&ax, &ay, &az) == 0 && isfinite(ax) && isfinite(ay) && isfinite(az)) {
            have_accel_now = 1;
        } else {
            HDF_LOGW("%s LIS2DH12 read failed, keep last value", LOG_TAG);
        }
    }

    if (have_temp_now) {
        g_has_temp = 1;
        g_temp_filtered = algo_movavg_push(&g_ma, t_raw);
        g_humi = algo_movavg_push(&g_ma_humi, humi);
        filtered = g_temp_filtered;
    } else if (g_has_temp) {
        t_raw = g_sh.tel.temp_raw; /* 保留上次原始值 */
        filtered = g_temp_filtered;
    }

    if (have_accel_now) {
        g_has_accel = 1;
        algo_accel_metrics(ax, ay, az, &g_acc);
    } else if (!g_has_accel) {
        /* 加速度计从未读成功：使用 1g 静态默认值，避免误判断电/失重 */
        algo_accel_metrics(0.0, 0.0, 1.0, &g_acc);
    }

    /* 4. NFC 轮询：读标签用户区，匹配 UNLOCK:2026 -> 清空标签并解锁 */
    nfc_ret = g_debug_inject ? 0 : nfc_poll_unlock();
    if (nfc_ret == 1) {
        lock_cmd = APP_CMD_LOCK_UNLOCK;
        printf("%s unlock by NFC\r\n", LOG_TAG);
    }
    /* 5. 布防/解锁命令优先于告警判定 */
    if (lock_cmd == APP_CMD_LOCK_REARM || lock_cmd == APP_CMD_LOCK_UNLOCK) {
        apply_lock_command(lock_cmd, (nfc_ret == 1) ? "NFC" : "command");
    }

    /* 6. 倾斜连续越界计数（500ms 周期）；UNLOCKED 状态下清零不累计 */
    if (g_state == APP_LOCK_UNLOCKED) {
        algo_tilt_init(&g_tilt);
        g_tilt_confirmed = 0;
    } else {
        g_tilt_confirmed = algo_tilt_update(&g_tilt, g_acc.tilt_angle, th.tilt_max, APP_TILT_CONFIRM_COUNT);
    }

    /* 7. 告警判定：仅 ARMED 触发；ALARM 中允许更高优先级告警刷新 alarm_type */
    if (g_state != APP_LOCK_UNLOCKED) {
        double temp_for_alarm = g_has_temp ? g_temp_filtered : (th.temp_min + th.temp_max) * 0.5;
        double humi_for_alarm = g_has_temp ? g_humi : (th.humi_min + th.humi_max) * 0.5;
        int alarm = algo_classify_alarm(temp_for_alarm, humi_for_alarm,
                                        g_tilt_confirmed, g_acc.accel_g,
                                        th.temp_min, th.temp_max,
                                        th.humi_min, th.humi_max, th.tilt_max,
                                        APP_IMPACT_HIGH_G, APP_IMPACT_LOW_G);
        if (g_state == APP_LOCK_ARMED) {
            if (alarm != ALGO_ALARM_NONE) {
                g_state = APP_LOCK_ALARM;
                g_alarm_type = alarm;
                g_muted = 0;
                voice_play_for_alarm(alarm);
                printf("%s ARMED->ALARM type=%d (T=%.2f/%.2f H=%.1f tilt=%.1f acc=%.2fg)\r\n",
                       LOG_TAG, alarm, t_raw, g_temp_filtered, g_humi, g_acc.tilt_angle, g_acc.accel_g);
            }
        } else if (g_state == APP_LOCK_ALARM) {
            if (alarm != ALGO_ALARM_NONE && alarm_priority(alarm) > alarm_priority(g_alarm_type)) {
                printf("%s ALARM type update %d -> %d\r\n", LOG_TAG, g_alarm_type, alarm);
                g_alarm_type = alarm;
                voice_play_for_alarm(alarm);
            }
        }
    }

    /* 8. 写回共享遥测快照 */
    sh_lock();
    g_sh.tel.temp_raw = g_has_temp ? t_raw : 0.0;
    g_sh.tel.temp_filtered = g_has_temp ? filtered : 0.0;
    g_sh.tel.humidity = g_has_temp ? g_humi : 0.0;
    g_sh.tel.tilt_angle = g_acc.tilt_angle;
    g_sh.tel.accel_g = g_acc.accel_g;
    g_sh.tel.pitch = g_acc.pitch;
    g_sh.tel.roll = g_acc.roll;
    g_sh.tel.ax = g_acc.ax;
    g_sh.tel.ay = g_acc.ay;
    g_sh.tel.az = g_acc.az;
    g_sh.tel.lock_state = g_state;
    g_sh.tel.alarm_type = g_alarm_type;
    sh_unlock();

    /* 9. OLED 多行刷新（仅重绘变化的行） */
    if (g_sh.tel.lock_state == g_state) {
        char lines[APP_OLED_LINES][32];
        const char *state_str = (g_state == APP_LOCK_ARMED) ? "ARMED" :
                                (g_state == APP_LOCK_ALARM) ? "ALARM" : "UNLOCK";
        int i;

        snprintf(lines[0], sizeof(lines[0]), "STATE:%-10s", state_str);
        snprintf(lines[1], sizeof(lines[1]), "T:%5.1fC H:%4.1f%%", g_sh.tel.temp_raw, g_sh.tel.humidity);
        snprintf(lines[2], sizeof(lines[2]), "TF:%4.1fC G:%4.2fg", g_sh.tel.temp_filtered, g_sh.tel.accel_g);
        if (g_alarm_type == ALGO_ALARM_TEMP) {
            snprintf(lines[3], sizeof(lines[3]), "%s",
                     (g_temp_filtered < th.temp_min) ? "TEMP LOW" : "TEMP HIGH");
        } else if (g_alarm_type == ALGO_ALARM_HUMI) {
            snprintf(lines[3], sizeof(lines[3]), "HUMI ALARM");
        } else if (g_alarm_type == ALGO_ALARM_TILT) {
            snprintf(lines[3], sizeof(lines[3]), "TILT ALARM");
        } else if (g_alarm_type == ALGO_ALARM_IMPACT) {
            snprintf(lines[3], sizeof(lines[3]), "IMPACT");
        } else {
            snprintf(lines[3], sizeof(lines[3]), "TILT:%4.1f OK", g_sh.tel.tilt_angle);
        }

        for (i = 0; i < APP_OLED_LINES; i++) {
            char padded[APP_OLED_COLS + 1];
            int k;
            for (k = 0; k < APP_OLED_COLS; k++) {
                char c = lines[i][k];
                padded[k] = (c == '\0') ? ' ' : c;
            }
            padded[APP_OLED_COLS] = '\0';
            if (!g_oled_valid || strcmp(padded, g_oled_cache[i]) != 0) {
                (void)oled_show_line(i, padded);
                memcpy(g_oled_cache[i], padded, sizeof(padded));
            }
        }
        g_oled_valid = 1;
    }
}

/* ========================================================================= */
/* 节拍输出：蜂鸣器 / LED / 状态变化上报标志                                   */
/* ========================================================================= */
static void monitor_outputs(int tick)
{
    int half_phase = (tick * APP_TICK_MS / (APP_ALARM_BLINK_MS / 2)) % 2; /* 500ms 完整周期：250ms 亮 / 250ms 灭 */
    int buzzer_want;

    /* 蜂鸣器：优先执行短鸣序列，否则按状态驱动（ALARM 为 4kHz 间歇 250ms 响/250ms 停） */
    if (g_beep_type != BEEP_TYPE_NONE) {
        beep_tick();
    }
    if (g_beep_type == BEEP_TYPE_NONE) {
        buzzer_want = (g_state == APP_LOCK_ALARM && !g_muted && half_phase == 0) ? 1 : 0;
        if (buzzer_get() != buzzer_want) {
            (void)buzzer_set(buzzer_want);
        }
    }

    /* LED 输出（严格按规范 §4：仅驱动暖白 LED PF9 / HDF pin 89，不争用系统心跳蓝灯 PF10） */
    if (g_state == APP_LOCK_ARMED) {
        led_warm_set(0); /* 熄灭（表示锁定） */
    } else if (g_state == APP_LOCK_ALARM) {
        led_warm_set(half_phase == 0 ? 1 : 0); /* 500ms 完整周期快闪 */
    } else {
        led_warm_set(1); /* 常亮（已解锁） */
    }

    /* 同步 buzzer_on（ALARM 未消音期间保持逻辑 1，避免 250ms 间歇触发上报风暴）并检测状态变化 */
    {
        int buzzer_report = (g_state == APP_LOCK_ALARM && !g_muted) ? 1 : buzzer_get();
        int changed = 0;

        sh_lock();
        g_sh.tel.lock_state = g_state;
        g_sh.tel.alarm_type = g_alarm_type;
        g_sh.tel.buzzer_on = buzzer_report;
        if (g_sh.tel.lock_state != g_prev_mirror.lock_state ||
            g_sh.tel.alarm_type != g_prev_mirror.alarm_type ||
            g_sh.tel.buzzer_on != g_prev_mirror.buzzer_on) {
            changed = 1;
            g_sh.report_flag = 1;
        }
        if (changed) {
            g_prev_mirror.lock_state = g_sh.tel.lock_state;
            g_prev_mirror.alarm_type = g_sh.tel.alarm_type;
            g_prev_mirror.buzzer_on = g_sh.tel.buzzer_on;
        }
        sh_unlock();
    }
}

/* ========================================================================= */
/* KEY0 长按检测                                                              */
/* ========================================================================= */
static void handle_key0(void)
{
    int need_ticks = APP_KEY_LONG_PRESS_MS / APP_TICK_MS;

    if (key0_is_pressed()) {
        if (g_key_ticks < need_ticks + 1) {
            g_key_ticks++;
        }
        if (g_key_ticks >= need_ticks && !g_key_fired) {
            g_key_fired = 1;
            printf("%s KEY0 long press (%dms) -> rearm\r\n", LOG_TAG, APP_KEY_LONG_PRESS_MS);
            (void)app_monitor_cmd_lock(APP_CMD_LOCK_REARM);
        }
    } else {
        g_key_ticks = 0;
        g_key_fired = 0;
    }
}

/* ========================================================================= */
/* 对外接口                                                                   */
/* ========================================================================= */
int app_monitor_init(void)
{
    osMutexAttr_t attr;

    memset(&attr, 0, sizeof(attr));
    attr.name = "coldchain";
    g_mutex = osMutexNew(&attr);
    if (g_mutex == NULL) {
        HDF_LOGE("%s osMutexNew failed", LOG_TAG);
        return -1;
    }

    memset(&g_sh, 0, sizeof(g_sh));
    g_sh.th.temp_min = APP_TEMP_MIN_DEFAULT;
    g_sh.th.temp_max = APP_TEMP_MAX_DEFAULT;
    g_sh.th.tilt_max = APP_TILT_MAX_DEFAULT;
    g_sh.th.humi_min = APP_HUMI_MIN_DEFAULT;
    g_sh.th.humi_max = APP_HUMI_MAX_DEFAULT;
    g_sh.pending_lock_cmd = -1;
    g_sh.pending_buzzer_cmd = -1;
    g_sh.tel.lock_state = APP_LOCK_ARMED;
    g_sh.tel.alarm_type = ALGO_ALARM_NONE;
    g_sh.tel.accel_g = 1.0;
    g_sh.tel.az = 1.0;

    g_state = APP_LOCK_ARMED;
    g_alarm_type = ALGO_ALARM_NONE;
    g_muted = 0;
    g_tilt_confirmed = 0;
    g_has_temp = 0;
    g_has_accel = 0;
    g_temp_filtered = 0.0;
    g_humi = 0.0;
    g_beep_type = BEEP_TYPE_NONE;
    g_key_ticks = 0;
    g_key_fired = 0;
    g_oled_valid = 0;
    g_sample_count = 0;
    algo_movavg_init(&g_ma);
    algo_movavg_init(&g_ma_humi);
    algo_tilt_init(&g_tilt);
    algo_accel_metrics(0.0, 0.0, 1.0, &g_acc);
    memset(&g_prev_mirror, 0, sizeof(g_prev_mirror));
    g_prev_mirror.lock_state = APP_LOCK_ARMED;

    if (sensor_drv_init() != 0) {
        HDF_LOGE("%s sensor_drv_init failed", LOG_TAG);
        /* 硬件初始化失败仍允许状态机空跑（便于串口查看错误日志） */
    }

    /* 开机首屏 */
    (void)oled_show_line(0, "STATE:ARMED    ");
    (void)oled_show_line(1, "ColdChain v1.0 ");
    (void)oled_show_line(2, "Booting...     ");
    (void)oled_show_line(3, "                ");
    printf("%s init done, thresholds T[%.1f,%.1f] tilt<=%.1f\r\n",
           LOG_TAG, g_sh.th.temp_min, g_sh.th.temp_max, g_sh.th.tilt_max);
    return 0;
}

void app_monitor_deinit(void)
{
    (void)buzzer_set(0);
    led_warm_set(0);
    sensor_drv_deinit();
}

static int g_offline_msg_id = 0;

static double mon_json_num(double v)
{
    if (!isfinite(v) || v == 0.0) {
        return 0.0;
    }
    return v;
}

static void print_offline_telemetry(void)
{
    app_telemetry_t t;
    char payload[320];
    int n;

    app_monitor_get_telemetry(&t);
    g_offline_msg_id++;
    if (g_offline_msg_id <= 0) {
        g_offline_msg_id = 1;
    }
    n = snprintf(payload, sizeof(payload),
                 "{\"id\":\"%d\",\"version\":\"%s\",\"params\":{"
                 "\"temp_raw\":%.2f,\"temp_filtered\":%.2f,\"humidity\":%.2f,"
                 "\"tilt_angle\":%.2f,\"accel_g\":%.2f,"
                 "\"lock_state\":%d,\"alarm_type\":%d,\"buzzer_on\":%d"
                 "},\"method\":\"thing.event.property.post\"}",
                 g_offline_msg_id, APP_ALIYUN_MQTT_VERSION,
                 mon_json_num(t.temp_raw), mon_json_num(t.temp_filtered), mon_json_num(t.humidity),
                 mon_json_num(t.tilt_angle), mon_json_num(t.accel_g),
                 t.lock_state, t.alarm_type, t.buzzer_on);
    if (n > 0 && (size_t)n < sizeof(payload)) {
        printf("[coldchain/pub][offline][%d] %s\r\n", n, payload);
    }
}

void app_monitor_task(void *arg)
{
    int tick = 0;
    const int report_div = APP_REPORT_PERIOD_MS / APP_TICK_MS;
    (void)arg;

    printf("%s task start: tick=%dms sample=%dms report=%dms\r\n",
           LOG_TAG, APP_TICK_MS, APP_SAMPLE_DIV * APP_TICK_MS, APP_REPORT_PERIOD_MS);

    while (1) {
        handle_key0();
        if ((tick % APP_SAMPLE_DIV) == 0) {
            monitor_sample();
        }
        monitor_outputs(tick);
        if (tick > 0 && (tick % report_div) == 0 && !iot_mqtt_is_connected()) {
            print_offline_telemetry();
        }
        tick++;
        osDelay(APP_TICK_MS);
    }
}

void app_monitor_get_telemetry(app_telemetry_t *out)
{
    if (out == NULL) {
        return;
    }
    sh_lock();
    *out = g_sh.tel;
    sh_unlock();
}

void app_monitor_get_thresholds(app_thresholds_t *out)
{
    if (out == NULL) {
        return;
    }
    sh_lock();
    *out = g_sh.th;
    sh_unlock();
}

int app_monitor_cmd_lock(int cmd_lock_state)
{
    if (cmd_lock_state != APP_CMD_LOCK_REARM && cmd_lock_state != APP_CMD_LOCK_UNLOCK) {
        return -1;
    }
    sh_lock();
    g_sh.pending_lock_cmd = cmd_lock_state;
    sh_unlock();
    return 0;
}

int app_monitor_cmd_buzzer(int cmd_buzzer)
{
    if (cmd_buzzer != APP_CMD_BUZZER_MUTE && cmd_buzzer != APP_CMD_BUZZER_TEST) {
        return -1;
    }
    sh_lock();
    g_sh.pending_buzzer_cmd = cmd_buzzer;
    sh_unlock();
    return 0;
}

int app_monitor_set_temp_min(double v)
{
    int ret = 0;
    if (!isfinite(v) || v < APP_TEMP_LIMIT_MIN || v > APP_TEMP_LIMIT_MAX) {
        return -1;
    }
    sh_lock();
    if (v >= g_sh.th.temp_max) {
        ret = -2; /* 下限必须小于上限 */
    } else {
        g_sh.th.temp_min = v;
    }
    sh_unlock();
    return ret;
}

int app_monitor_set_temp_max(double v)
{
    int ret = 0;
    if (!isfinite(v) || v < APP_TEMP_LIMIT_MIN || v > APP_TEMP_LIMIT_MAX) {
        return -1;
    }
    sh_lock();
    if (v <= g_sh.th.temp_min) {
        ret = -2;
    } else {
        g_sh.th.temp_max = v;
    }
    sh_unlock();
    return ret;
}

int app_monitor_set_tilt_max(double v)
{
    if (!isfinite(v) || v < APP_TILT_LIMIT_MIN || v > APP_TILT_LIMIT_MAX) {
        return -1;
    }
    sh_lock();
    g_sh.th.tilt_max = v;
    sh_unlock();
    return 0;
}

int app_monitor_consume_report_flag(void)
{
    int flag;
    sh_lock();
    flag = g_sh.report_flag;
    g_sh.report_flag = 0;
    sh_unlock();
    return flag;
}

void app_monitor_debug_inject(int enable)
{
    g_debug_inject = enable ? 1 : 0;
    printf("%s debug inject %s\r\n", LOG_TAG, enable ? "ON" : "OFF");
}