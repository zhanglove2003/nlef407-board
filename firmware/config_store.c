#include "config_store.h"

#include <string.h>

/* EEPROM 0..223: two LE records; 224..255 reserved. No native struct padding. */
enum { PAGE = 8, SLOT = 112, SEQ = 8, SSID = 12, PWD = 45, CRC = 110 };

/* CRC-16/CCITT-FALSE: poly 0x1021, init 0xffff, no reflection or xorout. */
static uint16_t checksum(const uint8_t *data)
{
    uint16_t crc = 0xffff;
    for (unsigned i = 0; i < CRC; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
        }
    }
    return crc;
}

static int valid(const uint8_t *slot)
{
    return !memcmp(slot, "NLCF", 4) && slot[4] == 1 && slot[SSID] &&
           memchr(slot + SSID, 0, CFG_SSID_MAX + 1) && memchr(slot + PWD, 0, CFG_PWD_MAX + 1) &&
           checksum(slot) == (slot[CRC] | (slot[CRC + 1] << 8));
}

static uint32_t sequence(const uint8_t *slot)
{
    return slot[SEQ] | ((uint32_t)slot[SEQ + 1] << 8) |
           ((uint32_t)slot[SEQ + 2] << 16) | ((uint32_t)slot[SEQ + 3] << 24);
}

/* Fail closed on read errors: never treat a bus failure as an empty EEPROM. */
static int latest(const cfg_store_io_t *io, uint8_t slots[2][SLOT])
{
    for (int i = 0; i < 2; ++i) {
        if (io->read(io->ctx, i * SLOT, slots[i], SLOT)) return CFG_ERR_IO;
    }
    if (!valid(slots[0])) return valid(slots[1]) ? 1 : CFG_ERR_EMPTY;
    if (!valid(slots[1])) return 0;
    uint32_t diff = sequence(slots[1]) - sequence(slots[0]);
    return diff != 0 && diff < 0x80000000u;
}

int cfg_store_load(const cfg_store_io_t *io, wifi_cfg_t *out)
{
    uint8_t slots[2][SLOT];
    if (!io || !io->read || !out) return CFG_ERR_ARG;
    int i = latest(io, slots);
    if (i < 0) return i;
    out->flags = slots[i][5];
    out->seq = sequence(slots[i]);
    memcpy(out->ssid, slots[i] + SSID, sizeof(out->ssid));
    memcpy(out->pwd, slots[i] + PWD, sizeof(out->pwd));
    return CFG_OK;
}

int cfg_store_save(const cfg_store_io_t *io, const wifi_cfg_t *cfg)
{
    uint8_t slots[2][SLOT], data[SLOT] = {0};
    if (!io || !io->read || !io->write || !cfg || !cfg->ssid[0] ||
        !memchr(cfg->ssid, 0, sizeof(cfg->ssid)) || !memchr(cfg->pwd, 0, sizeof(cfg->pwd))) {
        return CFG_ERR_ARG;
    }
    int old = latest(io, slots);
    if (old < 0 && old != CFG_ERR_EMPTY) return old;
    /* Both strings are bounded and terminated by the checks above and valid(). */
    if (old >= 0 && slots[old][5] == cfg->flags &&
        !strcmp((const char *)slots[old] + SSID, cfg->ssid) &&
        !strcmp((const char *)slots[old] + PWD, cfg->pwd)) {
        return CFG_OK;
    }
    int dest = old == 0 ? 1 : 0;
    uint16_t addr = dest * SLOT;
    uint32_t seq = old < 0 ? 1 : sequence(slots[old]) + 1;
    /* Invalidate stale magic first. Commit the header page last, leaving old untouched. */
    if (!memcmp(slots[dest], "NLCF", 4) && io->write(io->ctx, addr, data, 4)) return CFG_ERR_IO;
    memcpy(data, "NLCF", 4);
    data[4] = 1;
    data[5] = cfg->flags;
    for (int i = 0; i < 4; ++i) data[SEQ + i] = (uint8_t)(seq >> (8 * i));
    memcpy(data + SSID, cfg->ssid, strlen(cfg->ssid));
    memcpy(data + PWD, cfg->pwd, strlen(cfg->pwd));
    uint16_t crc = checksum(data);
    data[CRC] = (uint8_t)crc;
    data[CRC + 1] = (uint8_t)(crc >> 8);
    for (int offset = SLOT - PAGE; offset >= 0; offset -= PAGE) {
        if (io->write(io->ctx, addr + offset, data + offset, PAGE)) return CFG_ERR_IO;
    }
    int read_error = io->read(io->ctx, addr, slots[dest], SLOT);
    if (read_error || !valid(slots[dest]) || memcmp(slots[dest], data, SLOT)) {
        /* Do not leave an unacknowledged save as the next boot record. */
        const uint8_t invalid[4] = {0};
        if (io->write(io->ctx, addr, invalid, sizeof(invalid)) || read_error) return CFG_ERR_IO;
        return CFG_ERR_VERIFY;
    }
    return CFG_OK;
}

int cfg_store_erase(const cfg_store_io_t *io)
{
    const uint8_t empty[4] = {0};
    if (!io || !io->write) return CFG_ERR_ARG;
    int first = io->write(io->ctx, 0, empty, sizeof(empty));
    int second = io->write(io->ctx, SLOT, empty, sizeof(empty));
    return first || second ? CFG_ERR_IO : CFG_OK;
}
