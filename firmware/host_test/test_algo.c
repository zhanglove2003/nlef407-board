/*
 * test_algo.c — 主机侧算法自检（不依赖任何 OpenHarmony 头文件）
 *
 * 编译（Windows/Linux/macOS 任一带 C99 编译器的环境）：
 *   gcc -std=c99 -Wall -Wextra -O0 -I../algo test_algo.c ../algo/algo_core.c ../algo/aliyun_auth.c -lm -o test_algo
 *   ./test_algo
 *
 * 期望值来自 tools/algo_ref.py 生成的 firmware/host_test/expected_cases.md，
 * 浮点误差容限 1e-5（展示保留 6 位小数）。全部通过返回 0，否则返回 1。
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "algo_core.h"
#include "aliyun_auth.h"

static int g_pass = 0;
static int g_fail = 0;

static void check_close(const char *name, double got, double exp, double tol)
{
    double diff = fabs(got - exp);
    if (diff <= tol) {
        g_pass++;
        printf("  [PASS] %-28s got=%.6f exp=%.6f\n", name, got, exp);
    } else {
        g_fail++;
        printf("  [FAIL] %-28s got=%.6f exp=%.6f diff=%.9f\n", name, got, exp, diff);
    }
}

static void check_int(const char *name, int got, int exp)
{
    if (got == exp) {
        g_pass++;
        printf("  [PASS] %-28s got=%d exp=%d\n", name, got, exp);
    } else {
        g_fail++;
        printf("  [FAIL] %-28s got=%d exp=%d\n", name, got, exp);
    }
}

static void check_str(const char *name, const char *got, const char *exp)
{
    if (strcmp(got, exp) == 0) {
        g_pass++;
        printf("  [PASS] %-28s len=%u\n", name, (unsigned)strlen(got));
    } else {
        g_fail++;
        printf("  [FAIL] %-28s\n    got=%s\n    exp=%s\n", name, got, exp);
    }
}

static void test_movavg(void)
{
    static const double in[] = {25.0, 26.5, 24.8, 30.2, 22.0, 25.0, 24.0, 40.0, 24.5, 24.5};
    static const double exp_f[] = {25.000000, 25.750000, 25.433333, 26.625000, 25.700000,
                                   25.700000, 25.200000, 28.240000, 27.100000, 27.600000};
    static const int exp_c[] = {1, 2, 3, 4, 5, 5, 5, 5, 5, 5};
    algo_movavg_t ma;
    char label[64];
    int i;

    printf("\n== 1. N=5 moving average ==\n");
    algo_movavg_init(&ma);
    for (i = 0; i < (int)(sizeof(in) / sizeof(in[0])); i++) {
        double y = algo_movavg_push(&ma, in[i]);
        printf("  step %2d raw=%.2f count=%d filtered=%.6f\n", i + 1, in[i], ma.count, y);
        snprintf(label, sizeof(label), "movavg[%d] filtered", i + 1);
        check_close(label, y, exp_f[i], 1e-5);
        snprintf(label, sizeof(label), "movavg[%d] count", i + 1);
        check_int(label, ma.count, exp_c[i]);
    }
}

static void test_accel(void)
{
    static const struct { const char *name; double ax, ay, az; double g, pitch, roll, tilt; int impact; } c[] = {
        {"level",        0.0,        0.0,  1.0,         1.0,       0.0,     0.0,     0.0,     0},
        {"pitch+30",     0.5,        0.0,  0.8660254,   1.0,    30.0,     0.0,    30.0,     0},
        {"roll-30",      0.0,       -0.5,  0.8660254,   1.0,     0.0,   -30.0,    30.0,     0},
        {"3-axis",       0.3,        0.4,  0.8,         0.943398, 18.5420, 25.0873, 25.0873, 0},
        {"impact 2.6g",  0.0,        0.0,  2.6,         2.6,      0.0,     0.0,     0.0,     1},
        {"freefall 0.2g",0.0,        0.0,  0.2,         0.2,      0.0,     0.0,     0.0,     1},
        {"edge 2.2g",    0.0,        0.0,  2.2,         2.2,      0.0,     0.0,     0.0,     0},
        {"tilt45",       0.70710678, 0.0,  0.70710678,  1.0,     45.0,     0.0,    45.0,     0},
    };
    int i;
    char label[64];

    printf("\n== 2. accel metrics ==\n");
    for (i = 0; i < (int)(sizeof(c) / sizeof(c[0])); i++) {
        algo_accel_t m;
        algo_accel_metrics(c[i].ax, c[i].ay, c[i].az, &m);
        printf("  %-14s accel=%.6f pitch=%.4f roll=%.4f tilt=%.4f impact=%d\n",
               c[i].name, m.accel_g, m.pitch, m.roll, m.tilt_angle,
               algo_is_impact(m.accel_g, ALGO_IMPACT_HIGH_G, ALGO_IMPACT_LOW_G));
        snprintf(label, sizeof(label), "%s accel_g", c[i].name);
        check_close(label, m.accel_g, c[i].g, 1e-5);
        snprintf(label, sizeof(label), "%s pitch", c[i].name);
        check_close(label, m.pitch, c[i].pitch, 1e-3);
        snprintf(label, sizeof(label), "%s roll", c[i].name);
        check_close(label, m.roll, c[i].roll, 1e-3);
        snprintf(label, sizeof(label), "%s tilt_angle", c[i].name);
        check_close(label, m.tilt_angle, c[i].tilt, 1e-3);
        snprintf(label, sizeof(label), "%s impact", c[i].name);
        check_int(label, algo_is_impact(m.accel_g, ALGO_IMPACT_HIGH_G, ALGO_IMPACT_LOW_G), c[i].impact);
    }
}

static void test_tilt(void)
{
    static const double seq[] = {20.0, 40.0, 40.0, 36.0, 35.0, 40.0, 40.0, 40.0, 10.0};
    static const int exp[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    algo_tilt_t t;
    char label[64];
    int i;

    printf("\n== 3. tilt consecutive over-count (tilt_max=35, confirm=3) ==\n");
    algo_tilt_init(&t);
    for (i = 0; i < (int)(sizeof(seq) / sizeof(seq[0])); i++) {
        int c = algo_tilt_update(&t, seq[i], 35.0, 3);
        printf("  step %d tilt=%.1f over_count=%d confirmed=%d\n", i + 1, seq[i], t.over_count, c);
        snprintf(label, sizeof(label), "tilt step %d", i + 1);
        check_int(label, c, exp[i]);
    }
}

static void test_alarm(void)
{
    static const struct {
        const char *name; double tf, hu; int tiltc; double ag;
        double tmin, tmax, hmin, hmax; int exp;
    } c[] = {
        {"normal 25C",           25.0, 50.0, 0, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_NONE},
        {"temp low edge 2.0",     2.0, 50.0, 0, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_NONE},
        {"temp high edge 30.0",  30.0, 50.0, 0, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_NONE},
        {"temp low 1.9",          1.9, 50.0, 0, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_TEMP},
        {"temp high 30.1",       30.1, 50.0, 0, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_TEMP},
        {"humi low 19.9",        25.0, 19.9, 0, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_HUMI},
        {"impact 2.3g",          25.0, 50.0, 0, 2.3,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_IMPACT},
        {"freefall 0.25g",       25.0, 50.0, 0, 0.25, 2.0, 30.0, 20.0, 90.0, ALGO_ALARM_IMPACT},
        {"tilt confirmed",       25.0, 50.0, 1, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_TILT},
        {"temp+tilt -> tilt",    35.0, 50.0, 1, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_TILT},
        {"temp+humi -> temp",    35.0, 10.0, 0, 1.0,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_TEMP},
        {"impact+tilt -> impact",35.0, 10.0, 1, 2.5,  2.0, 30.0, 20.0, 90.0, ALGO_ALARM_IMPACT},
    };
    int i;

    printf("\n== 4. alarm classification priority ==\n");
    for (i = 0; i < (int)(sizeof(c) / sizeof(c[0])); i++) {
        int got = algo_classify_alarm(c[i].tf, c[i].hu, c[i].tiltc, c[i].ag,
                                      c[i].tmin, c[i].tmax, c[i].hmin, c[i].hmax,
                                      35.0, ALGO_IMPACT_HIGH_G, ALGO_IMPACT_LOW_G);
        printf("  %-24s alarm_type=%d\n", c[i].name, got);
        check_int(c[i].name, got, c[i].exp);
    }
}

static void test_auth(void)
{
    char hex[65];
    char client_id[160];
    char username[160];
    char password[96];
    char host[128];
    int ret;

    printf("\n== 5. SHA-256 / HMAC-SHA256 / Aliyun auth (dummy triples) ==\n");
    algo_sha256_hex((const uint8_t *)"abc", 3, hex);
    check_str("sha256(abc)", hex,
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    algo_hmac_sha256_hex((const uint8_t *)"Jefe", 4,
                         (const uint8_t *)"what do ya want for nothing?", 28, hex);
    check_str("hmac rfc4231 tc2", hex,
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

    ret = aliyun_build_mqtt_auth("a1TESTKEY000", "coldchain_test01",
                                 "dummy_device_secret_for_host_test_only", "2524608000000", "cn-shanghai",
                                 client_id, sizeof(client_id), username, sizeof(username),
                                 password, sizeof(password), host, sizeof(host));
    check_int("aliyun_build_mqtt_auth ret", ret, 0);
    check_str("clientId", client_id,
              "coldchain_test01|securemode=3,signmethod=hmacsha256,timestamp=2524608000000|");
    check_str("username", username, "coldchain_test01&a1TESTKEY000");
    check_str("password", password, "9cf3fb267785f4e2192fbfff65d5404fedf84fe4012506c590244a31f9307d5b");
    check_str("mqttHost", host, "a1TESTKEY000.iot-as-mqtt.cn-shanghai.aliyuncs.com");
}

int main(void)
{
    printf("==== coldchain algo host_test (algo_core.h ALGO_FILTER_N=%d) ====\n", ALGO_FILTER_N);
    test_movavg();
    test_accel();
    test_tilt();
    test_alarm();
    test_auth();
    printf("\n==== SUMMARY: PASS=%d FAIL=%d ====\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}