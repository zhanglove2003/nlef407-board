/*
 * algo_core.c — 纯算法核心实现（无 OHOS 依赖）
 * 与 tools/algo_ref.py 中的 Python 参考实现逐行对应。
 */
#include "algo_core.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* N=5 滑动平均                                                               */
/* ------------------------------------------------------------------------- */
void algo_movavg_init(algo_movavg_t *ma)
{
    if (ma == NULL) {
        return;
    }
    algo_movavg_reset(ma);
}

void algo_movavg_reset(algo_movavg_t *ma)
{
    if (ma == NULL) {
        return;
    }
    memset(ma, 0, sizeof(*ma));
}

double algo_movavg_push(algo_movavg_t *ma, double sample)
{
    double sum = 0.0;
    int i;

    if (ma == NULL) {
        return sample;
    }

    /* 环形写入：窗口未满时追加，满后覆盖最旧样本 */
    ma->buf[ma->idx] = sample;
    ma->idx = (ma->idx + 1) % ALGO_FILTER_N;
    if (ma->count < ALGO_FILTER_N) {
        ma->count++;
    }

    /* 每次按 buf[0..count-1] 重新求和，避免长期运行时的浮点误差累积 */
    for (i = 0; i < ma->count; i++) {
        sum += ma->buf[i];
    }
    return sum / (double)ma->count;
}

/* ------------------------------------------------------------------------- */
/* 三轴加速度度量                                                             */
/* ------------------------------------------------------------------------- */
void algo_accel_metrics(double ax, double ay, double az, algo_accel_t *out)
{
    double abs_pitch;
    double abs_roll;
    double pitch_den;
    double roll_den;

    if (out == NULL) {
        return;
    }

    out->ax = ax;
    out->ay = ay;
    out->az = az;
    out->accel_g = sqrt(ax * ax + ay * ay + az * az);

    /* 重力矢量在静态下的分解：
     *   pitch = atan2(ax, sqrt(ay^2 + az^2))
     *   roll  = atan2(ay, sqrt(ax^2 + az^2)) */
    pitch_den = sqrt(ay * ay + az * az);
    roll_den = sqrt(ax * ax + az * az);

    out->pitch = atan2(ax, pitch_den) * 180.0 / ALGO_PI;
    out->roll = atan2(ay, roll_den) * 180.0 / ALGO_PI;

    abs_pitch = fabs(out->pitch);
    abs_roll = fabs(out->roll);
    out->tilt_angle = (abs_pitch > abs_roll) ? abs_pitch : abs_roll;
}

int algo_is_impact(double accel_g, double high_g, double low_g)
{
    if (accel_g > high_g) {
        return 1;
    }
    if (accel_g < low_g) {
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* 倾斜连续越界计数                                                           */
/* ------------------------------------------------------------------------- */
void algo_tilt_init(algo_tilt_t *t)
{
    if (t == NULL) {
        return;
    }
    t->over_count = 0;
}

int algo_tilt_update(algo_tilt_t *t, double tilt_angle, double tilt_max, int confirm_count)
{
    if (t == NULL) {
        return 0;
    }
    if (confirm_count < 1) {
        confirm_count = 1;
    }

    if (tilt_angle > tilt_max) {
        if (t->over_count < 1000000) { /* 防止长期越界溢出 */
            t->over_count++;
        }
    } else {
        t->over_count = 0; /* 一旦回到阈值内，连续计数清零（防误报） */
    }

    return (t->over_count >= confirm_count) ? 1 : 0;
}

/* ------------------------------------------------------------------------- */
/* 告警类型判定                                                               */
/* ------------------------------------------------------------------------- */
int algo_classify_alarm(double temp_filtered, double humidity,
                        int tilt_confirmed, double accel_g,
                        double temp_min, double temp_max,
                        double humi_min, double humi_max,
                        double tilt_max,
                        double impact_high_g, double impact_low_g)
{
    (void)tilt_max; /* 倾斜是否越界已由 algo_tilt_update 确认，这里只取确认结果 */

    /* 1) 剧烈撞击优先级最高 */
    if (algo_is_impact(accel_g, impact_high_g, impact_low_g)) {
        return ALGO_ALARM_IMPACT;
    }
    /* 2) 倾倒（连续 N 次越界已确认） */
    if (tilt_confirmed) {
        return ALGO_ALARM_TILT;
    }
    /* 3) 温度超限（使用滤波后的温度，避免单点毛刺误报） */
    if (temp_filtered < temp_min || temp_filtered > temp_max) {
        return ALGO_ALARM_TEMP;
    }
    /* 4) 湿度超限 */
    if (humidity < humi_min || humidity > humi_max) {
        return ALGO_ALARM_HUMI;
    }
    return ALGO_ALARM_NONE;
}