/* Host only. From a directory containing vectors/ (protocol/audio/vectors):
 * gcc -std=c99 -Wall -Wextra -Werror -O2 -I. host_test/test_audio.c ima_adpcm.c audio_stream.c audio_arbiter.c stream_client.c -o test_audio
 * ./test_audio
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_arbiter.h"
#include "audio_stream.h"
#include "stream_client.h"

static int g_pass, g_fail;

static void check(const char *name, int ok)
{
    printf("  [%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
    }
}

static size_t load(const char *name, void *dst, size_t capacity)
{
    char path[128];
    snprintf(path, sizeof(path), "vectors/%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    size_t n = fread(dst, 1, capacity, f);
    if (fgetc(f) != EOF || ferror(f)) {
        n = 0;
    }
    fclose(f);
    return n;
}

static char json[65536];
static int16_t ref[4096];

/* The frozen fixture is a flat map of filenames to signed PCM16 arrays. */
static int expected(const char *name, size_t count)
{
    char *p = strstr(json, name);
    if (!p || !(p = strchr(p, '['))) {
        return 0;
    }
    ++p;
    for (size_t i = 0; i < count; ++i) {
        char *end;
        long v = strtol(p, &end, 10);
        if (p == end || v < INT16_MIN || v > INT16_MAX) {
            return 0;
        }
        ref[i] = (int16_t)v;
        p = end + strspn(end, " \r\n\t");
        if (*p++ != (i + 1 == count ? ']' : ',')) {
            return 0;
        }
    }
    return 1;
}

static void positive(const char *name, size_t count)
{
    uint8_t buf[4096];
    int16_t pcm[IMA_MAX_BLOCK_SAMPLES];
    size_t bytes = load(name, buf, sizeof(buf));
    size_t offset = 0, total = 0;
    unsigned blocks = 0;
    int ok = expected(name, count);
    while (ok && offset < bytes) {
        ima_block_t b;
        size_t n = 0, left = bytes - offset;
        ok = ima_parse_header(buf + offset, left, &b) == IMA_OK &&
             ima_decode_block_buf(buf + offset, left, pcm, IMA_MAX_BLOCK_SAMPLES, &n) == IMA_OK &&
             n == b.block_samples && total + n <= count && b.seq == blocks;
        if (!ok) {
            break;
        }
        offset += IMA_BLOCK_HEADER_BYTES + b.payload_len;
        ok = !!(b.flags & IMA_FLAG_LAST) == (offset == bytes);
        for (size_t i = 0; i < n; ++i) {
            if (pcm[i] != ref[total + i]) {
                printf("    mismatch at %zu: got=%d expected=%d\n", total + i, pcm[i], ref[total + i]);
                ok = 0;
                break;
            }
        }
        total += n;
        ++blocks;
    }
    check(name, ok && offset == bytes && total == count);
    printf("    %u blocks, %zu/%zu samples\n", blocks, total, count);
}

static void negative(const char *name, int error)
{
    uint8_t buf[64];
    int16_t pcm[8];
    size_t n = 99, bytes = load(name, buf, sizeof(buf));
    int rc = ima_decode_block_buf(buf, bytes, pcm, 8, &n);
    check(name, bytes && rc == error && !n);
    printf("    error=%d expected=%d\n", rc, error);
}

static void test_codec(void)
{
    printf("\n== 1. IMA block v1 ==\n");
    size_t len = load("expected_pcm.json", json, sizeof(json) - 1);
    json[len] = '\0';
    check("PCM reference loaded", len > 0);
    positive("ramp_silence_odd.bin", 301);
    positive("zero_state_block.bin", 8);
    positive("state_continue_2blocks.bin", 263);
    positive("sine_440_0p5s.bin", 4096);
    negative("bad_magic.bin", -IMA_ERR_MAGIC);
    negative("bad_payload_len.bin", -IMA_ERR_PAYLOAD_LEN);
    negative("bad_step_index.bin", -IMA_ERR_STEP_INDEX);

    uint8_t b[40] = {0};
    size_t n;
    int16_t pcm[8];
    ima_block_t h;
    check("resync past corrupt block", load("bad_magic.bin", b, 20) == 20 &&
          load("zero_state_block.bin", b + 20, 20) == 20 &&
          ima_resync(b, sizeof(b), 0) == 20 && ima_resync(b, sizeof(b), 21) == 40);
    check("truncated header and payload", ima_parse_header(b + 20, 15, &h) == -IMA_ERR_SHORT_HEADER &&
          ima_parse_header(b + 20, 19, &h) == -IMA_ERR_SHORT_PAYLOAD);
    check("PCM capacity", ima_decode_block_buf(b + 20, 20, pcm, 7, &n) == -IMA_ERR_OUTPUT_TOO_SMALL && !n);
    static const struct { size_t pos; uint8_t byte; int err; } invalid[] = {
        {2, 2, IMA_ERR_VERSION}, {3, 1, IMA_ERR_FLAGS}, {3, 7, IMA_ERR_FLAGS},
        {6, 1, IMA_ERR_SAMPLE_RATE}, {8, 0, IMA_ERR_BLOCK_SAMPLES},
        {9, 4, IMA_ERR_BLOCK_SAMPLES}, {13, 1, IMA_ERR_RESERVED}
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        memcpy(b, b + 20, 20);
        b[invalid[i].pos] = invalid[i].byte;
        ok &= ima_parse_header(b, 20, &h) == -invalid[i].err;
    }
    check("version, flags, rate, sample count and reserved byte", ok);
    memcpy(b, b + 20, 20);
    b[8] = 3;
    b[12] = 88;
    b[14] = 2;
    b[16] = 0xf7;
    b[17] = 0xff;
    check("saturation and ignored high padding nibble",
          ima_decode_block_buf(b, 18, pcm, 8, &n) == IMA_OK && n == 3 &&
          pcm[0] == INT16_MAX && pcm[2] == INT16_MIN);
}

static int silent(const int16_t *out, size_t frames)
{
    for (size_t i = 0; i < 2 * frames; ++i) {
        if (out[i] != 0) {
            return 0;
        }
    }
    return 1;
}

static void test_sine(void)
{
    printf("\n== 2. Playback ==\n");
    audio_stream_t s;
    uint8_t ring[149], sine[2304];
    int16_t out[2 * 197];
    size_t bytes = load("sine_440_0p5s.bin", sine, sizeof(sine));
    if (bytes != sizeof(sine) || !expected("sine_440_0p5s.bin", 4096)) {
        check("sine inputs", 0);
        return;
    }
    as_init(&s, ring, sizeof(ring), 144);
    check("bounded memory", sizeof(s) <= 6144);
    printf("    sizeof(audio_stream_t)=%zu\n", sizeof(s));
    size_t offset = as_write(&s, sine, bytes);
    check("partial write and backpressure", offset == sizeof(ring) && !as_free_bytes(&s) &&
          as_write(&s, sine, 1) == 0);
    int ok = 1;
    size_t total = 0;
    for (int poll = 0; poll < 200 && !as_eof(&s); ++poll) {
        offset += as_write(&s, sine + offset, bytes - offset);
        if (poll == 1) {
            size_t used = s.used, pos = s.stage_pos;
            as_pause(&s);
            check("pause does not consume", as_pump(&s, out, 197) == 0 && silent(out, 197) &&
                  as_state(&s) == AS_PAUSED && used == s.used && pos == s.stage_pos);
            as_resume(&s);
        }
        int n = as_pump(&s, out, 197);
        if (n < 0 || n > 197 || total + (size_t)n > 8192 || !silent(out + 2 * n, 197 - n)) {
            ok = 0;
            break;
        }
        for (int i = 0; i < n; ++i, ++total) {
            size_t k = total / 2;
            int want = ref[k];
            if ((total & 1) && k + 1 < 4096) {
                want = (want + ref[k + 1]) / 2;
            }
            ok &= out[2 * i] == want && out[2 * i + 1] == want;
        }
    }
    check("every stereo sample incl. wrapped headers and inter-block midpoints", ok && total == 8192);
    check("exactly 2N frames, repeated final sample", as_eof(&s) && total == 2 * s.total_samples &&
          s.blocks_decoded == 16 && offset == bytes && s.bytes_written == bytes);
    printf("    %zu frames from %lu input samples\n", total, (unsigned long)s.total_samples);
    memset(out, 1, sizeof(out));
    check("drained EOF silence", !as_pump(&s, out, 197) && silent(out, 197) && as_eof(&s));
}

static void test_ring(void)
{
    uint8_t ring[600], wire[600] = {0};
    int16_t out[2 * 2048];
    audio_stream_t s;
    if (load("state_continue_2blocks.bin", wire, sizeof(wire)) != 164) {
        check("two-block input", 0);
        return;
    }
    as_init(&s, ring, sizeof(ring), 100);
    int ok = 1;
    for (size_t pos = 0; pos < 96; pos += 8) {
        ok &= as_write(&s, wire + pos, 8) == 8;
        memset(out, 1, sizeof(out));
        ok &= !as_pump(&s, out, 64) && silent(out, 64) && as_state(&s) == AS_PREFILL;
    }
    check("small writes stay in PREFILL", ok && s.used == 96);
    as_write(&s, wire + 96, 48);
    check("underrun pads silence after pending midpoint", as_pump(&s, out, 600) == 511 &&
          silent(out + 1022, 89) && as_state(&s) == AS_UNDERRUN && s.underruns == 1);
    as_write(&s, wire + 144, 17);
    check("partial payload retained through refill", !as_pump(&s, out, 64) && silent(out, 64) &&
          as_state(&s) == AS_PREFILL && s.used == 17);
    as_write(&s, wire + 161, 3);
    check("short final block flushes midpoint", as_pump(&s, out, 64) == 15 && as_eof(&s) &&
          out[0] == (-4900 - 5194) / 2 && out[2] == -5194 && out[28] == -5983);
    as_reset(&s);
    as_write(&s, wire + 144, 20);
    check("reset accepts arbitrary known block boundary", !s.have_seq && !s.underruns &&
          s.prefill_bytes == 100 && as_pump(&s, out, 20) == 14 && out[0] == -5194 && s.expect_seq == 2);
    as_stop(&s);
    check("stop clears staged and compressed data", as_state(&s) == AS_STOPPED && !s.used &&
          !s.stage_len && !as_pump(&s, out, 20) && silent(out, 20));

    as_start_fresh(&s);
    as_write(&s, wire + 144, 20);
    check("fresh HTTP stream requires seq zero", !as_pump(&s, out, 20) && s.last_err == AS_ERR_SEQ);
    as_start_fresh(&s);
    wire[148] = 0;
    as_write(&s, wire + 144, 20);
    check("fresh HTTP stream requires zero state", !as_pump(&s, out, 20) && s.last_err == AS_ERR_INITIAL);
    wire[148] = 1;
    as_start_fresh(&s);
    as_write(&s, wire, 164);
    as_finish(&s);
    check("fresh HTTP stream drains", as_pump(&s, out, 600) == 526 && as_eof(&s));

    as_reset(&s);
    as_write(&s, wire, 161);
    as_finish(&s);
    check("transport EOF rejects incomplete payload", as_pump(&s, out, 600) == 511 &&
          as_state(&s) == AS_ERROR && s.last_err == -IMA_ERR_SHORT_PAYLOAD);
    as_reset(&s);
    as_write(&s, wire, 144);
    as_finish(&s);
    check("missing last", as_pump(&s, out, 600) == 511 && s.last_err == AS_ERR_NO_LAST);
    wire[4] = 255;
    wire[5] = 255;
    wire[148] = 0;
    as_reset(&s);
    as_write(&s, wire, 164);
    check("seq wraps", as_pump(&s, out, 600) == 526 && as_eof(&s) && s.expect_seq == 1 && !s.last_err);
    wire[148] = 7;
    as_reset(&s);
    as_write(&s, wire, 164);
    check("seq jump rejected", as_pump(&s, out, 600) == 511 && s.last_err == AS_ERR_SEQ &&
          as_state(&s) == AS_ERROR && !as_write(&s, wire, 1));

    memset(wire, 0, sizeof(wire));
    check("corrupt and valid input", load("bad_magic.bin", wire, 20) == 20 &&
          load("zero_state_block.bin", wire + 20, 20) == 20);
    as_start_fresh(&s);
    as_write(&s, wire, 40);
    check("strict mode does not guess a new boundary", !as_pump(&s, out, 32) &&
          as_state(&s) == AS_ERROR && s.last_err == -IMA_ERR_MAGIC);
    as_reset(&s);
    as_write(&s, wire, 40);
    check("recover from bad block", as_pump(&s, out, 32) == 16 && as_eof(&s) &&
          s.last_err == -IMA_ERR_MAGIC && s.blocks_decoded == 1);
    as_reset(&s);
    as_write(&s, wire + 20, 21);
    check("trailing bytes", !as_pump(&s, out, 32) && s.last_err == AS_ERR_TRAILING);
    as_reset(&s);
    as_write(&s, wire, 20);
    check("unrecoverable block", !as_pump(&s, out, 32) && as_state(&s) == AS_ERROR);
    memcpy(wire, wire + 20, 20);
    wire[3] = 2;
    memcpy(wire + 40, wire + 20, 20);
    wire[43] = 3;
    wire[44] = 1;
    as_reset(&s);
    as_write(&s, wire, 60);
    check("skip duplicate and recover at next valid block", as_pump(&s, out, 64) == 32 &&
          s.last_err == AS_ERR_SEQ && s.blocks_decoded == 2 && as_eof(&s));
    memset(wire + 16, 0, 512);
    wire[3] = 3;
    wire[8] = 0;
    wire[9] = 4;
    wire[14] = 0;
    wire[15] = 2;
    as_init(&s, ring, sizeof(ring), 0);
    as_write(&s, wire, 528);
    check("max 1024 samples, short track below default prefill", s.prefill_bytes == 8000 &&
          as_pump(&s, out, 2048) == 2048 && as_eof(&s) && silent(out, 2048));
}

static void test_arbiter(void)
{
    audio_arbiter_t a;
    printf("\n== 3. Ownership ==\n");
    aa_init(&a);
    check("initial play", aa_owner(&a) == AA_OWNER_NONE && aa_music_request(&a, 1) &&
          aa_music_started(&a) && aa_owner(&a) == AA_OWNER_MUSIC && aa_music_epoch(&a) == 1);
    check("prompt takes ownership", aa_prompt_begin(&a) && a.music_interrupted &&
          aa_owner(&a) == AA_OWNER_PROMPT && !aa_music_started(&a));
    check("must prefill after prompt", aa_prompt_end(&a) && a.resume_music_pending &&
          aa_owner(&a) == AA_OWNER_MUSIC && aa_music_started(&a) && !a.music_interrupted &&
          !a.resume_music_pending);
    check("switch invalidates previous epoch", aa_music_request(&a, 1) && aa_music_epoch(&a) == 2);
    check("stop during prompt", aa_prompt_begin(&a) && !aa_music_request(&a, 0) &&
          aa_owner(&a) == AA_OWNER_PROMPT && aa_music_epoch(&a) == 3 && !aa_prompt_end(&a) &&
          aa_owner(&a) == AA_OWNER_NONE && !aa_music_started(&a));
    check("deferred play during prompt", !aa_prompt_begin(&a) && !aa_music_request(&a, 1) &&
          aa_owner(&a) == AA_OWNER_PROMPT && aa_prompt_end(&a) && aa_music_started(&a));
    check("pause during prompt", aa_prompt_begin(&a) && !aa_music_request(&a, 2) &&
          !aa_prompt_end(&a) && aa_owner(&a) == AA_OWNER_NONE && !aa_music_started(&a));
}

typedef struct {
    const char *wire;
    size_t wire_len, cursor, step;
    char request[256];
    size_t sent;
    int closed, calls;
} mock_t;

static int mock_connect(void *ctx, const char *host, uint16_t port)
{
    mock_t *m = ctx;
    ++m->calls;
    return !strcmp(host, "console") && port == 8080 ? 7 : -1;
}

static int mock_send(void *ctx, const uint8_t *buf, size_t len)
{
    mock_t *m = ctx;
    if (++m->calls == 2) {
        return -SC_ERR_BUSY;
    }
    size_t n = len < 7 ? len : 7;
    if (m->sent + n >= sizeof(m->request)) {
        return -1;
    }
    memcpy(m->request + m->sent, buf, n);
    m->sent += n;
    return (int)n;
}

static int mock_recv(void *ctx, uint8_t *buf, size_t len)
{
    mock_t *m = ctx;
    ++m->calls;
    size_t n = m->wire_len - m->cursor;
    if (n > m->step) {
        n = m->step;
    }
    if (n > len) {
        n = len;
    }
    memcpy(buf, m->wire + m->cursor, n);
    m->cursor += n;
    return (int)n;
}

static void mock_close(void *ctx)
{
    mock_t *m = ctx;
    ++m->closed;
}

static const stream_sock_ops_t ops = {mock_connect, mock_send, mock_recv, mock_close};

static int exchange(const char *wire, size_t bytes, size_t step, const char *token,
                    const char *body, size_t body_len, int want_status, int want_err)
{
    mock_t m = {.wire = wire, .wire_len = bytes, .step = step};
    stream_client_t c;
    sc_init(&c, &ops, &m);
    if (sc_begin(&c, "console", 8080, "/stream", token, 0) ||
        sc_begin(&c, "console", 8080, "/stream", token, 1) != -SC_ERR_BUSY) {
        return 0;
    }
    uint8_t got[1024], out[3];
    size_t total = 0, n = 0;
    int rc = SC_OK;
    for (uint32_t i = 1; i <= 4096 && !sc_is_eof(&c) && !rc; ++i) {
        size_t cap = i % 5 ? sizeof(out) : 0;
        int calls = m.calls;
        rc = sc_poll(&c, out, cap, &n, i);
        if (n > cap || total + n > sizeof(got) || m.calls - calls > 1) {
            return 0;
        }
        memcpy(got + total, out, n);
        total += n;
    }
    int ok = rc == want_err && sc_status(&c) == want_status && sc_is_eof(&c) == !want_err;
    if (!want_err) {
        ok &= total == body_len && !memcmp(got, body, total) && c.body_read == (long)total;
        ok &= sc_poll(&c, out, sizeof(out), &n, 5000) == SC_OK && !n;
    }
    if (strstr(wire, "Content-Type:")) {
        ok &= !strcmp(c.content_type, "application/octet-stream");
    }
    if (strstr(wire, "Connection: close")) {
        ok &= c.connection_close;
    }
    ok &= strstr(m.request, "GET /stream HTTP/1.1\r\nHost: console\r\nConnection: close\r\nUser-Agent: nlef407\r\n") == m.request;
    ok &= strstr(m.request, "\r\n\r\n") != NULL;
    if (token && *token) {
        ok &= strstr(m.request, "\r\nX-Console-Token: fixture\r\n\r\n") != NULL;
    } else {
        ok &= strstr(m.request, "X-Console-Token") == NULL;
    }
    sc_close(&c);
    return ok && m.closed == 1 && !c.req[0] && !c.token[0] && !sc_is_eof(&c);
}

static int rejected(const char *wire, int status, int err)
{
    return exchange(wire, strlen(wire), 11, NULL, "", 0, status, err);
}

static void test_http(void)
{
    printf("\n== 4. Incremental HTTP ==\n");
    static const char fixed[] = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                                "Content-Length: 5\r\n\r\nA\0D\r\n";
    static const char chunks[] = "HTTP/1.1 200 OK\r\ntRANSFER-encoding: Chunked\r\n\r\n"
                                 "a;ext=1\r\n0123456789\r\nB\r\nabcdefghijk\r\n0\r\nX-End: yes\r\n\r\n";
    static const char closed[] = "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nabcdef";
    check("Content-Length: binary data in header read; token sent",
          exchange(fixed, sizeof(fixed) - 1, 512, "fixture", "A\0D\r\n", 5, 200, 0));
    check("close-delimited, empty token omitted",
          exchange(closed, sizeof(closed) - 1, 2, "", "abcdef", 6, 200, 0));
    int ok = 1;
    for (size_t step = 1; step <= sizeof(chunks); ++step) {
        ok &= exchange(chunks, sizeof(chunks) - 1, step, NULL, "0123456789abcdefghijk", 21, 200, 0);
    }
    check("chunked all fragment widths, upper/lower hex, extensions and trailers", ok);
    check("non-200 status", rejected("HTTP/1.1 403 Forbidden\r\n\r\n", 403, -SC_ERR_HTTP_STATUS));
    char large[520];
    int prefix = snprintf(large, sizeof(large), "HTTP/1.1 200 OK\r\nX-Pad: ");
    memset(large + prefix, 'a', 508 - (size_t)prefix);
    memcpy(large + 508, "\r\n\r\ndata", 9);
    check("512-byte header accepted", exchange(large, 516, 512, NULL, "data", 4, 200, 0));
    large[508] = 'b';
    memcpy(large + 509, "\r\n\r\n", 5);
    check("513-byte header rejected", rejected(large, 200, -SC_ERR_TOO_LARGE));
    check("reject conflicting framing", rejected("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n"
          "Transfer-Encoding: chunked\r\n\r\n", 200, -SC_ERR_PROTO));
    check("reject truncated body", rejected("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\na", 200, -SC_ERR_PROTO));
    check("reject missing chunk terminator", rejected("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
          "1\r\na\r\n0\r\n", 200, -SC_ERR_PROTO));
    check("reject invalid chunk size", rejected("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
          "z\r\n", 200, -SC_ERR_PROTO));
    check("reject overflowing length", rejected("HTTP/1.1 200 OK\r\nContent-Length: 9999999999999999999999999\r\n\r\n",
          200, -SC_ERR_PROTO));
    stream_client_t c;
    sc_init(&c, &ops, NULL);
    check("reject invalid request fields",
          sc_begin(&c, "a b", 80, "/a", NULL, 0) == -SC_ERR_ARG &&
          sc_begin(&c, "a", 80, "/a\r\n", NULL, 0) == -SC_ERR_ARG &&
          sc_begin(&c, "a", 80, "/a", "a\n", 0) == -SC_ERR_ARG &&
          sc_begin(&c, large, 80, "/a", NULL, 0) == -SC_ERR_ARG);
}

int main(void)
{
    test_codec();
    test_sine();
    test_ring();
    test_arbiter();
    test_http();
    printf("==== SUMMARY: PASS=%d FAIL=%d ====\n", g_pass, g_fail);
    return g_fail != 0;
}
