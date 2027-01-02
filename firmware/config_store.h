#ifndef CONFIG_STORE_H
#define CONFIG_STORE_H

#include <stddef.h>
#include <stdint.h>

#define CFG_SSID_MAX 32
#define CFG_PWD_MAX 64

typedef struct {
    char ssid[CFG_SSID_MAX + 1];
    char pwd[CFG_PWD_MAX + 1];
    uint8_t flags;
    uint32_t seq;
} wifi_cfg_t;

/* I/O returns zero after the transaction (and EEPROM write cycle) completes. */
typedef struct {
    int (*read)(void *ctx, uint16_t addr, uint8_t *buf, size_t len);
    int (*write)(void *ctx, uint16_t addr, const uint8_t *buf, size_t len);
    void *ctx;
} cfg_store_io_t;

enum { CFG_OK = 0, CFG_ERR_EMPTY = -1, CFG_ERR_ARG = -2, CFG_ERR_IO = -3, CFG_ERR_VERIFY = -4 };

int cfg_store_load(const cfg_store_io_t *io, wifi_cfg_t *out);
/* CFG_OK also means unchanged: identical SSID, pwd and flags on the newest valid
 * slot skip all writes and keep its sequence. Input seq and string padding are
 * ignored. The input is never updated; use cfg_store_load for the stored seq. */
int cfg_store_save(const cfg_store_io_t *io, const wifi_cfg_t *cfg);
/* Logical erase: invalidates both slots, not a secure wipe. */
int cfg_store_erase(const cfg_store_io_t *io);

#endif /* CONFIG_STORE_H */
