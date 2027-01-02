/* Pure ownership policy; call on the player thread or under one lock. */
#ifndef AUDIO_ARBITER_H
#define AUDIO_ARBITER_H

#include <stdint.h>

typedef enum { AA_OWNER_NONE = 0, AA_OWNER_PROMPT, AA_OWNER_MUSIC } aa_owner_t;

typedef struct {
    aa_owner_t owner;
    int music_requested; /* 0 stop, 1 play, 2 pause */
    int music_interrupted;
    int prompt_active;
    int resume_music_pending;
    uint32_t music_epoch;
} audio_arbiter_t;

void aa_init(audio_arbiter_t *a);
int aa_prompt_begin(audio_arbiter_t *a); /* 1: stop music immediately */
int aa_prompt_end(audio_arbiter_t *a);   /* 1: prefill music again */
int aa_music_request(audio_arbiter_t *a, int req);
int aa_music_started(audio_arbiter_t *a);
aa_owner_t aa_owner(const audio_arbiter_t *a);
int aa_music_epoch(const audio_arbiter_t *a);

#endif
