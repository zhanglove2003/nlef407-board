#include "portal.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* All SSIDs reach the DOM via Option/textContent/value, never as HTML. */
static const char PORTAL_HTML[] =
    "<!doctype html><html lang=\"zh-CN\"><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>NLEF407 配网</title><style>"
    "body{font:17px system-ui;background:#eff6f7;color:#123;margin:1em auto;padding:1em;max-width:26em}"
    "form{background:white;padding:1.1em;border-radius:1em}label{display:block}button,input,select{font:inherit;width:100%;padding:.65em;box-sizing:border-box;border:1px solid #abc;border-radius:.5em;margin:.4em 0 1em}"
    "button{color:white;background:#066;border:0}small{color:#456}#result{white-space:pre-line}</style>"
    "<h2>NLEF407 · 网络设置</h2><form id=\"form\">"
    "<label>附近的网络<select id=\"aps\"></select></label><button type=\"button\" id=\"refresh\">重新扫描</button>"
    "<label>Wi-Fi 名称<input id=\"ssid\" required maxlength=\"32\" autocapitalize=\"none\"></label>"
    "<label>密码<input id=\"pwd\" type=\"password\" maxlength=\"64\" autocomplete=\"off\"></label>"
    "<button>连接并保存</button><small>开放网络可留空。获取 IP 后才会保存配置。</small></form>"
    "<p id=\"result\" role=\"status\"></p><script>"
    "const el=id=>document.getElementById(id),list=el(\"aps\"),show=t=>el(\"result\").textContent=t;"
    "async function scan(){try{const r=await (await fetch(\"/scan\")).json();list.length=0;"
    "list.add(new Option(\"请选择或手动输入\",\"\"));for(const a of r.aps) list.add(new Option(a.ssid+\" (\"+a.rssi+\" dBm)\",a.ssid))}"
    "catch{show(\"扫描失败，请重试\")}}list.onchange=()=>el(\"ssid\").value=list.value;el(\"refresh\").onclick=scan;scan();"
    "async function poll(){try{const s=await (await fetch(\"/status\")).json();"
    "show(s.stage+\"  IP: \"+s.ip+\"  Internet: \"+s.internet_ok+\"  Cloud: \"+s.cloud_ok+\"  Error: \"+s.error_code);"
    "if(s.stage===\"trial_connect\")setTimeout(poll,1500)}catch{show(\"连接已中断，请检查设备状态\")}}"
    "el(\"form\").onsubmit=async e=>{e.preventDefault();try{const r=await fetch(\"/connect\",{method:\"POST\",headers:{\"Content-Type\":\"application/json\"},"
    "body:JSON.stringify({ssid:el(\"ssid\").value,password:el(\"pwd\").value})});"
    "if(r.status===202){el(\"pwd\").value=\"\";show(\"正在连接…\");poll()}else show(\"请求失败: \"+(await r.json()).error_code)}catch{show(\"请重试\")}};</script></html>";

void portal_init(portal_ctx_t *p, uint32_t now_ms, uint32_t session_timeout_ms)
{
    memset(p, 0, sizeof(*p));
    p->last_activity_ms = now_ms;
    p->session_timeout_ms = session_timeout_ms;
}

int portal_session_expired(const portal_ctx_t *p, uint32_t now_ms)
{
    return p && now_ms - p->last_activity_ms >= p->session_timeout_ms;
}

static int valid_utf8(const unsigned char *s)
{
    while (*s) {
        unsigned c = *s++;
        if (c < 128) continue;
        if (c < 0xc2 || c > 0xf4) return 0;
        if ((c == 0xe0 && *s < 0xa0) || (c == 0xed && *s >= 0xa0) ||
            (c == 0xf0 && *s < 0x90) || (c == 0xf4 && *s >= 0x90)) return 0;
        for (int n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3; n; --n) {
            if ((*s++ & 0xc0) != 0x80) return 0;
        }
    }
    return 1;
}

static int valid_field(const char *s, size_t max)
{
    if (!s) return 0;
    for (size_t i = 0; s[i]; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (i >= max || c < 32 || c == 127 || c == ';' || c == '"' || c == '\\') return 0;
    }
    return valid_utf8((const unsigned char *)s);
}

int portal_validate_credentials(const char *ssid, const char *pwd)
{
    return valid_field(ssid, CFG_SSID_MAX) && *ssid && valid_field(pwd, CFG_PWD_MAX)
               ? 0 : -PORTAL_ERR_INVALID_INPUT;
}

int portal_scan_due(const portal_ctx_t *p, uint32_t now_ms)
{
    return p && (!p->have_scan || now_ms - p->last_scan_ms >= PORTAL_SCAN_INTERVAL_MS);
}

void portal_set_scan_result(portal_ctx_t *p, const portal_ap_t *aps, size_t n, uint32_t now_ms)
{
    if (!portal_scan_due(p, now_ms) || (n && !aps)) return;
    p->ap_count = 0;
    for (size_t i = 0; i < n && p->ap_count < PORTAL_AP_MAX; ++i) {
        if (!aps[i].ssid[0] || !memchr(aps[i].ssid, 0, sizeof(aps[i].ssid)) ||
            !valid_utf8((const unsigned char *)aps[i].ssid)) continue;
        p->aps[p->ap_count++] = aps[i];
    }
    p->last_scan_ms = now_ms;
    p->have_scan = 1;
}

/* A bounded two-field object, not a substring search. Browser JSON.stringify sends
 * UTF-8 directly. Only escaped slash is needed: quotes, controls and backslashes are banned. */
typedef struct { const char *pos, *end; } input_t;

static int take(input_t *in, char c)
{
    while (in->pos < in->end && strchr(" \t\r\n", *in->pos)) ++in->pos;
    if (in->pos == in->end || *in->pos != c) return 0;
    ++in->pos;
    return 1;
}

static int string_field(input_t *in, char *out, size_t cap)
{
    if (!take(in, '"')) return 0;
    while (in->pos < in->end) {
        char c = *in->pos++;
        if (c == '"') {
            *out = 0;
            return 1;
        }
        if (c == '\\') {
            if (in->pos == in->end || *in->pos != '/') return 0;
            c = *in->pos++;
        }
        if (cap-- <= 1 || (unsigned char)c < 32) return 0;
        *out++ = c;
    }
    return 0;
}

static int credentials(const char *body, size_t n, char *ssid, char *pwd)
{
    if (!body || !n || n > PORTAL_BODY_MAX || memchr(body, 0, n)) return 0;
    input_t in = {body, body + n};
    int seen = 0;
    if (!take(&in, '{')) return 0;
    do {
        char key[12];
        if (!string_field(&in, key, sizeof(key)) || !take(&in, ':')) return 0;
        if (!strcmp(key, "ssid") && !(seen & 1)) {
            if (!string_field(&in, ssid, CFG_SSID_MAX + 1)) return 0;
            seen |= 1;
        } else if ((!strcmp(key, "pwd") || !strcmp(key, "password")) && !(seen & 2)) {
            if (!string_field(&in, pwd, CFG_PWD_MAX + 1)) return 0;
            seen |= 2;
        } else return 0;
    } while (take(&in, ','));
    if (seen != 3 || !take(&in, '}')) return 0;
    while (in.pos < in.end && strchr(" \t\r\n", *in.pos)) ++in.pos;
    return in.pos == in.end && portal_validate_credentials(ssid, pwd) == 0;
}

typedef struct { char *buf; size_t len, cap; int failed; } response_t;

static void append(response_t *r, const char *fmt, ...)
{
    va_list ap;
    if (r->failed) return;
    va_start(ap, fmt);
    int n = vsnprintf(r->buf + r->len, r->cap - r->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= r->cap - r->len) r->failed = 1;
    else r->len += (size_t)n;
}

static void quoted(response_t *r, const char *s, size_t n)
{
    append(r, "\"");
    while (n-- && *s) {
        unsigned char c = (unsigned char)*s++;
        if (c < 32 || strchr("\"\\<>&'", c)) append(r, "\\u%04x", (unsigned)c);
        else append(r, "%c", c);
    }
    append(r, "\"");
}

static void scan_json(response_t *r, const portal_ctx_t *p)
{
    append(r, "{\"aps\":[");
    for (size_t i = 0; i < p->ap_count; ++i) {
        const portal_ap_t *a = &p->aps[i];
        append(r, "%s{\"ssid\":", i ? "," : "");
        quoted(r, a->ssid, sizeof(a->ssid));
        append(r, ",\"rssi\":%d,\"auth\":%d,\"channel\":%d}", a->rssi, a->auth, a->channel);
    }
    append(r, "],\"scan_ts\":%lu}", (unsigned long)p->last_scan_ms);
}

static const char *boolean(int flag)
{
    return flag > 0 ? "true" : "false";
}

static void status_json(response_t *r, const portal_ctx_t *p)
{
    static const char *const stages[] = {"none", "trial_connect", "connected", "failed"};
    unsigned stage = (unsigned)p->trial_stage;
    append(r, "{\"stage\":\"%s\",\"wifi_connected\":%s,\"ip\":",
           stages[stage < 4 ? stage : 0], boolean(p->wifi_connected));
    quoted(r, p->ip, sizeof(p->ip));
    append(r, ",\"internet_ok\":%s,\"cloud_ok\":%s,\"error_code\":%d}",
           boolean(p->internet_ok), boolean(p->cloud_ok), p->trial_error);
}

int portal_handle(portal_ctx_t *p, const char *method, const char *path, const char *body,
                  size_t body_len, uint32_t now_ms, char *resp, size_t resp_cap,
                  size_t *resp_len, int *is_html)
{
    char ssid[CFG_SSID_MAX + 1], pwd[CFG_PWD_MAX + 1];
    int code = 200;
    const char *reason = "OK";
    response_t r = {resp, 0, resp_cap, 0};
    if (!p || !method || !path || !resp || !resp_cap || !resp_len || !is_html) return -1;
    *resp_len = 0;
    *is_html = 0;
    int get = !strcmp(method, "GET"), post = !strcmp(method, "POST");
    int home = !strcmp(path, "/"), scan = !strcmp(path, "/scan");
    int status = !strcmp(path, "/status"), connect = !strcmp(path, "/connect");
    if ((!get && !post) || (get && connect) || (post && (home || scan || status))) {
        code = 405;
        reason = "Method Not Allowed";
    } else if (connect) {
        if (!credentials(body, body_len, ssid, pwd)) {
            code = 400;
            reason = "Bad Request";
        } else if (p->trial_pending || p->trial_stage == 1) {
            code = 409;
            reason = "Conflict";
        } else {
            code = 202;
            reason = "Accepted";
        }
    } else if (!home && !scan && !status) {
        code = 302;
        reason = "Found";
    } else *is_html = home;

    append(&r, "HTTP/1.1 %d %s\r\n", code, reason);
    if (code == 302) append(&r, "Location: http://192.168.4.1/\r\n");
    append(&r, "Content-Type: %s\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
           *is_html ? "text/html; charset=utf-8" : "application/json");
    if (code == 202) {
        append(&r, "{\"ok\":true,\"stage\":\"trial_connect\",\"job_id\":\"job_%lu\"}",
               (unsigned long)(p->job_id + 1u));
        if (!r.failed) {
            ++p->job_id;
            p->trial_pending = p->trial_stage = 1;
            p->wifi_connected = p->internet_ok = p->cloud_ok = p->trial_error = 0;
            p->ip[0] = 0;
            strcpy(p->trial_ssid, ssid);
            strcpy(p->trial_pwd, pwd);
        }
    } else if (code >= 400) {
        append(&r, "{\"ok\":false,\"error_code\":%d}",
               code == 409 ? PORTAL_ERR_BUSY : PORTAL_ERR_INVALID_INPUT);
    } else if (home) append(&r, "%s", PORTAL_HTML);
    else if (scan) scan_json(&r, p);
    else if (status) status_json(&r, p);
    else append(&r, "{}");
    if (r.failed) return -1;
    if (code == 200 || code == 202) p->last_activity_ms = now_ms;
    *resp_len = r.len;
    return code;
}

int portal_dns_response(const uint8_t *query, size_t len, uint8_t *out, size_t cap, size_t *out_len)
{
    static const uint8_t answer[] = {
        0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4, 192, 168, 4, 1
    };
    if (!out_len) return -1;
    *out_len = 0;
    if (!query || !out || len < 17 || len > 512 || (query[2] & 0xfa) ||
        query[4] || query[5] != 1 || query[6] || query[7] || query[8] || query[9]) return -1;
    size_t end = 12;
    while (end < len && query[end]) {
        size_t label = query[end++];
        if (label > 63 || end + label > len) return -1;
        end += label;
    }
    if (end + 5 > len || end - 12 >= 255) return -1;
    ++end;
    if (query[end] || query[end + 1] != 1 || query[end + 2] || query[end + 3] != 1) return 0;
    end += 4;
    if (end + sizeof(answer) > cap || end + sizeof(answer) > 512) return -1;
    uint8_t rd = query[2] & 1;
    memmove(out, query, end);
    out[2] = (uint8_t)(0x84 | rd);
    out[3] = 0;
    out[7] = 1;
    out[10] = out[11] = 0; /* Drop EDNS additional section, if present. */
    memcpy(out + end, answer, sizeof(answer));
    *out_len = end + sizeof(answer);
    return 1;
}
