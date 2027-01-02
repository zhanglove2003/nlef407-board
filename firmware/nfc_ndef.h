#ifndef NFC_NDEF_H
#define NFC_NDEF_H

#include <stddef.h>
#include <stdint.h>
#include "app_config.h"

#define NFC_USER_BYTES 64
#ifndef NFC_UNLOCK_TOKEN
#define NFC_UNLOCK_TOKEN APP_NFC_UNLOCK_PASSWORD
#endif

typedef enum {
    NFC_REC_NONE = 0, NFC_REC_UNLOCK_TOKEN, NFC_REC_SETUP_URI, NFC_REC_CONSOLE_URI,
    NFC_REC_TEXT, NFC_REC_UNKNOWN
} nfc_rec_type_t;

enum { NFC_OK = 0, NFC_ERR_CAP = -1, NFC_ERR_ARG = -2, NFC_ERR_FMT = -3, NFC_ERR_TOO_LONG = -4 };

/* Return the complete TLV length. The remaining user bytes (up to cap) are zeroed. */
int nfc_ndef_build_text(uint8_t *out, size_t cap, const char *text);
int nfc_ndef_build_uri(uint8_t *out, size_t cap, const char *uri);
int nfc_ndef_build_setup(uint8_t *out, size_t cap);
int nfc_ndef_build_console(uint8_t *out, size_t cap, const char *url);
int nfc_ndef_parse(const uint8_t *buf, size_t len, nfc_rec_type_t *type,
                   char *uri_out, size_t uri_cap, char *text_out, size_t text_cap);
int nfc_ndef_match_unlock_token(const uint8_t *buf, size_t len);
/* Unlike legacy substring matching, only an isolated token can authorize erasure. */
int nfc_ndef_is_unlock_only(const uint8_t *buf, size_t len);

#endif /* NFC_NDEF_H */
