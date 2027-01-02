/* HTTP/1.1 GET, transport and timeout policy supplied by the caller. */
#ifndef STREAM_CLIENT_H
#define STREAM_CLIENT_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    SC_OK = 0, SC_ERR_ARG, SC_ERR_SOCK, SC_ERR_PROTO, SC_ERR_HTTP_STATUS,
    SC_ERR_BUSY, SC_ERR_TOO_LARGE
} sc_err_t;

/* connect: nonnegative on success; send/recv: byte counts (recv 0 = EOF).
 * Return -SC_ERR_BUSY to retry on a later poll, other negatives are fatal. */
typedef struct {
    int (*connect)(void *ctx, const char *host, uint16_t port);
    int (*send)(void *ctx, const uint8_t *buf, size_t len);
    int (*recv)(void *ctx, uint8_t *buf, size_t len);
    void (*close)(void *ctx);
} stream_sock_ops_t;

typedef struct {
    const stream_sock_ops_t *ops;
    void *ctx;
    int fd, state;
    char host[64], path[96], token[40], req[256];
    size_t req_len, req_sent;
    char hdr[512];
    size_t hdr_len;
    int chunked;
    long content_length, body_read, chunk_rem;
    int status_code, eof, err;
    uint32_t last_activity_ms;
    uint16_t port;
    size_t pos; /* unread bytes in hdr[pos..hdr_len), including any overread body */
    int chunk_state, connection_close;
    char content_type[64];
} stream_client_t;

void sc_init(stream_client_t *c, const stream_sock_ops_t *ops, void *ctx);
int sc_begin(stream_client_t *c, const char *host, uint16_t port, const char *path,
             const char *token, uint32_t now_ms);
/* One socket operation at most. Consume out_len bytes even on the final success. */
int sc_poll(stream_client_t *c, uint8_t *out, size_t out_cap, size_t *out_len, uint32_t now_ms);
int sc_is_eof(const stream_client_t *c);
int sc_status(const stream_client_t *c);
void sc_close(stream_client_t *c);

#endif
