#ifndef TEST_PROV_ESP_H
#define TEST_PROV_ESP_H
#include <stdint.h>
typedef struct { uint8_t mac[6]; } esp_ap_info;
int EspWifiApGetInfo(esp_ap_info *info);
int EspWifiStaDisconnect(void);
#endif
