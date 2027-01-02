#include "nfc_ndef.h"

#include <string.h>

#define SETUP_URI "nlef407://setup"

static int build(uint8_t *out, size_t cap, const char *value, uint8_t kind)
{
    size_t prefix = kind == 'T' ? 3 : 1;
    size_t n, total;

    if (!out || !value) return NFC_ERR_ARG;
    n = strlen(value);
    if (n > NFC_USER_BYTES - 7 - prefix) return NFC_ERR_TOO_LONG;
    total = 7 + prefix + n;
    if (cap < total) return NFC_ERR_CAP;
    memset(out, 0, cap < NFC_USER_BYTES ? cap : NFC_USER_BYTES);
    out[0] = 0x03;
    out[1] = (uint8_t)(total - 3);
    out[2] = 0xd1;
    out[3] = 1;
    out[4] = (uint8_t)(prefix + n);
    out[5] = kind;
    if (kind == 'T') {
        out[6] = 2;
        out[7] = 'e';
        out[8] = 'n';
    }
    memcpy(out + 6 + prefix, value, n);
    out[total - 1] = 0xfe;
    return (int)total;
}

int nfc_ndef_build_text(uint8_t *out, size_t cap, const char *text)
{
    return build(out, cap, text, 'T');
}

int nfc_ndef_build_uri(uint8_t *out, size_t cap, const char *uri)
{
    return build(out, cap, uri, 'U');
}

int nfc_ndef_build_setup(uint8_t *out, size_t cap)
{
    return nfc_ndef_build_uri(out, cap, SETUP_URI);
}

/* Allow only a public host and an optional device identifier, never userinfo or secrets. */
static int console_url(const char *url)
{
    const char *path;
    if (strncmp(url, "https://", 8)) return 0;
    path = url + 8 + strspn(url + 8, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-:");
    if (path == url + 8 || strncmp(path, "/console", 8)) return 0;
    path += 8;
    if (!*path) return 1;
    if (strncmp(path, "?d=", 3) || !path[3]) return 0;
    path += 3;
    return path[strspn(path, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._~-")] == 0;
}

int nfc_ndef_build_console(uint8_t *out, size_t cap, const char *url)
{
    if (!out || !url) return NFC_ERR_ARG;
    if (strlen(url) > NFC_USER_BYTES - 8) return NFC_ERR_TOO_LONG;
    if (!console_url(url)) return NFC_ERR_FMT;
    return nfc_ndef_build_uri(out, cap, url);
}

int nfc_ndef_parse(const uint8_t *buf, size_t len, nfc_rec_type_t *type,
                   char *uri_out, size_t uri_cap, char *text_out, size_t text_cap)
{
    char value[NFC_USER_BYTES];
    size_t msg, prefix, n;
    int text;
    if (!buf || !type) return NFC_ERR_ARG;
    *type = NFC_REC_NONE;
    if (uri_out && uri_cap) uri_out[0] = 0;
    if (text_out && text_cap) text_out[0] = 0;
    if (len < 3 || buf[0] != 3) return NFC_ERR_FMT;
    msg = buf[1];
    if (msg + 3 > len || msg + 3 > NFC_USER_BYTES || buf[msg + 2] != 0xfe) return NFC_ERR_FMT;
    if (!msg) return NFC_OK;
    if (msg < 4 || buf[2] != 0xd1 || buf[3] != 1 || buf[4] != msg - 4) return NFC_ERR_FMT;
    text = buf[5] == 'T';
    if (!text && buf[5] != 'U') {
        *type = NFC_REC_UNKNOWN;
        return NFC_OK;
    }
    if (!buf[4]) return NFC_ERR_FMT;
    if ((text && (buf[6] & 0xc0)) || (!text && buf[6])) {
        *type = NFC_REC_UNKNOWN; /* UTF-16 or abbreviated URI: not emitted by this application. */
        return NFC_OK;
    }
    prefix = text ? 1 + buf[6] : 1;
    if (prefix > buf[4]) return NFC_ERR_FMT;
    n = buf[4] - prefix;
    if (memchr(buf + 6 + prefix, 0, n)) return NFC_ERR_FMT;
    memcpy(value, buf + 6 + prefix, n);
    value[n] = 0;
    if (text) {
        if (text_out && text_cap <= n) return NFC_ERR_CAP;
        if (text_out) memcpy(text_out, value, n + 1);
        *type = !strcmp(value, NFC_UNLOCK_TOKEN) ? NFC_REC_UNLOCK_TOKEN : NFC_REC_TEXT;
    } else {
        if (uri_out && uri_cap <= n) return NFC_ERR_CAP;
        if (uri_out) memcpy(uri_out, value, n + 1);
        if (!strcmp(value, SETUP_URI)) *type = NFC_REC_SETUP_URI;
        else *type = console_url(value) ? NFC_REC_CONSOLE_URI : NFC_REC_UNKNOWN;
    }
    return NFC_OK;
}

int nfc_ndef_is_unlock_only(const uint8_t *buf, size_t len)
{
    nfc_rec_type_t type;
    if (!buf || !len) return 0;
    if (*buf == 3) {
        return nfc_ndef_parse(buf, len, &type, NULL, 0, NULL, 0) == NFC_OK &&
               type == NFC_REC_UNLOCK_TOKEN;
    }
    while (len && !buf[len - 1]) --len;
    return len == strlen(NFC_UNLOCK_TOKEN) && !memcmp(buf, NFC_UNLOCK_TOKEN, len);
}

int nfc_ndef_match_unlock_token(const uint8_t *buf, size_t len)
{
    size_t n = strlen(NFC_UNLOCK_TOKEN);
    if (!buf || !n || len < n) return 0;
    if (*buf == 3) return nfc_ndef_is_unlock_only(buf, len);
    for (size_t i = 0; i <= len - n; ++i) {
        if (!memcmp(buf + i, NFC_UNLOCK_TOKEN, n)) return 1;
    }
    return 0;
}
