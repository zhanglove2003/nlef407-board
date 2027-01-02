/* Single-owner stream. Serialize calls externally if producer and consumer differ. */
#ifndef AUDIO_STREAM_H
#define AUDIO_STREAM_H

#include "ima_adpcm.h"

typedef enum {
    AS_STOPPED = 0, AS_PREFILL, AS_PLAYING, AS_PAUSED, AS_UNDERRUN, AS_EOF, AS_ERROR
} as_state_t;

/* last_err also carries negative ima_err_t codes. */
#define AS_ERR_SEQ      (-100)
#define AS_ERR_TRAILING (-101)
#define AS_ERR_NO_LAST  (-102)
#define AS_ERR_INITIAL  (-103)

typedef struct {
    uint8_t *ring;
    size_t ring_cap, head, tail, used, prefill_bytes;
    as_state_t state;
    int last_err;
    uint16_t expect_seq;
    int have_seq, eof_seen;
    uint32_t blocks_decoded, total_samples; /* 8 kHz input samples */
    int16_t stage[2 * IMA_MAX_BLOCK_SAMPLES];
    size_t stage_len, stage_pos;
    int32_t last_pcm;
    int have_last; /* pending midpoint before the next block */
    uint32_t underruns, bytes_written;
    int input_done;
    as_state_t before_pause;
    int strict;
} audio_stream_t;

/* Keep the stream off small task stacks. Ring must fit the largest incoming block. */
void as_init(audio_stream_t *s, uint8_t *ring, size_t ring_cap, size_t prefill_bytes);
/* init/reset allow a known resume boundary (arbitrary first seq) and resync. */
void as_reset(audio_stream_t *s);
/* For a fresh HTTP stream require seq/predictor/index = 0/0/0, no resync. */
void as_start_fresh(audio_stream_t *s);
size_t as_write(audio_stream_t *s, const uint8_t *data, size_t len);
/* Signal transport EOF after the last write, so truncation can be detected. */
void as_finish(audio_stream_t *s);
void as_pause(audio_stream_t *s);
void as_resume(audio_stream_t *s);
void as_stop(audio_stream_t *s);
/* Always fills frames * 2 PCM16 slots. Return excludes silence padding. */
int as_pump(audio_stream_t *s, int16_t *out, size_t frames);
as_state_t as_state(const audio_stream_t *s);
int as_eof(const audio_stream_t *s);
size_t as_free_bytes(const audio_stream_t *s);

#endif
