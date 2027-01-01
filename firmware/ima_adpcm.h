/* IMA block v1: little endian, mono, header predictor is NOT a sample. */
#ifndef IMA_ADPCM_H
#define IMA_ADPCM_H

#include <stddef.h>
#include <stdint.h>

#define IMA_BLOCK_HEADER_BYTES 16
#define IMA_SAMPLE_RATE 8000
#define IMA_MAX_BLOCK_SAMPLES 1024
#define IMA_FLAG_LAST 0x01
#define IMA_FLAG_LOW_NIBBLE_FIRST 0x02

typedef struct {
    uint16_t seq;
    uint16_t block_samples;
    uint16_t sample_rate;
    uint8_t flags;
    int16_t initial_predictor;
    uint8_t initial_step_index;
    uint16_t payload_len;
    const uint8_t *payload;
} ima_block_t;

typedef enum {
    IMA_OK = 0, IMA_ERR_SHORT_HEADER, IMA_ERR_MAGIC, IMA_ERR_VERSION, IMA_ERR_FLAGS,
    IMA_ERR_SAMPLE_RATE, IMA_ERR_BLOCK_SAMPLES, IMA_ERR_STEP_INDEX, IMA_ERR_RESERVED,
    IMA_ERR_PAYLOAD_LEN, IMA_ERR_SHORT_PAYLOAD, IMA_ERR_OUTPUT_TOO_SMALL
} ima_err_t;

/* Returns 0 or -IMA_ERR_*. On SHORT_PAYLOAD the header is valid, payload is NULL. */
int ima_parse_header(const uint8_t *buf, size_t len, ima_block_t *out);
int ima_decode_block(const ima_block_t *blk, int16_t *out, size_t out_cap, size_t *out_samples);
int ima_decode_block_buf(const uint8_t *buf, size_t len, int16_t *out, size_t out_cap, size_t *out_samples);
/* Finds a complete, valid header (payload may still be in flight). */
size_t ima_resync(const uint8_t *buf, size_t len, size_t from);

#endif
