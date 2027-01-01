#include "ima_adpcm.h"

static const int8_t index_delta[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8,
};

static const int16_t steps[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static int validate(const ima_block_t *b)
{
    if ((b->flags & ~IMA_FLAG_LAST) != IMA_FLAG_LOW_NIBBLE_FIRST) {
        return -IMA_ERR_FLAGS;
    }
    if (b->sample_rate != IMA_SAMPLE_RATE) {
        return -IMA_ERR_SAMPLE_RATE;
    }
    if (b->block_samples == 0 || b->block_samples > IMA_MAX_BLOCK_SAMPLES) {
        return -IMA_ERR_BLOCK_SAMPLES;
    }
    if (b->initial_step_index > 88) {
        return -IMA_ERR_STEP_INDEX;
    }
    if (b->payload_len != (b->block_samples + 1) / 2) {
        return -IMA_ERR_PAYLOAD_LEN;
    }
    return IMA_OK;
}

int ima_parse_header(const uint8_t *buf, size_t len, ima_block_t *out)
{
    if (!buf || !out || len < IMA_BLOCK_HEADER_BYTES) {
        return -IMA_ERR_SHORT_HEADER;
    }
    if (buf[0] != 'A' || buf[1] != 'D') {
        return -IMA_ERR_MAGIC;
    }
    if (buf[2] != 1) {
        return -IMA_ERR_VERSION;
    }
    int32_t predictor = le16(buf + 10);
    out->flags = buf[3];
    out->seq = le16(buf + 4);
    out->sample_rate = le16(buf + 6);
    out->block_samples = le16(buf + 8);
    out->initial_predictor = (int16_t)(predictor > INT16_MAX ? predictor - 65536 : predictor);
    out->initial_step_index = buf[12];
    out->payload_len = le16(buf + 14);
    out->payload = NULL;
    int err = validate(out);
    if (err) {
        return err;
    }
    if (buf[13] != 0) {
        return -IMA_ERR_RESERVED;
    }
    if (len - IMA_BLOCK_HEADER_BYTES < out->payload_len) {
        return -IMA_ERR_SHORT_PAYLOAD;
    }
    out->payload = buf + IMA_BLOCK_HEADER_BYTES;
    return IMA_OK;
}

int ima_decode_block(const ima_block_t *blk, int16_t *out, size_t out_cap, size_t *out_samples)
{
    if (!out_samples) {
        return -IMA_ERR_OUTPUT_TOO_SMALL;
    }
    *out_samples = 0;
    if (!blk) {
        return -IMA_ERR_SHORT_HEADER;
    }
    int err = validate(blk);
    if (err) {
        return err;
    }
    if (!blk->payload) {
        return -IMA_ERR_SHORT_PAYLOAD;
    }
    if (!out || out_cap < blk->block_samples) {
        return -IMA_ERR_OUTPUT_TOO_SMALL;
    }

    int32_t pred = blk->initial_predictor;
    int index = blk->initial_step_index;
    for (size_t i = 0; i < blk->block_samples; ++i) {
        unsigned code = (blk->payload[i / 2] >> (4 * (i % 2))) & 15u;
        int32_t step = steps[index];
        int32_t delta = step >> 3;
        if (code & 4u) {
            delta += step;
        }
        if (code & 2u) {
            delta += step >> 1;
        }
        if (code & 1u) {
            delta += step >> 2;
        }
        pred += (code & 8u) ? -delta : delta;
        pred = pred < INT16_MIN ? INT16_MIN : (pred > INT16_MAX ? INT16_MAX : pred);
        index += index_delta[code];
        index = index < 0 ? 0 : (index > 88 ? 88 : index);
        out[i] = (int16_t)pred;
    }
    *out_samples = blk->block_samples;
    return IMA_OK;
}

int ima_decode_block_buf(const uint8_t *buf, size_t len, int16_t *out, size_t out_cap, size_t *out_samples)
{
    ima_block_t b;
    if (out_samples) {
        *out_samples = 0;
    }
    int err = ima_parse_header(buf, len, &b);
    return err ? err : ima_decode_block(&b, out, out_cap, out_samples);
}

size_t ima_resync(const uint8_t *buf, size_t len, size_t from)
{
    if (!buf || from >= len) {
        return len;
    }
    for (size_t i = from; len - i >= IMA_BLOCK_HEADER_BYTES; ++i) {
        if (buf[i] == 'A') {
            ima_block_t b;
            int err = ima_parse_header(buf + i, len - i, &b);
            if (err == IMA_OK || err == -IMA_ERR_SHORT_PAYLOAD) {
                return i;
            }
        }
    }
    return len;
}
