/*
 * algo_core.h — 纯算法核心（不依赖 OpenHarmony / HDF 任何头文件）
 *
 * 该模块只依赖 C 标准库（math.h / string.h），可在 PC 主机侧直接编译自检
 * （见 firmware/host_test/test_algo.c），也可被设备端 app_monitor.c 直接调用。
 *
 * 公式约定（与 tools/algo_ref.py 保持逐行一致，修改任何一处必须同步另一处）：
 *   1) 滑动平均：N=5，窗口未满时对已有样本取均值，窗口满后覆盖最旧样本；
 *      每次对窗口内 count 个样本按 buf[0..count-1] 顺序求和再除以 count（避免增量求和的误差累积）。
 *   2) 合加速度：accel_g = sqrt(ax^2 + ay^2 + az^2)            （单位 g）
 *   3) 倾角：pitch = atan2(ax, sqrt(ay^2+az^2)) * 180 / PI
 *            roll  = atan2(ay, sqrt(ax^2+az^2)) * 180 / PI
 *            tilt_angle = max(|pitch|, |roll|)                  （单位 °）
 *   4) 撞击：accel_g > 2.2 或 accel_g < 0.3
 *   5) 倾斜确认：tilt_angle > tilt_max 连续 3 次采样才确认倾倒（500ms 周期）
 *   6) 告警类型优先级：4 撞击 > 3 倾倒 > 1 温度 > 2 湿度 > 0 无
 */
#ifndef ALGO_CORE_H
#define ALGO_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 通用配置（可由 app_config.h 在本头文件之前覆盖） ---- */
#ifndef ALGO_FILTER_N
#define ALGO_FILTER_N 5
#endif

#ifndef ALGO_PI
#define ALGO_PI 3.14159265358979323846
#endif

#ifndef ALGO_IMPACT_HIGH_G
#define ALGO_IMPACT_HIGH_G 2.2
#endif

#ifndef ALGO_IMPACT_LOW_G
#define ALGO_IMPACT_LOW_G 0.3
#endif

#ifndef ALGO_TILT_CONFIRM_COUNT
#define ALGO_TILT_CONFIRM_COUNT 3
#endif

/* 告警类型（与物模型 alarm_type 严格一致） */
#define ALGO_ALARM_NONE   0
#define ALGO_ALARM_TEMP   1
#define ALGO_ALARM_HUMI   2
#define ALGO_ALARM_TILT   3
#define ALGO_ALARM_IMPACT 4

/* ---------- N=5 滑动平均滤波 ---------- */
typedef struct {
    double buf[ALGO_FILTER_N]; /* 环形窗口 */
    int count;                 /* 已填充样本数 0..N */
    int idx;                   /* 下一个写入位置 */
} algo_movavg_t;

void algo_movavg_init(algo_movavg_t *ma);
void algo_movavg_reset(algo_movavg_t *ma);
/* 压入一个原始样本，返回当前滤波值（均值） */
double algo_movavg_push(algo_movavg_t *ma, double sample);

/* ---------- 三轴加速度度量 ---------- */
typedef struct {
    double ax;         /* g */
    double ay;         /* g */
    double az;         /* g */
    double accel_g;    /* 合加速度 sqrt(ax^2+ay^2+az^2)，单位 g */
    double pitch;      /* °，绕 Y 轴（X 轴倾角） */
    double roll;       /* °，绕 X 轴（Y 轴倾角） */
    double tilt_angle; /* max(|pitch|, |roll|)，单位 ° */
} algo_accel_t;

void algo_accel_metrics(double ax, double ay, double az, algo_accel_t *out);
/* 返回 1 表示发生剧烈撞击（>high_g 或 <low_g），0 表示正常 */
int algo_is_impact(double accel_g, double high_g, double low_g);

/* ---------- 倾斜连续越界计数 ---------- */
typedef struct {
    int over_count; /* 连续越界次数 */
} algo_tilt_t;

void algo_tilt_init(algo_tilt_t *t);
/* 每个采样周期调用一次；返回 1 表示已连续 confirm_count 次越界（确认倾倒） */
int algo_tilt_update(algo_tilt_t *t, double tilt_angle, double tilt_max, int confirm_count);

/* ---------- 告警类型判定（按优先级返回 ALGO_ALARM_*） ---------- */
int algo_classify_alarm(double temp_filtered, double humidity,
                        int tilt_confirmed, double accel_g,
                        double temp_min, double temp_max,
                        double humi_min, double humi_max,
                        double tilt_max,
                        double impact_high_g, double impact_low_g);

#ifdef __cplusplus
}
#endif

#endif /* ALGO_CORE_H */