#include "audio_arbiter.h"

void aa_init(audio_arbiter_t *a)
{
    *a = (audio_arbiter_t){0};
}

int aa_prompt_begin(audio_arbiter_t *a)
{
    int interrupted = a->owner == AA_OWNER_MUSIC;
    if (interrupted) {
        a->music_interrupted = 1;
        a->resume_music_pending = 1;
    }
    a->prompt_active = 1;
    a->owner = AA_OWNER_PROMPT;
    return interrupted;
}

int aa_prompt_end(audio_arbiter_t *a)
{
    if (!a->prompt_active) {
        return 0;
    }
    a->prompt_active = 0;
    if (a->resume_music_pending && a->music_requested == 1) {
        a->owner = AA_OWNER_MUSIC;
        return 1;
    }
    a->owner = AA_OWNER_NONE;
    a->music_interrupted = 0;
    a->resume_music_pending = 0;
    return 0;
}

int aa_music_request(audio_arbiter_t *a, int req)
{
    if (req < 0 || req > 2) {
        return 0;
    }
    a->music_requested = req;
    if (req != 2) {
        ++a->music_epoch; /* invalidate stale data even while the prompt owns DMA */
    }
    if (a->prompt_active) {
        a->resume_music_pending = req == 1;
        return 0;
    }
    a->owner = req == 1 ? AA_OWNER_MUSIC : AA_OWNER_NONE;
    a->music_interrupted = 0;
    a->resume_music_pending = 0;
    return 1;
}

int aa_music_started(audio_arbiter_t *a)
{
    if (a->prompt_active || a->music_requested != 1) {
        return 0;
    }
    a->owner = AA_OWNER_MUSIC;
    a->music_interrupted = 0;
    a->resume_music_pending = 0;
    return 1;
}

aa_owner_t aa_owner(const audio_arbiter_t *a)
{
    return a->owner;
}

int aa_music_epoch(const audio_arbiter_t *a)
{
    return (int)a->music_epoch;
}
