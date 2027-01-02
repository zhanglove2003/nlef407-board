#ifndef PROVISION_SERVICE_H
#define PROVISION_SERVICE_H

#include <stddef.h>
#include <stdint.h>
#include "wifi_manager.h"

typedef struct {
    int stage;           /* prov_stage_t */
    int active;          /* AP session owns Wi-Fi, including start/teardown */
    int wifi_connected;  /* STA associated with an IPv4 address */
    char ip[16];
    int internet_ok;     /* 1 reachable, 0 offline or untested */
    int cloud_ok;        /* MQTT connected */
    int error_code;      /* portal_err_t */
    char ap_ssid[33];
    char ap_ip[16];      /* bound portal IPv4, empty until ready and after exit */
    char ap_password[17]; /* session only, local display; never log or publish */
} provision_status_t;

/* Initialize after board drivers; re-arm only after a previous stop completed. */
int provision_service_init(uint32_t now_ms);
int provision_service_boot_connect(uint32_t now_ms);
int provision_service_connected(void); /* ready for MQTT, not a provisional link */
int provision_service_wait_connected(uint32_t timeout_ms);
void provision_service_tick(uint32_t now_ms); /* monitor task: never waits for I/O */
int provision_service_start(uint32_t now_ms);
/* Idempotent, bounded wait. A timeout retains ownership: check completion
 * before releasing drivers. The worker may remain alive but dormant. */
void provision_service_stop(void);
int provision_service_stopping(void); /* shutdown latched until successful init */
int provision_service_stop_complete(void); /* 1: stopped and drained, or never initialized */
int provision_service_active(void);
void provision_service_get_status(provision_status_t *out);
const wifi_cfg_t *provision_service_config(void); /* borrowed until next successful save */
int provision_service_has_config(void);
int provision_service_nfc_restore(uint32_t now_ms);
/* Nonblocking. Zero means queued/merged, NOT authorization to unlock. */
int provision_service_nfc_request_signoff(uint32_t now_ms);
/* Single consumer; read once: 1 verified clear, -1 failure, 0 absent/pending.
 * A subsequent navigation write failure does not undo a verified clear. */
int provision_service_nfc_signoff_result(void);

#endif /* PROVISION_SERVICE_H */
