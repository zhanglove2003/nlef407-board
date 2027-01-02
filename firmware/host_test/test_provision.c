/* Host-only C99 checks, no board headers, devices, or network. */
#include <stdio.h>
#include <string.h>

#include "nfc_ndef.h"
#include "provisioning.h"

static int g_pass, g_fail;

static void check(int ok, const char *name, int line)
{
    if (ok) ++g_pass;
    else ++g_fail;
    printf("  [%s] %3d %s\n", ok ? "PASS" : "FAIL", line, name);
}

#define CHECK(name, expr) check(!!(expr), name, __LINE__)

static void test_ndef(void)
{
    uint8_t b[NFC_USER_BYTES];
    nfc_rec_type_t t;
    char uri[64], text[64];
    int n = nfc_ndef_build_setup(b, sizeof(b));
    CHECK("setup layout", n == 23 && b[0] == 3 && b[2] == 0xd1 && b[5] == 85 && !b[6] && b[22] == 0xfe);
    CHECK("setup parse", !nfc_ndef_parse(b, n, &t, uri, 64, NULL, 0) && t == NFC_REC_SETUP_URI &&
          !strcmp(uri, "nlef407://setup"));
    CHECK("setup not consumed", !nfc_ndef_is_unlock_only(b, 64));
    CHECK("small buffer", nfc_ndef_build_setup(b, n - 1) == NFC_ERR_CAP);
    n = nfc_ndef_build_text(b, 64, NFC_UNLOCK_TOKEN);
    CHECK("token record", n > 0 && !nfc_ndef_parse(b, 64, &t, NULL, 0, text, 64) &&
          t == NFC_REC_UNLOCK_TOKEN && !strcmp(text, NFC_UNLOCK_TOKEN));
    CHECK("token unlock", nfc_ndef_match_unlock_token(b, 64) && nfc_ndef_is_unlock_only(b, 64));
    b[n - 1] = 0;
    CHECK("broken terminator rejected", !nfc_ndef_match_unlock_token(b, 64));
    const uint8_t raw[] = "x" NFC_UNLOCK_TOKEN "y";
    CHECK("legacy substring", nfc_ndef_match_unlock_token(raw, sizeof(raw)) &&
          !nfc_ndef_is_unlock_only(raw, sizeof(raw)));
    CHECK("raw token", nfc_ndef_is_unlock_only((const uint8_t *)NFC_UNLOCK_TOKEN, sizeof(NFC_UNLOCK_TOKEN)));
    n = nfc_ndef_build_text(b, 64, "x" NFC_UNLOCK_TOKEN);
    CHECK("not substring in TLV", !nfc_ndef_match_unlock_token(b, n));
    const char *url = "https://local.test/console?d=one";
    n = nfc_ndef_build_console(b, 64, url);
    CHECK("console parse", n > 0 && !nfc_ndef_parse(b, n, &t, uri, 64, NULL, 0) &&
          t == NFC_REC_CONSOLE_URI && !strcmp(uri, url) && !nfc_ndef_is_unlock_only(b, n));
    CHECK("userinfo blocked", nfc_ndef_build_console(b, 64, "https://a:b@host/console") < 0);
    memset(uri + strlen(url), 97, 57 - strlen(url));
    uri[56] = 0;
    CHECK("exact 64", nfc_ndef_build_console(b, 64, uri) == 64 && b[63] == 0xfe);
    uri[56] = 97; uri[57] = 0;
    CHECK("over 64", nfc_ndef_build_console(b, 64, uri) == NFC_ERR_TOO_LONG);
    CHECK("truncated", nfc_ndef_parse(b, 63, &t, NULL, 0, NULL, 0) == NFC_ERR_FMT);
}

typedef struct {
    uint8_t data[256];
    int writes, reads, crossed, fail_at, corrupt_read;
} memory_t;

static int mem_read(void *ctx, uint16_t addr, uint8_t *buf, size_t len)
{
    memory_t *m = ctx;
    if (addr + len > 256) return -1;
    memcpy(buf, m->data + addr, len);
    if (++m->reads == m->corrupt_read) buf[4] ^= 1;
    return 0;
}

static int mem_write(void *ctx, uint16_t addr, const uint8_t *buf, size_t len)
{
    memory_t *m = ctx;
    if (addr + len > 256 || ++m->writes == m->fail_at) return -1;
    if ((addr % 8) + len > 8) ++m->crossed;
    for (size_t i = 0; i < len; ++i) m->data[(addr & ~7u) + ((addr + i) & 7)] = buf[i];
    return 0;
}

static void test_store(void)
{
    memory_t m = {0};
    cfg_store_io_t io = {mem_read, mem_write, &m};
    wifi_cfg_t cfg = {"first", "", 3, 99}, got;
    CHECK("empty", cfg_store_load(&io, &got) == CFG_ERR_EMPTY);
    CHECK("first save", !cfg_store_save(&io, &cfg) && m.writes == 14 && m.reads == 5);
    CHECK("first load", !cfg_store_load(&io, &got) && got.seq == 1 && got.flags == 3 &&
          !strcmp(got.ssid, cfg.ssid) && !got.pwd[0]);
    int writes = m.writes;
    CHECK("same record skips write", cfg_store_save(&io, &cfg) == CFG_OK && m.writes == writes &&
          !cfg_store_load(&io, &got) && got.seq == 1);
    cfg.seq = UINT32_MAX;
    cfg.ssid[6] = 1; /* Bytes after the terminator do not belong to the credentials. */
    cfg.pwd[1] = 1;
    CHECK("ignore caller sequence and padding", cfg_store_save(&io, &cfg) == CFG_OK &&
          m.writes == writes && !cfg_store_load(&io, &got) && got.seq == 1);
    memset(cfg.ssid, 97, CFG_SSID_MAX);
    memset(cfg.pwd, 98, CFG_PWD_MAX);
    CHECK("max lengths", !cfg_store_save(&io, &cfg) && !cfg_store_load(&io, &got) &&
          !strcmp(got.ssid, cfg.ssid) && !strcmp(got.pwd, cfg.pwd) && got.seq == 2);
    CHECK("slot locations", m.data[8] == 1 && m.data[120] == 2 && !m.crossed);
    memory_t saved = m;
    CHECK("repeat with two valid slots", cfg_store_save(&io, &cfg) == CFG_OK && m.writes == saved.writes);
    cfg.pwd[CFG_PWD_MAX - 1] ^= 1;
    CHECK("pwd change rotates to slot zero", !cfg_store_save(&io, &cfg) && m.writes > saved.writes &&
          m.data[8] == 3 && m.data[120] == 2 && !cfg_store_load(&io, &got) && got.seq == 3 &&
          !strcmp(got.pwd, cfg.pwd));
    cfg.pwd[CFG_PWD_MAX - 1] ^= 1;
    cfg.ssid[CFG_SSID_MAX - 1] ^= 1;
    m = saved;
    CHECK("SSID change advances sequence", !cfg_store_save(&io, &cfg) && !cfg_store_load(&io, &got) &&
          got.seq == 3 && !strcmp(got.ssid, cfg.ssid));
    cfg.ssid[CFG_SSID_MAX - 1] ^= 1;
    m = saved;
    m.data[109] ^= 1; /* Older slot is invalid, newest still matches. */
    CHECK("skip with damaged older slot", !cfg_store_save(&io, &cfg) && m.writes == saved.writes &&
          !cfg_store_load(&io, &got) && got.seq == 2);
    cfg.flags ^= 1; /* Force a real commit for recovery and fault injection below. */
    CHECK("flags change restores damaged slot", !cfg_store_save(&io, &cfg) && m.data[8] == 3 &&
          m.data[120] == 2 && !cfg_store_load(&io, &got) && got.seq == 3 && got.flags == cfg.flags);
    int intact = 1;
    for (int i = 1; i <= 15; ++i) {
        m = saved;
        m.fail_at = m.writes + i;
        if (!cfg_store_save(&io, &cfg) || cfg_store_load(&io, &got) || got.seq != 2) intact = 0;
    }
    CHECK("interrupted writes retain active slot", intact);
    m = saved;
    m.data[122] ^= 1;
    CHECK("bad newest falls back", !cfg_store_load(&io, &got) && got.seq == 1);
    CHECK("fallback record also skips", !cfg_store_save(&io, &got) && m.writes == saved.writes);
    m.data[109] ^= 1;
    CHECK("both invalid", cfg_store_load(&io, &got) == CFG_ERR_EMPTY);
    m = saved;
    m.corrupt_read = m.reads + 3;
    CHECK("verify read failure", cfg_store_save(&io, &cfg) == CFG_ERR_VERIFY);
    CHECK("bad verify preserves previous boot record", !cfg_store_load(&io, &got) && got.seq == 2);
    CHECK("logical erase", !cfg_store_erase(&io) && cfg_store_load(&io, &got) == CFG_ERR_EMPTY);
}

static char resp[5000];
static int html_flag;
static int http(portal_ctx_t *p, const char *method, const char *path, const char *body, uint32_t now)
{
    size_t n;
    int rc = portal_handle(p, method, path, body, body ? strlen(body) : 0, now, resp, sizeof(resp), &n, &html_flag);
    return rc > 0 && n == strlen(resp) ? rc : -1;
}

static void test_portal(void)
{
    portal_ctx_t p;
    portal_init(&p, 0, 1000);
    CHECK("home", http(&p, "GET", "/", NULL, 0) == 200 && html_flag && strstr(resp, "viewport") &&
          strstr(resp, "/scan") && strstr(resp, "/connect") && strstr(resp, "/status") &&
          strstr(resp, "Cache-Control: no-store") && strstr(resp, "Connection: close"));
    const char *page = strstr(resp, "\r\n\r\n");
    CHECK("page size", page && strlen(page + 4) >= 2048 && strlen(page + 4) <= 3072);
    portal_ap_t ap = {"<script>", -55, 2, 6};
    portal_set_scan_result(&p, &ap, 1, 123);
    strcpy(ap.ssid, "updated");
    portal_set_scan_result(&p, &ap, 1, 5122);
    CHECK("scan cached and escaped", http(&p, "GET", "/scan", NULL, 5122) == 200 && !html_flag &&
          !strstr(resp, "<script>") && strstr(resp, "\\u003cscript\\u003e") && strstr(resp, "scan_ts\":123"));
    portal_set_scan_result(&p, &ap, 1, 5123);
    CHECK("cache expires", http(&p, "GET", "/scan", NULL, 5123) == 200 && strstr(resp, "updated"));
    CHECK("UTF8/open", !portal_validate_credentials("网络", ""));
    CHECK("forbidden bytes", portal_validate_credentials("a\nb", "") < 0 &&
          portal_validate_credentials("a", "\\") < 0 && portal_validate_credentials("a", "\"") < 0);
    char large[2050];
    memset(large, 32, 2049); large[2049] = 0;
    const char *bad[] = {
        "{\"ssid\":\"\",\"pwd\":\"\"}",
        "{\"ssid\":\"bad;\",\"pwd\":\"\"}",
        "{\"ssid\":\"ok\",\"pwd\":\"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\"}",
        "{\"ssid\":\"a\",\"ssid\":\"b\",\"pwd\":\"\"}",
        large
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        CHECK("invalid body", http(&p, "POST", "/connect", bad[i], 5200) == 400 &&
              strstr(resp, "error_code\":1") && !p.trial_pending);
    }
    const char *good = "{\"ssid\":\"test\",\"pwd\":\"example\"}";
    CHECK("trial accepted", http(&p, "POST", "/connect", good, 5300) == 202 && p.trial_pending &&
          p.trial_stage == 1 && !strcmp(p.trial_ssid, "test") && !strcmp(p.trial_pwd, "example") &&
          strstr(resp, "job_id") && !strstr(resp, "example"));
    CHECK("busy", http(&p, "POST", "/connect", good, 5300) == 409);
    CHECK("status", http(&p, "GET", "/status", NULL, 5400) == 200 && strstr(resp, "trial_connect") &&
          strstr(resp, "wifi_connected") && strstr(resp, "ip") && strstr(resp, "internet_ok") &&
          strstr(resp, "cloud_ok") && strstr(resp, "error_code"));
    CHECK("redirect", http(&p, "GET", "/generate_204", NULL, 5400) == 302 &&
          strstr(resp, "Location: http://192.168.4.1/"));
    CHECK("method", http(&p, "PUT", "/connect", NULL, 5400) == 405);
    CHECK("session expiry", !portal_session_expired(&p, 6399) && portal_session_expired(&p, 6400));
    portal_init(&p, 0, 1000);
    const char *browser = "{\"password\":\"\",\"ssid\":\"browser\"}";
    CHECK("browser contract", http(&p, "POST", "/connect", browser, 1) == 202 &&
          !strcmp(p.trial_ssid, "browser") && !*p.trial_pwd);
    portal_init(&p, 0, 1000);
    size_t short_len = 0;
    CHECK("no trial before response fits", portal_handle(&p, "POST", "/connect", good, strlen(good),
          1, resp, 32, &short_len, &html_flag) < 0 && !p.trial_pending && !short_len);
    uint8_t query[] = {42, 37, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 97, 0, 0, 1, 0, 1};
    uint8_t answer[512], ip[] = {192, 168, 4, 1};
    size_t n;
    CHECK("DNS A", portal_dns_response(query, sizeof(query), answer, 512, &n) == 1 && n == 35 &&
          !memcmp(answer, query, 2) && answer[2] == 0x85 && !answer[3] && !memcmp(answer + n - 4, ip, 4));
    CHECK("short DNS", portal_dns_response(query, 14, answer, 512, &n) < 0);
    query[16] = 28;
    CHECK("DNS AAAA ignored", !portal_dns_response(query, sizeof(query), answer, 512, &n) && !n);
}

typedef struct {
    wifi_cfg_t stored;
    int opens, closes, starts, linked, save_fail, nfc_fail, checks, pending, close_busy;
} mock_t;

static int load(void *x, wifi_cfg_t *cfg)
{
    *cfg = ((mock_t *)x)->stored;
    return cfg->ssid[0] ? 0 : -1;
}

static int save(void *x, const wifi_cfg_t *cfg)
{
    mock_t *m = x;
    if (m->save_fail) return -1;
    m->stored = *cfg;
    return 0;
}

static int open_ap(void *x, const char *s, const char *pwd)
{
    mock_t *m = x;
    ++m->opens;
    return s && pwd ? m->pending : -1;
}

static int close_ap(void *x)
{
    mock_t *m = x;
    ++m->closes;
    return m->close_busy ? -1 : 0;
}
static int linked(void *x) { return ((mock_t *)x)->linked; }
static int nfc(void *x) { return ((mock_t *)x)->nfc_fail; }
static int offline(void *x) { ++((mock_t *)x)->checks; return -1; }

static int start(void *x, const char *s, const char *pwd)
{
    ++((mock_t *)x)->starts;
    return s && pwd ? 0 : -1;
}

static int get_ip(void *x, char *ip, size_t cap)
{
    snprintf(ip, cap, "%s", linked(x) == 1 ? "0.0.0.0" : "192.168.1.2");
    return 0;
}

static void test_provisioning(void)
{
    mock_t m = {0};
    prov_ops_t ops = { .ctx = &m, .ap_open = open_ap, .ap_close = close_ap,
        .cfg_load = load, .cfg_save = save, .sta_connect = start, .sta_get_ip = get_ip,
        .sta_is_connected = linked, .internet_check = offline, .cloud_check = offline,
        .nfc_write_console = nfc };
    prov_ctx_t p;
    prov_init(&p, &ops, 0);
    CHECK("first boot", !p.has_valid_cfg && p.stage == PROV_IDLE);
    CHECK("enter", !prov_enter(&p, 0, "setup", "testonly") && p.stage == PROV_PORTAL);
    CHECK("invalid denied", prov_submit(&p, ";", "", 1) < 0 && p.stage == PROV_PORTAL);
    CHECK("submit", !prov_submit(&p, "home", "", 2) && p.stage == PROV_TRIAL_CONNECT);
    prov_tick(&p, 3);
    m.linked = 1;
    prov_tick(&p, 4);
    CHECK("no IP no save", !p.wifi_connected && m.starts == 1 && !m.stored.seq);
    m.linked = 2;
    prov_tick(&p, 5);
    CHECK("linked with IP", p.wifi_connected && p.stage == PROV_PERSIST && !p.has_valid_cfg);
    prov_tick(&p, 6);
    CHECK("persisted", p.has_valid_cfg && !strcmp(m.stored.ssid, "home") && p.stage == PROV_NFC_UPDATE);
    prov_tick(&p, 7);
    CHECK("done", p.stage == PROV_DONE && !p.nfc_failed && m.closes == 1);
    prov_tick(&p, 8);
    CHECK("offline still saved", m.checks == 2 && !p.internet_ok && !p.cloud_ok && !p.error_code &&
          p.stage == PROV_DONE && m.stored.seq == 1);
    prov_init(&p, &ops, 100);
    CHECK("reload", p.has_valid_cfg && !strcmp(p.current_cfg.ssid, "home"));
    prov_enter(&p, 101, "setup", "testonly");
    prov_submit(&p, "other", "", 102);
    m.linked = 0;
    prov_tick(&p, 103);
    prov_tick(&p, 15102);
    CHECK("timeout preserves", p.stage == PROV_FAILED && p.error_code == 3 && p.ap_active &&
          !strcmp(p.current_cfg.ssid, "home") && !strcmp(m.stored.ssid, "home"));
    m.linked = 2; m.save_fail = 1;
    prov_submit(&p, "other", "", 15103);
    prov_tick(&p, 15104);
    prov_tick(&p, 15105);
    CHECK("save failure preserves", p.stage == PROV_FAILED && p.error_code == 6 &&
          !strcmp(p.current_cfg.ssid, "home") && !strcmp(m.stored.ssid, "home"));
    m.save_fail = 0; m.nfc_fail = 1;
    prov_submit(&p, "other", "", 15106);
    prov_tick(&p, 15107);
    prov_tick(&p, 15108);
    prov_tick(&p, 15109);
    CHECK("NFC best effort", p.stage == PROV_DONE && p.nfc_failed && !p.error_code &&
          !strcmp(m.stored.ssid, "other"));
    prov_enter(&p, 16000, "setup", "testonly");
    prov_activity(&p, 17000);
    prov_tick(&p, 616999);
    CHECK("active", p.stage == PROV_PORTAL);
    prov_tick(&p, 617000);
    CHECK("idle closes", p.stage == PROV_IDLE && m.closes == 3);
    m.pending = 1;
    prov_enter(&p, UINT32_MAX - 10, "setup", "testonly");
    prov_tick(&p, 4990);
    CHECK("AP timeout across wrap", p.stage == PROV_FAILED && !p.ap_active && p.error_code == 6);

    /* Shutdown must poll the original AP until the adapter acknowledges CLOSE. */
    m.pending = 0;
    m.close_busy = 1;
    CHECK("shutdown setup", !prov_enter(&p, 5000, "setup", "testonly"));
    CHECK("busy close owns AP", prov_exit(&p) == -PORTAL_ERR_BUSY && p.ap_closing && p.ap_active);
    CHECK("no trial while closing", prov_submit(&p, "other", "", 5001) == -PORTAL_ERR_BUSY);
    CHECK("no reopen while closing", prov_enter(&p, 5002, "setup", "testonly") == -PORTAL_ERR_BUSY);
    m.close_busy = 0;
    CHECK("delayed close completes", !prov_exit(&p) && !p.ap_active && !p.ap_closing && p.stage == PROV_IDLE);
    int closed = m.closes;
    CHECK("exit idempotent", !prov_exit(&p) && m.closes == closed);
}

int main(void)
{
    test_ndef();
    test_store();
    test_portal();
    test_provisioning();
    printf("==== SUMMARY: PASS=%d FAIL=%d ====\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
