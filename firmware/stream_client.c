#include "stream_client.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

enum { IDLE, CONNECTING, SEND_REQ, READ_HDR, READ_BODY, DONE, ERROR_STATE };
enum { CH_SIZE, CH_DATA, CH_END, CH_TRAILERS };

void sc_init(stream_client_t *c, const stream_sock_ops_t *ops, void *ctx)
{
    memset(c, 0, sizeof(*c));
    c->ops = ops;
    c->ctx = ctx;
    c->fd = -1;
    c->content_length = -1;
}

static int finish(stream_client_t *c, int err)
{
    if (c->fd >= 0) {
        c->ops->close(c->ctx);
        c->fd = -1;
    }
    c->err = err;
    c->eof = err == SC_OK;
    c->state = err ? ERROR_STATE : DONE;
    return err;
}

void sc_close(stream_client_t *c)
{
    finish(c, SC_OK);
    sc_init(c, c->ops, c->ctx);
}

int sc_is_eof(const stream_client_t *c)
{
    return c->eof;
}

int sc_status(const stream_client_t *c)
{
    return c->status_code;
}

static int valid_field(const char *text, size_t cap)
{
    for (size_t i = 0; i < cap; ++i) {
        unsigned char ch = (unsigned char)text[i];
        if (!ch) {
            return 1;
        }
        if (ch <= 32 || ch >= 127) {
            return 0;
        }
    }
    return 0;
}

int sc_begin(stream_client_t *c, const char *host, uint16_t port, const char *path,
             const char *token, uint32_t now_ms)
{
    if (!c || !c->ops || !c->ops->connect || !c->ops->send || !c->ops->recv || !c->ops->close) {
        return -SC_ERR_ARG;
    }
    if (c->state != IDLE) {
        return -SC_ERR_BUSY;
    }
    if (!token) {
        token = "";
    }
    if (!port || !host || !*host || !path || *path != '/' ||
        !valid_field(host, sizeof(c->host)) || !valid_field(path, sizeof(c->path)) ||
        !valid_field(token, sizeof(c->token))) {
        return -SC_ERR_ARG;
    }
    int n = snprintf(c->req, sizeof(c->req),
                     "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nUser-Agent: nlef407\r\n%s%s%s\r\n",
                     path, host, *token ? "X-Console-Token: " : "", token, *token ? "\r\n" : "");
    if (n < 0 || (size_t)n >= sizeof(c->req)) {
        memset(c->req, 0, sizeof(c->req));
        return -SC_ERR_TOO_LARGE;
    }
    memcpy(c->host, host, strlen(host) + 1);
    memcpy(c->path, path, strlen(path) + 1);
    memcpy(c->token, token, strlen(token) + 1);
    c->req_len = (size_t)n;
    c->port = port;
    c->last_activity_ms = now_ms;
    c->state = CONNECTING;
    return SC_OK;
}

static int lower(int ch)
{
    return (ch >= 'A' && ch <= 'Z') ? ch + ('a' - 'A') : ch;
}

static int equal(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b)) {
        ++a;
        ++b;
    }
    return *a == *b;
}

/* Parse only unsigned wire sizes, never accepting signs or overflowing long. */
static int parse_size(const char *text, int base, long *value)
{
    long n = 0;
    const char *p = text;
    while (*p && !(base == 16 && *p == ';')) {
        int ch = lower(*p++);
        int d = (ch >= '0' && ch <= '9') ? ch - '0' :
                (ch >= 'a' && ch <= 'f') ? ch - 'a' + 10 : -1;
        if (d < 0 || d >= base || n > (LONG_MAX - d) / base) {
            return -SC_ERR_PROTO;
        }
        n = n * base + d;
    }
    *value = n;
    return p == text ? -SC_ERR_PROTO : SC_OK;
}

static int parse_status(stream_client_t *c, const char *line)
{
    if ((strncmp(line, "HTTP/1.1 ", 9) && strncmp(line, "HTTP/1.0 ", 9)) ||
        strlen(line) < 12 || (line[12] && line[12] != ' ')) {
        return -SC_ERR_PROTO;
    }
    int code = 0;
    for (int i = 9; i < 12; ++i) {
        if (line[i] < '0' || line[i] > '9') {
            return -SC_ERR_PROTO;
        }
        code = code * 10 + line[i] - '0';
    }
    c->status_code = code;
    return code == 200 ? SC_OK : -SC_ERR_HTTP_STATUS;
}

static int parse_header(stream_client_t *c, char *line)
{
    if (!c->status_code) {
        return parse_status(c, line);
    }
    if (!*line) {
        c->state = READ_BODY;
        return SC_OK;
    }
    char *value = strchr(line, ':');
    if (!value || value == line || strcspn(line, " \t") < (size_t)(value - line)) {
        return -SC_ERR_PROTO;
    }
    *value++ = '\0';
    value += strspn(value, " \t");
    size_t len = strlen(value);
    while (len && (value[len - 1] == ' ' || value[len - 1] == '\t')) {
        value[--len] = '\0';
    }
    if (equal(line, "Content-Length")) {
        if (c->chunked || c->content_length >= 0) {
            return -SC_ERR_PROTO;
        }
        return parse_size(value, 10, &c->content_length);
    }
    if (equal(line, "Transfer-Encoding")) {
        if (c->chunked || c->content_length >= 0 || !equal(value, "chunked")) {
            return -SC_ERR_PROTO;
        }
        c->chunked = 1;
    } else if (equal(line, "Content-Type")) {
        len = strcspn(value, "; \t");
        if (!len || len >= sizeof(c->content_type)) {
            return -SC_ERR_PROTO;
        }
        memcpy(c->content_type, value, len);
        c->content_type[len] = '\0';
    } else if (equal(line, "Connection")) {
        c->connection_close = equal(value, "close");
    }
    return SC_OK;
}

/* Consume one CRLF line, not any subsequent binary payload. */
static int read_line(stream_client_t *c, char **line)
{
    for (size_t i = c->pos; i < c->hdr_len; ++i) {
        char ch = c->hdr[i];
        if (ch == '\r') {
            if (i + 1 == c->hdr_len) {
                return 0;
            }
            if (c->hdr[i + 1] != '\n') {
                return -SC_ERR_PROTO;
            }
            c->hdr[i] = '\0';
            *line = c->hdr + c->pos;
            c->pos = i + 2;
            return 1;
        }
        if ((unsigned char)ch < 32 && ch != '\t') {
            return -SC_ERR_PROTO;
        }
    }
    return 0;
}

static int chunk_line(stream_client_t *c, const char *line)
{
    switch (c->chunk_state) {
    case CH_SIZE:
        if (parse_size(line, 16, &c->chunk_rem)) {
            return -SC_ERR_PROTO;
        }
        c->chunk_state = c->chunk_rem ? CH_DATA : CH_TRAILERS;
        return SC_OK;
    case CH_END:
        c->chunk_state = CH_SIZE;
        return *line ? -SC_ERR_PROTO : SC_OK;
    case CH_TRAILERS:
        if (!*line) {
            return finish(c, SC_OK);
        }
        return strchr(line, ':') ? SC_OK : -SC_ERR_PROTO;
    default:
        return -SC_ERR_PROTO;
    }
}

/* Return 0 for more input, 1 for output/backpressure/end, negative on error. */
static int process(stream_client_t *c, uint8_t *out, size_t cap, size_t *len)
{
    while (c->state == READ_HDR || (c->chunked && c->chunk_state != CH_DATA)) {
        char *line;
        int rc = read_line(c, &line);
        if (rc <= 0) {
            return rc;
        }
        rc = c->state == READ_HDR ? parse_header(c, line) : chunk_line(c, line);
        if (rc || c->eof) {
            return rc ? rc : 1;
        }
    }
    if (c->body_read == c->content_length) {
        finish(c, SC_OK);
        return 1;
    }
    if (!cap) {
        return 1;
    }
    size_t n = c->hdr_len - c->pos;
    if (!n) {
        return 0;
    }
    if (n > cap) {
        n = cap;
    }
    long limit = c->chunked ? c->chunk_rem : c->content_length - c->body_read;
    if (limit >= 0 && (long)n > limit) {
        n = (size_t)limit;
    }
    if (c->body_read > LONG_MAX - (long)n) {
        return -SC_ERR_TOO_LARGE;
    }
    memcpy(out, c->hdr + c->pos, n);
    c->pos += n;
    c->body_read += (long)n;
    *len = n;
    if (c->chunked) {
        c->chunk_rem -= (long)n;
        if (!c->chunk_rem) {
            c->chunk_state = CH_END;
        }
    } else if (c->body_read == c->content_length) {
        finish(c, SC_OK);
    }
    return 1;
}

static int receive(stream_client_t *c, uint8_t *out, size_t cap, size_t *len, uint32_t now)
{
    int rc = process(c, out, cap, len);
    if (rc) {
        return rc < 0 ? finish(c, rc) : SC_OK;
    }
    /* No compaction during READ_HDR: the 512-byte cap applies to ALL headers. */
    if (c->state == READ_BODY && c->pos) {
        c->hdr_len -= c->pos;
        memmove(c->hdr, c->hdr + c->pos, c->hdr_len);
        c->pos = 0;
    }
    size_t space = sizeof(c->hdr) - c->hdr_len;
    if (!space) {
        return finish(c, -SC_ERR_TOO_LARGE);
    }
    int n = c->ops->recv(c->ctx, (uint8_t *)c->hdr + c->hdr_len, space);
    if (n == -SC_ERR_BUSY) {
        return SC_OK;
    }
    if (n < 0 || (size_t)n > space) {
        return finish(c, -SC_ERR_SOCK);
    }
    if (!n) {
        int close_delimited = c->state == READ_BODY && !c->chunked && c->content_length < 0;
        return finish(c, close_delimited ? SC_OK : -SC_ERR_PROTO);
    }
    c->last_activity_ms = now;
    c->hdr_len += (size_t)n;
    rc = process(c, out, cap, len);
    return rc < 0 ? finish(c, rc) : SC_OK;
}

int sc_poll(stream_client_t *c, uint8_t *out, size_t out_cap, size_t *out_len, uint32_t now_ms)
{
    if (!c || !out_len || (!out && out_cap)) {
        return -SC_ERR_ARG;
    }
    *out_len = 0;
    if (c->state == CONNECTING) {
        int fd = c->ops->connect(c->ctx, c->host, c->port);
        if (fd == -SC_ERR_BUSY) {
            return SC_OK;
        }
        if (fd < 0) {
            return finish(c, -SC_ERR_SOCK);
        }
        c->fd = fd;
        c->state = SEND_REQ;
    } else if (c->state == SEND_REQ) {
        size_t left = c->req_len - c->req_sent;
        int n = c->ops->send(c->ctx, (const uint8_t *)c->req + c->req_sent, left);
        if (n == -SC_ERR_BUSY) {
            return SC_OK;
        }
        if (n <= 0 || (size_t)n > left) {
            return finish(c, -SC_ERR_SOCK);
        }
        c->req_sent += (size_t)n;
        if (c->req_sent == c->req_len) {
            c->state = READ_HDR;
        }
    } else if (c->state == READ_HDR || c->state == READ_BODY) {
        return receive(c, out, out_cap, out_len, now_ms);
    } else {
        return c->state == IDLE ? -SC_ERR_ARG : c->err;
    }
    c->last_activity_ms = now_ms;
    return SC_OK;
}
