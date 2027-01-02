/*
 * app_main.c — 智能冷链/精密物品运输监测仪 固件入口（e_shell 案例注册）
 *
 * 与厂商案例保持同一风格：
 *   - 通过 APP_FEATURE_INIT 注册 shell 命令 `e coldchain`
 *   - isAutoRun=1：开机后自动以非阻塞线程运行（监测仪上电即工作）
 *   - 串口(USART1, 115200) 输入 `e coldchain` 可再次启动（已运行时为阻塞等待 ctrl+c）
 *   - 另提供 `e_shell` 调试命令：coldchain_debug / coldchain_net（见 README）
 */
#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "app_monitor.h"
#include "audio_service.h"
#include "e_shell_list.h"
#include "iot_mqtt.h"
#include "provision_service.h"
#include "voice_drv.h"

/* ========================================================================= */
/* 案例入口：初始化传感器/状态机，启动 MQTT 线程，随后阻塞运行监测循环          */
/* ========================================================================= */
static void ColdChainEntry(void)
{
    printf("\r\n========== coldchain monitor start ==========\r\n");

    if (app_monitor_init() != 0) {
        printf("[coldchain] app_monitor_init failed, check I2C1 devices\r\n");
        return;
    }

    uint32_t now_ms = app_monitor_now_ms();
    if (audio_service_init(now_ms) == 0) {
        (void)audio_service_play_prompt(VOICE_ID_BOOT);
    } else {
        printf("[coldchain] audio service unavailable\r\n");
    }
    if (provision_service_init(now_ms) != 0) {
        printf("[coldchain] Wi-Fi config unavailable, running offline\r\n");
    } else if (!provision_service_has_config()) {
        if (provision_service_start(now_ms) != 0) {
            printf("[coldchain] provisioning start failed\r\n");
        }
    } else if (provision_service_boot_connect(now_ms) != 0) {
        printf("[coldchain] Wi-Fi startup failed, running offline\r\n");
    }
    if (iot_mqtt_start() != 0) {
        printf("[coldchain] iot_mqtt_start failed, running offline\r\n");
    }
    printf("[coldchain] thresholds: T[%.1f, %.1f]C tilt_max=%.1f deg, report=%dms\r\n",
           APP_TEMP_MIN_DEFAULT, APP_TEMP_MAX_DEFAULT, APP_TILT_MAX_DEFAULT, APP_REPORT_PERIOD_MS);
    printf("[coldchain] shell: e coldchain_debug (inject demo data), use NFC Text to unlock\r\n");

    /* 永不返回；ctrl+c 触发 RunExample 终止线程并调用 ColdChainExit */
    app_monitor_task(NULL);
}

static void ColdChainExit(void)
{
    iot_mqtt_stop();
    if (!app_monitor_mqtt_idle()) {
        printf("[coldchain] MQTT shutdown pending; dependencies retained\r\n");
        return;
    }
    audio_service_deinit();
    provision_service_stop();
    app_monitor_deinit();
    printf("[coldchain] stopped\r\n");
}

/* ========================================================================= */
/* 调试命令：无实物传感器时注入演示数据（高温/撞击/倾倒循环），便于串口验收      */
/* ========================================================================= */
static void ColdChainDebugCmd(void)
{
    static int s_enabled = 0;
    s_enabled = !s_enabled;
    app_monitor_debug_inject(s_enabled);
    printf("[coldchain] debug inject %s\r\n", s_enabled ? "ON" : "OFF");
}

static void ColdChainNetCmd(void)
{
    app_telemetry_t t;
    app_monitor_get_telemetry(&t);
    printf("[coldchain] mqtt=%s state=%d alarm=%d buzzer=%d T=%.2f TF=%.2f H=%.1f tilt=%.1f acc=%.2fg\r\n",
           iot_mqtt_is_connected() ? "ONLINE" : "OFFLINE",
           t.lock_state, t.alarm_type, t.buzzer_on,
           t.temp_raw, t.temp_filtered, t.humidity, t.tilt_angle, t.accel_g);
    (void)iot_mqtt_publish_now();
}

static void ColdChainVoiceCmd(void)
{
    static int s_next_id = 0;
    if (voice_drv_play(s_next_id) == 0) {
        printf("[coldchain] voice test id=%d\r\n", s_next_id);
        s_next_id = (s_next_id + 1) % VOICE_ID_COUNT;
    } else {
        printf("[coldchain] voice not ready\r\n");
    }
}

/* ========================================================================= */
/* 注册到 e_shell（e/example 命令列表）                                        */
/* ========================================================================= */
static void ColdChainReg(void)
{
    struct E_SHELL_T task;

    /*
     * 厂商 e_shell_list.c:18-23 在链表为空时插入首个节点会直接 return，
     * 不会检查 isAutoRun；因此先注册 coldchain_debug 和 coldchain_net，
     * 最后注册 coldchain，使其走追加分支从而在上电时自动以非阻塞线程启动。
     */
    memset(&task, 0, sizeof(task));
    snprintf(task.shellCmd, sizeof(task.shellCmd), "coldchain_debug");
    snprintf(task.describe, sizeof(task.describe), "Toggle demo data injection");
    task.entryTask = ColdChainDebugCmd;
    task.exitTask = NULL;
    task.stackSize = 4096;
    task.isAutoRun = 0;
    task.isNoBlock = 1;
    AddNewExampleShellCmd(&task);

    memset(&task, 0, sizeof(task));
    snprintf(task.shellCmd, sizeof(task.shellCmd), "coldchain_net");
    snprintf(task.describe, sizeof(task.describe), "Print telemetry and publish now");
    task.entryTask = ColdChainNetCmd;
    task.exitTask = NULL;
    task.stackSize = 4096;
    task.isAutoRun = 0;
    task.isNoBlock = 1;
    AddNewExampleShellCmd(&task);

    memset(&task, 0, sizeof(task));
    snprintf(task.shellCmd, sizeof(task.shellCmd), "coldchain_voice");
    snprintf(task.describe, sizeof(task.describe), "Cycle WM8978 voice prompts");
    task.entryTask = ColdChainVoiceCmd;
    task.exitTask = NULL;
    task.stackSize = 4096;
    task.isAutoRun = 0;
    task.isNoBlock = 1;
    AddNewExampleShellCmd(&task);

    memset(&task, 0, sizeof(task));
    snprintf(task.shellCmd, sizeof(task.shellCmd), "coldchain");
    snprintf(task.describe, sizeof(task.describe), "Cold-chain transport monitor");
    task.entryTask = ColdChainEntry;
    task.exitTask = ColdChainExit;
    task.stackSize = (uint16_t)(E_SHELL_STACK_SIZE); /* 截断为 0 时 e_shell_list.c 使用默认 E_SHELL_STACK_SIZE(64KB) */
    task.isAutoRun = 1; /* 上电自动运行 */
    task.isNoBlock = 0;
    AddNewExampleShellCmd(&task);
}

APP_FEATURE_INIT(ColdChainReg);
