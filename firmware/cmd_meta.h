/* 控制台下行元数据与回执；时间为单调毫秒，调用方负责串行访问去重环。 */
#ifndef CMD_META_H
#define CMD_META_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CMD_OK                 0
#define CMD_ERR_ARG            (-1)
#define CMD_ID_MAX_LEN         32
#define CMD_DEFAULT_TTL_MS     10000
#define CMD_DEDUP_SLOTS        8
#define CMD_DEDUP_WINDOW_MS    30000

/* accepted 仅用于延迟执行；duplicate 不覆盖首次终态。timeout 是沿用原 ID 的租约事件，
 * 自然到期 (4,0)，报警抢占 (4,5)；报警中收到新人工命令则拒绝 (2,5)。 */
enum {
    CMD_RESULT_ACCEPTED = 0,
    CMD_RESULT_APPLIED = 1,
    CMD_RESULT_REJECTED = 2,
    CMD_RESULT_EXPIRED = 3,
    CMD_RESULT_TIMEOUT = 4,
    CMD_RESULT_DUPLICATE = 5
};

enum {
    CMD_REASON_NONE = 0,
    CMD_REASON_UNSUPPORTED = 1,
    CMD_REASON_INVALID_VALUE = 2,
    CMD_REASON_STALE_VERSION = 3,
    CMD_REASON_EXPIRED = 4,
    CMD_REASON_PREEMPTED_BY_ALARM = 5,
    CMD_REASON_BUSY = 6,
    CMD_REASON_NO_TRACK = 7,
    CMD_REASON_STREAM_UNAVAILABLE = 8
};

int cmd_meta_valid_id(const char *s);
int cmd_meta_valid_track_id(const char *s);
int cmd_meta_valid_ttl(int ttl);
int cmd_meta_valid_manual_timeout(int ms);
int cmd_meta_valid_volume(int v);
int cmd_meta_valid_music(int m);
int cmd_meta_valid_temp(double v);
int cmd_meta_valid_tilt(double v);

/* 截止时即过期；比较双方相距须小于 2^31 ms。 */
int cmd_meta_deadline_passed(uint32_t now_ms, uint32_t start_ms, uint32_t ttl_ms);
uint32_t cmd_meta_remaining(uint32_t now_ms, uint32_t start_ms, uint32_t ttl_ms);

typedef struct {
    char ids[CMD_DEDUP_SLOTS][CMD_ID_MAX_LEN + 1];
    uint32_t ts[CMD_DEDUP_SLOTS];
    uint8_t count;
    uint8_t next;
} cmd_dedup_t;

void cmd_dedup_init(cmd_dedup_t *d);
/* 1=重复（不续窗），0=新命令并登记；缺失或空 ID 不登记，非法 ID 返回 -1。 */
int cmd_dedup_check(cmd_dedup_t *d, const char *cmd_id, uint32_t now_ms);
/* 跳过重复检查，强制写入一个有效 ID。 */
int cmd_dedup_force_add(cmd_dedup_t *d, const char *cmd_id, uint32_t now_ms);

typedef struct {
    char cmd_id[CMD_ID_MAX_LEN + 1];
    uint32_t recv_ms;
    uint32_t ttl_ms;
    int32_t state_version; /* 0 不校验 */
    int has_lock, lock_value;
    int has_buzzer, buzzer;
    int has_temp_max;
    double temp_max;
    int has_temp_min;
    double temp_min;
    int has_tilt_max;
    double tilt_max;
    int has_led, led;
    int has_fan, fan;
    int has_manual_timeout, manual_timeout_ms;
    int has_music, music;
    char track_id[CMD_ID_MAX_LEN + 1];
    int has_track_id;
    int has_volume, volume;
} cmd_meta_t;

void cmd_meta_reset(cmd_meta_t *c);
int cmd_meta_has_action(const cmd_meta_t *c);
/* 云端必须有动作及可用于设备回执的 cmd_id；动作值交监测任务判定。 */
int cmd_meta_valid_cloud_action(const cmd_meta_t *c);
/* 把本次命令合并到当前阈值后整体校验；非法时三个输出均为原值。 */
int cmd_meta_validate_thresholds(const cmd_meta_t *c, double cur_min, double cur_max, double cur_tilt,
                                 double *out_min, double *out_max, double *out_tilt);

typedef struct {
    char cmd_id[CMD_ID_MAX_LEN + 1];
    uint8_t result;
    uint8_t reason;
} cmd_ack_t;

void cmd_ack_set(cmd_ack_t *a, const char *cmd_id, int result, int reason);

#ifdef __cplusplus
}
#endif

#endif /* CMD_META_H */
