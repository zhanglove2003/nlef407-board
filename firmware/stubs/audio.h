/*
 * firmware/stubs/audio.h — 主机侧语法检查用最小 stub
 * 真实文件：device/board/newland/nlef407/liteos_m/drivers/audio/include/core/audio_dev.h
 */
#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define I2S_TX_DMA_BUF_SIZE 8192
#define AUDIO_RET_OK        0
#define AUDIO_RET_ERR      -1

int AudioInit(void);
int AduioDeInit(void);
int AduioHPvolSet(int LeftVal, int RightVal);
int AudioSPKvolSet(int val);
int AudioGetStatus(void);
int AudioSetSamplerate(uint32_t samplerate);

int AudioPlayerOpen(void);
int AudioPlayerStart(void);
int AudioPlayerPause(void);
int AudioPlayerStop(void);
int AudioPlayerClose(void);
int AudioPlayerGetSendStatus(void);
void AudioPlayerSendStatusClear(void);
uint8_t *AudioPlayerGetDmaAddr(int val);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_H */
