#include "audio_stream.h"

#include <limits.h>
#include <string.h>

static void fail(audio_stream_t *s, int error)
{
    s->last_err = error;
    s->state = AS_ERROR;
}

void as_init(audio_stream_t *s, uint8_t *ring, size_t ring_cap, size_t prefill_bytes)
{
    memset(s, 0, sizeof(*s));
    s->ring = ring;
    s->ring_cap = ring ? ring_cap : 0;
    s->prefill_bytes = prefill_bytes ? prefill_bytes : 8000;
    s->state = AS_PREFILL;
}

void as_reset(audio_stream_t *s)
{
    as_init(s, s->ring, s->ring_cap, s->prefill_bytes);
}

void as_start_fresh(audio_stream_t *s)
{
    as_reset(s);
    s->strict = 1;
}

void as_stop(audio_stream_t *s)
{
    as_reset(s);
    s->state = AS_STOPPED;
}

void as_pause(audio_stream_t *s)
{
    if (s->state == AS_PLAYING || s->state == AS_UNDERRUN || s->state == AS_PREFILL) {
        s->before_pause = s->state;
        s->state = AS_PAUSED;
    }
}

void as_resume(audio_stream_t *s)
{
    if (s->state == AS_PAUSED) {
        s->state = s->before_pause;
    }
}

as_state_t as_state(const audio_stream_t *s)
{
    return s->state;
}

int as_eof(const audio_stream_t *s)
{
    return s->state == AS_EOF;
}

void as_finish(audio_stream_t *s)
{
    s->input_done = 1;
}

size_t as_free_bytes(const audio_stream_t *s)
{
    return s->ring_cap - s->used;
}

static size_t minimum(size_t a, size_t b)
{
    return a < b ? a : b;
}

size_t as_write(audio_stream_t *s, const uint8_t *data, size_t len)
{
    if (!data || !len || s->state == AS_ERROR || s->state == AS_STOPPED) {
        return 0;
    }
    if (s->eof_seen || s->input_done) {
        fail(s, AS_ERR_TRAILING);
        return 0;
    }
    size_t n = minimum(len, as_free_bytes(s));
    if (n) {
        size_t first = minimum(n, s->ring_cap - s->head);
        memcpy(s->ring + s->head, data, first);
        memcpy(s->ring, data + first, n - first);
        s->head = (s->head + n) % s->ring_cap;
        s->used += n;
        s->bytes_written += (uint32_t)n;
    }
    return n;
}

static void peek(const audio_stream_t *s, size_t offset, uint8_t *dst, size_t n)
{
    size_t start = (s->tail + offset) % s->ring_cap;
    size_t first = minimum(n, s->ring_cap - start);
    memcpy(dst, s->ring + start, first);
    memcpy(dst + first, s->ring, n - first);
}

static void consume(audio_stream_t *s, size_t n)
{
    s->tail = (s->tail + n) % s->ring_cap;
    s->used -= n;
}

/* Probe just the header, including when it straddles the end of the ring. */
static int probe(const audio_stream_t *s, size_t offset, ima_block_t *b)
{
    uint8_t hdr[IMA_BLOCK_HEADER_BYTES];
    size_t available = s->used - offset;
    if (available < sizeof(hdr)) {
        return -IMA_ERR_SHORT_HEADER;
    }
    peek(s, offset, hdr, sizeof(hdr));
    int err = ima_parse_header(hdr, sizeof(hdr), b);
    if (err == -IMA_ERR_SHORT_PAYLOAD && available >= sizeof(hdr) + b->payload_len) {
        return IMA_OK;
    }
    return err;
}

/* Short tracks and the final refill may never reach the normal watermark. */
static int ready(const audio_stream_t *s)
{
    if (s->input_done || s->used >= s->prefill_bytes || !as_free_bytes(s)) {
        return 1;
    }
    size_t offset = 0;
    while (offset < s->used) {
        ima_block_t b;
        int err = probe(s, offset, &b);
        if (err) {
            return err != -IMA_ERR_SHORT_HEADER && err != -IMA_ERR_SHORT_PAYLOAD;
        }
        if (b.flags & IMA_FLAG_LAST) {
            return 1;
        }
        offset += IMA_BLOCK_HEADER_BYTES + b.payload_len;
    }
    return 0;
}

static int recover(audio_stream_t *s, int err)
{
    uint8_t hdr[IMA_BLOCK_HEADER_BYTES];
    s->last_err = err;
    for (size_t i = 1; i + sizeof(hdr) <= s->used; ++i) {
        if (s->ring[(s->tail + i) % s->ring_cap] != 'A') {
            continue;
        }
        peek(s, i, hdr, sizeof(hdr));
        if (ima_resync(hdr, sizeof(hdr), 0) == 0) {
            consume(s, i);
            s->have_seq = 0; /* restart at this independent block */
            return 1;
        }
    }
    fail(s, err);
    return 0;
}

/* Expand backwards in place; neither a second PCM array nor a large stack is needed. */
static void expand(audio_stream_t *s, size_t n)
{
    int16_t *x = s->stage;
    s->stage_pos = 0;
    s->stage_len = 2 * n - 1;
    if (s->eof_seen) {
        x[s->stage_len++] = x[n - 1];
    }
    for (size_t i = n - 1; i > 0; --i) {
        x[2 * i] = x[i];
        x[2 * i - 1] = (int16_t)(((int32_t)x[i - 1] + x[i]) / 2);
    }
}

static int next_block(audio_stream_t *s)
{
    uint8_t payload[IMA_MAX_BLOCK_SAMPLES / 2];
    ima_block_t b;
    for (;;) {
        int err = probe(s, 0, &b);
        if (err == -IMA_ERR_SHORT_HEADER || err == -IMA_ERR_SHORT_PAYLOAD) {
            if (s->input_done || !as_free_bytes(s)) {
                fail(s, s->used ? err : AS_ERR_NO_LAST);
            } else {
                ++s->underruns;
                s->state = AS_UNDERRUN;
            }
            return 0;
        }
        if (!err && (s->strict || s->have_seq) && b.seq != s->expect_seq) {
            err = AS_ERR_SEQ;
        }
        if (!err && s->strict && !s->have_seq && (b.initial_predictor || b.initial_step_index)) {
            err = AS_ERR_INITIAL;
        }
        if (!err) {
            break;
        }
        if (s->strict) {
            fail(s, err);
            return 0;
        }
        if (!recover(s, err)) {
            return 0;
        }
    }

    size_t bytes = IMA_BLOCK_HEADER_BYTES + b.payload_len;
    if ((b.flags & IMA_FLAG_LAST) && s->used != bytes) {
        fail(s, AS_ERR_TRAILING);
        return 0;
    }
    peek(s, IMA_BLOCK_HEADER_BYTES, payload, b.payload_len);
    b.payload = payload;
    size_t n;
    int err = ima_decode_block(&b, s->stage, IMA_MAX_BLOCK_SAMPLES, &n);
    if (err) {
        fail(s, err);
        return 0;
    }
    consume(s, bytes);
    s->have_seq = 1;
    s->expect_seq = (uint16_t)(b.seq + 1u);
    s->eof_seen = (b.flags & IMA_FLAG_LAST) != 0;
    ++s->blocks_decoded;
    s->total_samples += (uint32_t)n;
    expand(s, n);
    return 1;
}

int as_pump(audio_stream_t *s, int16_t *out, size_t frames)
{
    if (!out || !frames || frames > INT_MAX || frames > SIZE_MAX / (2 * sizeof(*out))) {
        return 0;
    }
    memset(out, 0, frames * 2 * sizeof(*out));
    if (s->state == AS_UNDERRUN) {
        s->state = AS_PREFILL;
    }
    if (s->state == AS_PREFILL && ready(s)) {
        s->state = AS_PLAYING;
    }
    size_t written = 0;
    while (s->state == AS_PLAYING && written < frames) {
        if (s->stage_pos == s->stage_len && !next_block(s)) {
            break;
        }
        int16_t sample;
        if (s->have_last) {
            sample = (int16_t)((s->last_pcm + s->stage[0]) / 2);
            s->have_last = 0;
        } else {
            sample = s->stage[s->stage_pos++];
        }
        out[2 * written] = sample;
        out[2 * written + 1] = sample;
        ++written;
        if (s->stage_pos == s->stage_len) {
            if (s->eof_seen) {
                s->state = AS_EOF;
            } else {
                s->last_pcm = sample;
                s->have_last = 1;
            }
        }
    }
    return (int)written;
}
