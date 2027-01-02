/* HTTP produces compressed bytes; only voice_task renders PCM into idle DMA. */
#include "audio_service.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <lwip/inet.h>
#include <lwip/sockets.h>

#include "app_config.h"
#include "audio_arbiter.h"
#include "audio_stream.h"
#include "cmsis_os2.h"
#include "stream_client.h"
#include "voice_drv.h"

#ifndef AUDIO_STREAM_RING_BYTES
#define AUDIO_STREAM_RING_BYTES 16384u
#endif
#ifndef AUDIO_STREAM_PREFILL_MS
#define AUDIO_STREAM_PREFILL_MS 2000u
#endif
#ifndef AUDIO_STREAM_BLOCK_SAMPLES
#define AUDIO_STREAM_BLOCK_SAMPLES 256u
#endif
#ifndef AUDIO_DEFAULT_VOLUME
#define AUDIO_DEFAULT_VOLUME 60
#endif
#ifndef CONSOLE_BASE_URL
#define CONSOLE_BASE_URL "http://192.168.1.100:8000"
#endif
#ifndef CONSOLE_TOKEN
#define CONSOLE_TOKEN ""
#endif

#if AUDIO_STREAM_RING_BYTES < 528 || (AUDIO_STREAM_RING_BYTES & (AUDIO_STREAM_RING_BYTES - 1))
#error "Audio ring must be a power of two and fit a complete v1 block"
#endif
#if AUDIO_STREAM_BLOCK_SAMPLES < 1 || AUDIO_STREAM_BLOCK_SAMPLES > IMA_MAX_BLOCK_SAMPLES
#error "Invalid v1 block size"
#endif

#define TRACK_BYTES 33
#define HTTP_IDLE_MS 8000u
#define STREAM_PATH "/api/music/stream/"
#define BLOCK_BYTES (IMA_BLOCK_HEADER_BYTES + (AUDIO_STREAM_BLOCK_SAMPLES + 1u) / 2u)
#define PREFILL_SAMPLES (AUDIO_STREAM_PREFILL_MS * (IMA_SAMPLE_RATE / 1000u))
#define PREFILL_BLOCKS ((PREFILL_SAMPLES + AUDIO_STREAM_BLOCK_SAMPLES - 1u) / AUDIO_STREAM_BLOCK_SAMPLES)

/* All fields, including audio_stream head/tail/used, are serialized by the
 * same mutex. A new HTTP epoch invalidates old DMA and network callbacks;
 * the arbiter also advances on same-session resume without losing position. */
static uint8_t ring[AUDIO_STREAM_RING_BYTES];
static struct {
    audio_stream_t stream;
    audio_arbiter_t arb;
    audio_music_state_t state;
    char track[TRACK_BYTES];
    uint32_t now_ms;
    volatile uint32_t net_epoch;
    int enabled, net_alive, stream_err, stream_eof, drained;
} g;

/* Immutable while the network worker is alive. A literal LAN IPv4 address
 * avoids DNS allocations and unbounded resolver waits on LiteOS-M. */
static struct {
    struct in_addr address;
    char authority[24];
    uint16_t port;
    const char *prefix;
    int prefix_len;
} endpoint;

static int parse_endpoint(const char *url)
{
    char ip[16];
    unsigned port = 80;
    const char *host = url;
    for (const char *scheme = "http://"; *scheme; ++scheme) {
        if (!host || *host != *scheme) {
            return -1;
        }
        ++host;
    }
    size_t n = strcspn(host, ":/");
    if (!n || n >= sizeof(ip)) {
        return -1;
    }
    memcpy(ip, host, n);
    ip[n] = '\0';
    if (lwip_inet_pton(AF_INET, ip, &endpoint.address) != 1) {
        return -1;
    }
    const char *p = host + n;
    if (*p == ':') {
        ++p;
        port = 0;
        while (*p >= '0' && *p <= '9') {
            port = port * 10u + (unsigned)(*p++ - '0');
            if (port > 65535u) {
                return -1;
            }
        }
    }
    n = (size_t)(p - host);
    if (!port || n >= sizeof(endpoint.authority) || (*p && *p != '/') ||
        strpbrk(p, "?# \t\r\n") || strlen(p) + sizeof(STREAM_PATH) + TRACK_BYTES > 96) {
        return -1;
    }
    memcpy(endpoint.authority, host, n);
    endpoint.authority[n] = '\0';
    endpoint.port = (uint16_t)port;
    endpoint.prefix = p;
    endpoint.prefix_len = (int)strlen(p);
    while (endpoint.prefix_len && p[endpoint.prefix_len - 1] == '/') {
        --endpoint.prefix_len;
    }
    return 0;
}

static int valid_track(const char *id)
{
    if (!id || !*id || !strcmp(id, ".") || !strcmp(id, "..")) {
        return 0;
    }
    for (size_t i = 0; id[i]; ++i) {
        char c = id[i];
        if (i >= TRACK_BYTES - 1 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) {
            return 0;
        }
    }
    return 1;
}

/* The following callbacks run under the audio mutex. */
static void stop_stream(void)
{
    aa_music_request(&g.arb, AUDIO_CMD_STOP);
    ++g.net_epoch;
    as_stop(&g.stream);
    g.state = AUDIO_MUSIC_STOPPED;
    g.stream_err = g.stream_eof = g.drained = 0;
}

static void prompt_change(int active)
{
    if (active) {
        if (aa_prompt_begin(&g.arb)) {
            as_pause(&g.stream);
            g.state = AUDIO_MUSIC_PREFETCH;
        }
    } else if (aa_prompt_end(&g.arb)) {
        aa_music_request(&g.arb, AUDIO_CMD_PLAY);
        as_resume(&g.stream);
        g.state = AUDIO_MUSIC_PREFETCH;
    }
}

static int buffered(void)
{
    return g.stream_eof || g.stream.eof_seen || g.stream.used >= g.stream.prefill_bytes;
}

static voice_music_mode_t music_mode(uint32_t *epoch, int running)
{
    *epoch = g.net_epoch;
    if (g.stream_err || g.drained || g.state == AUDIO_MUSIC_STOPPED) {
        return VOICE_MUSIC_OFF;
    }
    if (g.state == AUDIO_MUSIC_PAUSED ||
        (g.state == AUDIO_MUSIC_PREFETCH && as_state(&g.stream) == AS_PLAYING && !buffered())) {
        return VOICE_MUSIC_HOLD;
    }
    return aa_owner(&g.arb) == AA_OWNER_MUSIC && (running || buffered())
           ? VOICE_MUSIC_READY : VOICE_MUSIC_OFF;
}

static int music_fill(int16_t *out, size_t frames)
{
    if (g.state == AUDIO_MUSIC_PREFETCH && !buffered() && as_state(&g.stream) != AS_PLAYING) {
        memset(out, 0, frames * 2 * sizeof(*out));
        return 0;
    }
    int count = as_pump(&g.stream, out, frames);
    if (as_state(&g.stream) == AS_ERROR) {
        g.stream_err = g.stream.last_err;
        return -1;
    }
    if (as_state(&g.stream) == AS_UNDERRUN) {
        g.state = AUDIO_MUSIC_PREFETCH;
    } else if (count && g.state == AUDIO_MUSIC_PREFETCH) {
        /* PAUSE and PLAY can both arrive between two owner polls. The
         * prefill/start transaction stays locked through started/ended. */
        g.state = AUDIO_MUSIC_PLAYING;
    }
    return count;
}

static void music_started(void)
{
    if (aa_music_started(&g.arb) && as_state(&g.stream) != AS_UNDERRUN) {
        g.state = AUDIO_MUSIC_PLAYING;
    }
}

static void music_ended(int failed)
{
    if (failed) {
        g.state = AUDIO_MUSIC_PREFETCH;
        if (!g.stream_err) {
            g.stream_err = -1;
        }
    } else if (as_eof(&g.stream)) {
        g.drained = 1; /* Still require transport EOF, including chunk trailers. */
    } else {
        g.state = AUDIO_MUSIC_PREFETCH;
    }
}

static const voice_music_ops_t music_ops = {
    prompt_change, music_mode, music_fill, music_started, music_ended
};

/* The board sets LWIP_COMPAT_SOCKETS=0. Use native lwip_* calls consistently
 * (including lwip_close), not a mix of libc descriptors and lwIP handles. */
static void net_close(void *ctx)
{
    int *fd = ctx;
    if (*fd >= 0) {
        (void)lwip_close(*fd);
        *fd = -1;
    }
}

static int net_connect(void *ctx, const char *host, uint16_t port)
{
    int *fd = ctx;
    int nonblock = 1;
    /* The board port shares its netconn semaphore across tasks. Probe only;
     * do not wait on that semaphore alongside MQTT and the portal. */
    struct timeval timeout = {0, 0};
    (void)host; /* sc_begin uses the authority, including the optional port. */
    if (*fd < 0) {
        struct sockaddr_in addr = {0};
        addr.sin_family = AF_INET;
        addr.sin_addr = endpoint.address;
        addr.sin_port = htons(port);
        *fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
        if (*fd < 0 || *fd >= FD_SETSIZE || lwip_ioctl(*fd, FIONBIO, &nonblock) < 0) {
            return -SC_ERR_SOCK;
        }
        if (lwip_connect(*fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
            return errno == EINPROGRESS ? -SC_ERR_BUSY : -SC_ERR_SOCK;
        }
    } else {
        fd_set writable, errors;
        FD_ZERO(&writable);
        FD_ZERO(&errors);
        FD_SET(*fd, &writable);
        FD_SET(*fd, &errors);
        int rc = lwip_select(*fd + 1, NULL, &writable, &errors, &timeout);
        int err = 0;
        socklen_t n = sizeof(err);
        if (rc == 0) {
            return -SC_ERR_BUSY;
        }
        if (rc < 0 || FD_ISSET(*fd, &errors) ||
            lwip_getsockopt(*fd, SOL_SOCKET, SO_ERROR, &err, &n) < 0 || err) {
            return -SC_ERR_SOCK;
        }
    }
    nonblock = 0;
    timeout = (struct timeval){0, 100000};
    if (lwip_ioctl(*fd, FIONBIO, &nonblock) < 0 ||
        lwip_setsockopt(*fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
        lwip_setsockopt(*fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0) {
        return -SC_ERR_SOCK;
    }
    return *fd;
}

static int net_result(int n)
{
    if (n >= 0) {
        return n;
    }
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == ETIMEDOUT || errno == EINTR
           ? -SC_ERR_BUSY : -SC_ERR_SOCK;
}

static int net_send(void *ctx, const uint8_t *buf, size_t n)
{
    return net_result(lwip_send(*(int *)ctx, buf, n, 0));
}

static int net_recv(void *ctx, uint8_t *buf, size_t n)
{
    return net_result(lwip_recv(*(int *)ctx, buf, n, 0));
}

static const stream_sock_ops_t socket_ops = { net_connect, net_send, net_recv, net_close };

/* One worker owns the HTTP parser, including any over-read body bytes. */
static void fetch_track(uint32_t epoch, const char *id, uint32_t now)
{
    static stream_client_t client;
    uint8_t body[512];
    char path[sizeof(client.path)];
    int fd = -1;
    sc_init(&client, &socket_ops, &fd);
    int n = snprintf(path, sizeof(path), "%.*s%s%s", endpoint.prefix_len, endpoint.prefix, STREAM_PATH, id);
    int rc = n < 0 || (size_t)n >= sizeof(path) ? -SC_ERR_TOO_LARGE :
             sc_begin(&client, endpoint.authority, endpoint.port, path, CONSOLE_TOKEN, now);
    for (;;) {
        (void)voice_drv_lock();
        if (!g.enabled || epoch != g.net_epoch || g.stream_err) {
            voice_drv_unlock();
            break;
        }
        size_t cap = as_free_bytes(&g.stream);
        now = g.now_ms;
        if (!cap || aa_owner(&g.arb) != AA_OWNER_MUSIC) {
            client.last_activity_ms = now; /* Pause/backpressure is not an I/O timeout. */
            voice_drv_unlock();
            osDelay(10);
            continue;
        }
        voice_drv_unlock();

        size_t got = 0;
        if (!rc) {
            rc = sc_poll(&client, body, cap < sizeof(body) ? cap : sizeof(body), &got, now);
        }
        if (!rc && !sc_is_eof(&client) && now - client.last_activity_ms >= HTTP_IDLE_MS) {
            rc = -SC_ERR_SOCK;
        }
        if (!rc && got && client.content_type[0] && strcmp(client.content_type, "application/octet-stream")) {
            rc = -SC_ERR_PROTO;
        }

        (void)voice_drv_lock();
        if (!g.enabled || epoch != g.net_epoch || g.stream_err) {
            voice_drv_unlock();
            break; /* A late recv cannot publish bytes or EOF into the next session. */
        }
        if (rc) {
            g.stream_err = rc;
        } else if (got && as_write(&g.stream, body, got) != got) {
            g.stream_err = -SC_ERR_PROTO;
        } else if (sc_is_eof(&client)) {
            as_finish(&g.stream);
            g.stream_eof = 1;
        }
        int done = g.stream_err || g.stream_eof;
        voice_drv_unlock();
        if (done) {
            break;
        }
        if (!got) {
            osDelay(1);
        }
    }
    sc_close(&client);
    net_close(&fd); /* connect may still be pending, before sc_poll owns fd */
}

static void music_net(void *arg)
{
    (void)arg;
    for (;;) {
        char track[TRACK_BYTES];
        (void)voice_drv_lock();
        if (!g.enabled) {
            g.net_alive = 0;
            voice_drv_unlock();
            return;
        }
        int fetch = aa_owner(&g.arb) == AA_OWNER_MUSIC && !g.stream_eof && !g.stream_err;
        uint32_t epoch = g.net_epoch, now = g.now_ms;
        memcpy(track, g.track, sizeof(track));
        voice_drv_unlock();
        if (fetch) {
            fetch_track(epoch, track, now);
        } else {
            osDelay(10);
        }
    }
}

int audio_service_init(uint32_t now_ms)
{
    const osThreadAttr_t attr = {
        .name = "music_net", .stack_size = 4096, .priority = osPriorityNormal
    };
    if (voice_drv_init() || voice_drv_lock()) {
        return -1;
    }
    if (g.enabled || g.net_alive) {
        int ready = g.enabled;
        voice_drv_unlock();
        return ready ? 0 : -1;
    }
    if (parse_endpoint(CONSOLE_BASE_URL)) {
        endpoint.port = 0; /* Local alarms still work offline. */
    }
    size_t prefill = PREFILL_BLOCKS * BLOCK_BYTES;
    if (!prefill || prefill > sizeof(ring)) {
        prefill = prefill ? sizeof(ring) : BLOCK_BYTES;
    }
    aa_init(&g.arb);
    as_init(&g.stream, ring, sizeof(ring), prefill);
    stop_stream();
    g.now_ms = now_ms;
    g.enabled = g.net_alive = 1;
    voice_drv_bind_music(&music_ops);
    if (!osThreadNew(music_net, NULL, &attr)) {
        voice_drv_bind_music(NULL);
        g.enabled = g.net_alive = 0;
        voice_drv_unlock();
        printf("[AUDIO] music_net unavailable\r\n");
        return -1;
    }
    voice_drv_unlock();
    return audio_service_set_volume(AUDIO_DEFAULT_VOLUME);
}

void audio_service_deinit(void)
{
    if (voice_drv_lock()) {
        return;
    }
    g.enabled = 0;
    stop_stream();
    voice_drv_bind_music(NULL);
    voice_drv_unlock();
    voice_drv_deinit();
    for (int i = 0; i < 80; ++i) {
        (void)voice_drv_lock();
        int alive = g.net_alive;
        voice_drv_unlock();
        if (!alive) {
            break;
        }
        osDelay(5);
    }
}

void audio_service_tick(uint32_t now_ms)
{
    if (voice_drv_try_lock()) {
        return;
    }
    g.now_ms = now_ms;
    int err = g.stream_err;
    if (err || (g.stream_eof && g.drained)) {
        stop_stream();
    }
    voice_drv_unlock();
    if (err) {
        printf("[AUDIO] stream stopped (%d)\r\n", err);
    }
}

int audio_service_play_prompt(int voice_id)
{
    return voice_drv_play(voice_id);
}

void audio_service_on_prompt_done(void)
{
    /* Automatic, only after the owner drains the final queued clip. */
}

int audio_service_music_cmd(int cmd, const char *track_id, int volume, uint32_t now_ms)
{
    if (cmd < AUDIO_CMD_STOP || cmd > AUDIO_CMD_NEXT || volume < -1 || volume > 100 || voice_drv_lock()) {
        return -1;
    }
    if (!g.enabled) {
        voice_drv_unlock();
        return -1;
    }
    if (cmd == AUDIO_CMD_STOP) {
        stop_stream();
    } else if (cmd == AUDIO_CMD_PAUSE) {
        if (g.state != AUDIO_MUSIC_STOPPED) {
            aa_music_request(&g.arb, AUDIO_CMD_PAUSE);
            as_pause(&g.stream);
            g.state = AUDIO_MUSIC_PAUSED;
        }
    } else {
        if (cmd == AUDIO_CMD_NEXT && (!track_id || !*track_id)) {
            track_id = g.state == AUDIO_MUSIC_STOPPED ? NULL : g.track;
        }
        if (!endpoint.port || !valid_track(track_id)) {
            voice_drv_unlock();
            return -1;
        }
        int resume = cmd == AUDIO_CMD_PLAY && g.state == AUDIO_MUSIC_PAUSED &&
                     !g.stream_err && !strcmp(g.track, track_id);
        aa_music_request(&g.arb, AUDIO_CMD_PLAY);
        if (resume) {
            as_resume(&g.stream);
        } else {
            ++g.net_epoch;
            memmove(g.track, track_id, strlen(track_id) + 1);
            as_start_fresh(&g.stream);
            g.stream_err = g.stream_eof = g.drained = 0;
        }
        g.state = AUDIO_MUSIC_PREFETCH;
    }
    if (volume >= 0) {
        voice_drv_set_vol_locked(volume);
    }
    g.now_ms = now_ms;
    voice_drv_unlock();
    return 0;
}

int audio_service_set_volume(int volume)
{
    return volume < 0 || volume > 100 ? -1 : voice_drv_set_vol(volume);
}

int audio_service_music_state(void)
{
    if (voice_drv_lock()) {
        return AUDIO_MUSIC_STOPPED;
    }
    int state = g.state;
    voice_drv_unlock();
    return state;
}

const char *audio_service_track_id(void)
{
    if (voice_drv_lock()) {
        return "";
    }
    const char *id = g.state == AUDIO_MUSIC_STOPPED ? "" : g.track;
    voice_drv_unlock();
    return id;
}

int audio_service_volume(void)
{
    return voice_drv_volume();
}
