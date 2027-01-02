/* Deterministic two-thread shutdown tests. Build with -pthread -I. -Ihost_test/stubs_prov;
 * include the real service and shell so static dispatch and exit paths are exercised. */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "../provision_service.c"
#include "../app_main.c"

static int pass, fail;
#define CHECK(name, expr) do { if (expr) { ++pass; } else { ++fail; printf("FAIL: %s (line %d)\n", name, __LINE__); } } while (0)

/* The worker advances to its next checkpoint only when the main thread asks.
 * The simulated tick count also lets us cross the 32-bit wrap in one test. */
static pthread_t main_id, thread;
static pthread_mutex_t service_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int awake, quit, created;
static int hold_admission;
static uint32_t now;
static uint32_t resume_after;
static void (*worker_fn)(void *);

static void checkpoint(void)
{
    pthread_mutex_lock(&gate);
    awake = 0;
    pthread_cond_signal(&cv);
    while (!awake && !quit) pthread_cond_wait(&cv, &gate);
    int done = quit;
    pthread_mutex_unlock(&gate);
    if (done) pthread_exit(NULL);
}

static void *host_worker(void *arg)
{
    worker_fn(arg);
    return NULL;
}

static void step(void)
{
    pthread_mutex_lock(&gate);
    awake = 1;
    if (!created) {
        if (!worker_fn || pthread_create(&thread, NULL, host_worker, NULL)) abort();
        created = 1;
    }
    pthread_cond_signal(&cv);
    while (awake) pthread_cond_wait(&cv, &gate);
    pthread_mutex_unlock(&gate);
}

uint32_t osKernelGetTickCount(void) { return now; }
uint32_t osKernelGetTickFreq(void) { return 1000; }
uint32_t osKernelGetSysTimerCount(void) { return now + 1; }
void osDelay(uint32_t ticks)
{
    if (pthread_equal(pthread_self(), main_id)) {
        now += ticks;
        if (resume_after && (resume_after -= ticks) == 0) step();
    } else checkpoint();
}
osMutexId_t osMutexNew(void *attr) { (void)attr; return &service_lock; }
int osMutexAcquire(osMutexId_t mutex, uint32_t timeout)
{
    return timeout ? pthread_mutex_lock(mutex) : pthread_mutex_trylock(mutex);
}
int osMutexRelease(osMutexId_t mutex)
{
    int hold = hold_admission && g.sta_owned && !pthread_equal(pthread_self(), main_id);
    int rc = pthread_mutex_unlock(mutex);
    if (hold) {
        hold_admission = 0;
        checkpoint();
    }
    return rc;
}
void *osThreadNew(void (*fn)(void *), void *arg, const osThreadAttr_t *attr)
{
    (void)arg; (void)attr;
    if (worker_fn) abort(); /* Re-init must reuse the resident worker. */
    worker_fn = fn;
    return &thread;
}

static int opens, closes, connects, clears, writes, probes, monitor_init, monitor_deinit;
static int close_busy, hold_connect, hold_clear, stop_in_restore, restore_pending;
/* Model the adapter's single outstanding OPEN/TRIAL: a queued CLOSE cannot
 * acknowledge until that work has completed. No host sockets or ESP calls. */
static int delayed_open, pending_open, pending_trial, ap_up, sta_up;
static int hold_disconnect, disconnects, delayed_disconnect, late_ap_close;
static int start_trial(void *ctx, const char *ssid, const char *pwd)
{
    (void)ctx; (void)ssid; (void)pwd;
    pending_trial = 1;
    return 0;
}
static int trial_up(void *ctx) { (void)ctx; return sta_up; }
static int trial_ip(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    return wifi_mgr_get_ip(out, cap);
}
static int save_trial(void *ctx, const wifi_cfg_t *cfg) { (void)ctx; (void)cfg; return 0; }
static const wifi_cfg_t saved = {.ssid = "host-only"};
static int open_ap(void *ctx, const char *ssid, const char *pwd)
{
    (void)ctx; (void)ssid; (void)pwd;
    ++opens;
    if (delayed_open) {
        pending_open = 1;
        return 1;
    }
    ap_up = 1;
    return 0;
}
int wifi_mgr_ap_is_open(void) { return ap_up; }
int wifi_mgr_ap_close(void)
{
    if (!late_ap_close) ap_up = 0;
    return 0;
}
static int close_ap_stub(void *ctx)
{
    (void)ctx;
    ++closes;
    if (close_busy || pending_open || pending_trial) return -1;
    return wifi_mgr_ap_close();
}
int wifi_mgr_init(void) { return 0; }
const wifi_cfg_t *wifi_mgr_config(void) { return &saved; }
void wifi_mgr_fill_prov_ops(prov_ops_t *ops, void *ctx)
{
    *ops = (prov_ops_t){.ap_open = open_ap, .ap_close = close_ap_stub, .ctx = ctx,
        .sta_connect = start_trial, .sta_is_connected = trial_up, .sta_get_ip = trial_ip, .cfg_save = save_trial};
}
int wifi_mgr_connect(const char *ssid, const char *pwd, uint32_t ms)
{
    (void)ssid; (void)pwd; (void)ms;
    ++connects;
    if (hold_connect) checkpoint();
    sta_up = 1;
    return 0;
}
int wifi_mgr_get_ip(char *out, size_t cap)
{
    ++probes;
    return snprintf(out, cap, "192.0.2.1") < 0 ? -1 : 0;
}
int wifi_mgr_ap_ip(char *out, size_t cap) { (void)out; (void)cap; return -1; }
int wifi_mgr_is_connected(void) { return sta_up; }
int wifi_mgr_internet_check(void) { return -1; }
int wifi_mgr_cloud_check(void) { return 0; }
int wifi_mgr_scan(portal_ap_t *out, size_t cap, size_t *n)
{
    (void)out; (void)cap; *n = 0; return 0;
}
int EspWifiStaDisconnect(void)
{
    ++disconnects;
    if (hold_disconnect) checkpoint();
    if (!delayed_disconnect) sta_up = 0;
    return 0;
}
int EspWifiApGetInfo(esp_ap_info *info) { (void)info; return -1; }
int sensor_drv_nfc_clear_record(void)
{
    ++clears;
    if (hold_clear) checkpoint();
    return 0;
}
int sensor_drv_nfc_write_record(const uint8_t *data, size_t len)
{
    (void)data; (void)len;
    ++writes;
    if (stop_in_restore) {
        provision_service_stop();
        restore_pending = !provision_service_stop_complete();
    }
    return 0;
}

void iot_mqtt_stop(void) {}
int iot_mqtt_start(void) { return 0; }
int iot_mqtt_is_connected(void) { return 0; }
int iot_mqtt_publish_now(void) { return 0; }
int app_monitor_init(void) { ++monitor_init; return 0; }
void app_monitor_deinit(void) { ++monitor_deinit; }
static int mqtt_busy, audio_deinit;
/* Stub only the monitor ownership handoff. MQTT SDK cleanup and its worker
 * lifetime are tested separately, not by this simulated monitor. */
void app_monitor_mqtt_end(void) { mqtt_busy = 0; }
int app_monitor_mqtt_idle(void) { return !mqtt_busy; }
uint32_t app_monitor_now_ms(void) { return now; }
void app_monitor_task(void *arg) { (void)arg; }
void app_monitor_debug_inject(int enabled) { (void)enabled; }
void app_monitor_get_telemetry(app_telemetry_t *out) { memset(out, 0, sizeof(*out)); }
int audio_service_init(uint32_t stamp) { (void)stamp; return 0; }
void audio_service_deinit(void) { ++audio_deinit; }
int audio_service_play_prompt(int id) { (void)id; return 0; }
int voice_drv_play(int id) { (void)id; return 0; }

static void test_initial_state(void)
{
    CHECK("no uninitialized owner", provision_service_stop_complete() && !provision_service_stopping());
    provision_service_stop();
    CHECK("stop before init", provision_service_stop_complete());
}

static void test_close_timeout(void)
{
    now = UINT32_MAX - 10000u;
    CHECK("init", provision_service_init(now) == 0);
    CHECK("start", provision_service_start(now) == 0);
    close_busy = 1;
    step(); /* listener unavailable */
    now += 5000u;
    step(); /* AP close busy */
    CHECK("close attempted", opens == 1 && closes == 1);
    uint32_t start = now;
    provision_service_stop();
    CHECK("stop timeout", now - start == CLOSE_LIMIT_MS && !provision_service_stop_complete());
    CHECK("stop latched", provision_service_stopping() && !g.boot_running && !g.retry_pending);
    provision_status_t status;
    provision_service_get_status(&status);
    CHECK("clear AP display", !status.ap_ssid[0] && !status.ap_ip[0] && !status.ap_password[0]);
    CHECK("no reinit during close", provision_service_init(now) == -1);
    start = now;
    ColdChainExit();
    CHECK("bounded stop", now - start >= CLOSE_LIMIT_MS && now - start <= 2 * CLOSE_LIMIT_MS + 40);
    CHECK("retain sensors on timeout", monitor_deinit == 0);
    CHECK("busy owns radio", provision_service_active());
    ColdChainEntry();
    CHECK("no driver reuse until close", !monitor_init && !monitor_deinit);
    step();
    CHECK("retry only close", closes == 2 && !connects && opens == 1);
    CHECK("still incomplete", !provision_service_stop_complete());
}

static void test_late_close(void)
{
    int before = writes;
    close_busy = 0;
    step();
    CHECK("late close acknowledged", !provision_service_active() && closes == 3);
    CHECK("no late STA restore", !connects && !g.boot_running && !g.retry_pending);
    CHECK("no late NFC restore", writes == before);
    CHECK("late completion", provision_service_stop_complete() && provision_service_stopping());
    provision_service_stop();
    CHECK("second stop is idle", provision_service_stop_complete());
}

static void test_exit_race(void)
{
    CHECK("reject boot", provision_service_boot_connect(now) == -1);
    CHECK("reject signoff", provision_service_nfc_request_signoff(now) == -1);
    CHECK("reject restore", provision_service_nfc_restore(now) == -1);
    CHECK("reject AP", provision_service_start(now) == -1);
    provision_service_tick(now + PROV_REOPEN_DELAY_MS);
    step();
    CHECK("quiescent worker", !connects && !clears && opens == 1);
}

static void test_inflight_boot(void)
{
    ColdChainEntry(); /* Previous shell timed out; drain retained monitor before init. */
    CHECK("reinit released retained monitor", monitor_deinit == 1 && monitor_init == 1);
    CHECK("rearm", !provision_service_stop_complete() && !provision_service_stopping());
    hold_connect = 1;
    step();
    CHECK("one admitted STA operation", connects == 1 && g.boot_running);
    CHECK("queue signoff during connect", !provision_service_nfc_request_signoff(now));
    CHECK("queue AP during connect", !provision_service_start(now));
    provision_service_stop();
    CHECK("stop waits on in-flight boot", !provision_service_stop_complete());
    CHECK("no restart of busy boot", provision_service_boot_connect(now) == -1);
    CHECK("cancel queues", !g.signoff_pending && !g.retry_pending && !g.boot_running);
    hold_connect = 0;
    step();
    CHECK("discard stale boot result", !probes && !provision_service_connected());
    CHECK("disconnect late boot", !wifi_mgr_is_connected() && disconnects == 1);
    CHECK("no queued AP/signoff after boot", opens == 1 && !clears && provision_service_stop_complete());
}

static void test_inflight_nfc(void)
{
    CHECK("restart for signoff", !provision_service_init(now));
    hold_clear = 1;
    int before = writes;
    CHECK("queue signoff", !provision_service_nfc_request_signoff(now));
    step();
    provision_service_stop();
    CHECK("in-flight signoff retains sensors", clears == 1 && !provision_service_stop_complete());
    hold_clear = 0;
    step();
    CHECK("no follow-on NFC write", writes == before && !provision_service_nfc_signoff_result());
    CHECK("signoff drained", provision_service_stop_complete());
    CHECK("restart for restore", !provision_service_init(now));
    stop_in_restore = 1;
    CHECK("external restore admitted", !provision_service_nfc_restore(now));
    stop_in_restore = 0;
    CHECK("restore retains resources until return", restore_pending && provision_service_stop_complete());
}

static void test_stop_at_boot_admission(void)
{
    CHECK("boot before connect", !provision_service_init(now) && !provision_service_boot_connect(now));
    int before = connects, drops = disconnects;
    hold_admission = 1;
    step(); /* exactly after admission unlock, before the blocking adapter */
    CHECK("no call yet", connects == before && g.worker_busy && g.sta_owned);
    provision_service_stop();
    CHECK("admission held", !provision_service_stop_complete());
    hold_disconnect = 1;
    step();
    CHECK("late connection draining", sta_up && disconnects == drops + 1 && !provision_service_stop_complete());
    CHECK("not published", !provision_service_connected() && provision_service_init(now) != 0);
    hold_disconnect = 0;
    step();
    CHECK("late success released", !wifi_mgr_is_connected() && provision_service_stop_complete());
}

static void test_idle_sta_stop(void)
{
    CHECK("idle boot", !provision_service_init(now) && !provision_service_boot_connect(now));
    step();
    CHECK("idle link owned", provision_service_connected() && sta_up && !g.worker_busy);
    delayed_disconnect = 1;
    provision_service_stop();
    step();
    CHECK("disconnect queued is not down", sta_up && !provision_service_stop_complete());
    delayed_disconnect = 0;
    sta_up = 0; /* asynchronous adapter acknowledgement */
    step();
    CHECK("idle link released", provision_service_stop_complete() && !provision_service_connected());
}

static void test_queued_radio_jobs(void)
{
    delayed_open = 1;
    CHECK("new OPEN", !provision_service_init(now) && !provision_service_start(now));
    step();
    CHECK("OPEN queued", pending_open && !ap_up);
    provision_service_stop();
    step();
    CHECK("waiting for OPEN", g.closing && !provision_service_stop_complete());
    delayed_open = pending_open = 0;
    ap_up = late_ap_close = 1; /* late OPEN; CLOSE submission is not link-down */
    step();
    CHECK("AP still closing", ap_up && !provision_service_stop_complete());
    late_ap_close = 0;
    step();
    CHECK("late AP released", !ap_up && !sta_up && provision_service_stop_complete());

    CHECK("new TRIAL", !provision_service_init(now) && !provision_service_start(now));
    step();
    CHECK("trial submitted", !prov_submit(&server.prov, "test-only", "", now));
    step();
    CHECK("TRIAL queued", pending_trial && ap_up && !sta_up);
    provision_service_stop();
    step();
    CHECK("waiting for TRIAL", g.closing && !provision_service_stop_complete());
    pending_trial = 0;
    sta_up = hold_disconnect = 1;
    step();
    CHECK("late TRIAL closing", !ap_up && sta_up && !provision_service_stop_complete());
    hold_disconnect = 0;
    step();
    CHECK("late TRIAL released", !ap_up && !sta_up && provision_service_stop_complete());
}

static void test_committed_stop(void)
{
    CHECK("start portal to commit", !provision_service_init(now) && !provision_service_start(now));
    step();
    CHECK("submit committed trial", !prov_submit(&server.prov, "test-only", "", now));
    step();
    CHECK("commit pending", pending_trial && ap_up);
    pending_trial = 0;
    sta_up = 1;
    step(); /* trial IP */
    step(); /* persist */
    step(); /* NFC + DONE grace */
    CHECK("committed link up", server.prov.stage == PROV_DONE && sta_up);
    int drops = disconnects;
    provision_service_stop();
    step();
    CHECK("committed link discarded", disconnects == drops + 1 && !sta_up && !ap_up);
    CHECK("no recovery after stop", provision_service_stop_complete() && !g.boot_running && !g.retry_pending);
}

static void test_stop_before_retry(void)
{
    CHECK("restart for retry", !provision_service_init(now));
    lock();
    g.have_config = 0; /* Simulate an unconfigured device. */
    unlock();
    CHECK("AP for timeout", !provision_service_start(now));
    step();
    now += PROV_SESSION_MAX_MS;
    provision_service_tick(now);
    step();
    CHECK("timeout normally queues retry", g.retry_pending);
    int before = opens;
    provision_service_stop();
    now += PROV_REOPEN_DELAY_MS;
    provision_service_tick(now);
    step();
    CHECK("no retry after stop", !g.retry_pending && !g.boot_running && before == opens);
    CHECK("no response after stop", provision_service_wait_connected(100) == -1);
    CHECK("restart for queued portal", !provision_service_init(now) && !provision_service_start(now));
    provision_service_stop();
    step();
    CHECK("queued portal cancelled", opens == before && provision_service_stop_complete());
    ColdChainExit();
    CHECK("completed exit releases monitor", monitor_deinit == 2);
}

static void test_shell_grace(void)
{
    CHECK("restart for grace", !provision_service_init(now) && !provision_service_start(now));
    step(); /* Real worker still in the AP loop at the start of stop. */
    int before = monitor_deinit;
    uint32_t start = now;
    resume_after = CLOSE_LIMIT_MS + 40u; /* CLOSE ack arrives during shell grace. */
    ColdChainExit();
    CHECK("second bounded wait", now - start == CLOSE_LIMIT_MS + 40u);
    CHECK("release after ack", provision_service_stop_complete() && monitor_deinit == before + 1);
}

static void test_mqtt_pending(void)
{
    CHECK("restart for MQTT", !provision_service_init(now) && !provision_service_start(now));
    int sensors = monitor_deinit, audio = audio_deinit;
    mqtt_busy = 1;
    ColdChainExit();
    CHECK("MQTT pending fences new work", provision_service_stopping() && provision_service_start(now) == -1);
    ColdChainEntry();
    CHECK("MQTT retains dependencies", audio_deinit == audio && monitor_deinit == sensors);
    app_monitor_mqtt_end();
    ColdChainEntry();
    CHECK("deferred release after MQTT", audio_deinit == audio + 1 && monitor_deinit == sensors + 1);
    ColdChainExit();
    CHECK("final shell stop", provision_service_stop_complete());
}

int main(void)
{
    main_id = pthread_self();
    test_initial_state();
    test_close_timeout();
    test_late_close();
    test_exit_race();
    test_inflight_boot();
    test_inflight_nfc();
    test_stop_at_boot_admission();
    test_idle_sta_stop();
    test_queued_radio_jobs();
    test_committed_stop();
    test_stop_before_retry();
    test_shell_grace();
    test_mqtt_pending();
    pthread_mutex_lock(&gate);
    quit = 1;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&gate);
    pthread_join(thread, NULL);
    printf("==== SUMMARY: PASS=%d FAIL=%d ====\n", pass, fail);
    return fail != 0;
}
