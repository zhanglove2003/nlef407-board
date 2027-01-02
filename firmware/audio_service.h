/* Monitor/MQTT interface; commands never do network or player I/O. */
#ifndef AUDIO_SERVICE_H
#define AUDIO_SERVICE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AUDIO_MUSIC_STOPPED = 0,
    AUDIO_MUSIC_PLAYING = 1,
    AUDIO_MUSIC_PAUSED = 2,
    AUDIO_MUSIC_PREFETCH = 3
} audio_music_state_t;

#define AUDIO_CMD_STOP  0
#define AUDIO_CMD_PLAY  1
#define AUDIO_CMD_PAUSE 2
#define AUDIO_CMD_NEXT  3

int audio_service_init(uint32_t now_ms);
void audio_service_deinit(void);
void audio_service_tick(uint32_t now_ms);
int audio_service_play_prompt(int voice_id);
/* PLAY resumes a paused track of the same ID. NEXT always starts a new stream. */
int audio_service_music_cmd(int cmd, const char *track_id, int volume, uint32_t now_ms);
int audio_service_set_volume(int volume);
int audio_service_music_state(void);
/* Borrowed until the next command on the monitor task; copy before retaining. */
const char *audio_service_track_id(void);
int audio_service_volume(void);
/* Completion is detected by the owner; repeated notifications are harmless. */
void audio_service_on_prompt_done(void);

#ifdef __cplusplus
}
#endif
#endif
