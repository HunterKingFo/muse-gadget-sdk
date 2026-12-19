/* Playback ducking is only a speaker gain hint, never a wake or cancel signal. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    XH_DUCK_MIN_POWER = 3000,     /* ~-56 dBFS; ignores the quiet AEC floor */
    XH_DUCK_REF_POWER = 16384,    /* -48 dBFS, indicates a speaker worth reducing */
    XH_DUCK_START_FRAMES = 2,     /* two 32 ms AEC frames; no duck on a single pop */
    XH_DUCK_AUDIBLE_US = 140000,
    XH_DUCK_HOLD_US = 880000
};

typedef struct {
    int64_t audible_until, duck_until;
    unsigned floor_power, near_frames;
} xh_duck_t;

static inline unsigned xh_duck_power(const int16_t *p, size_t n) {
    uint64_t sum = 0;
    for (size_t i = 0; i < n; ++i) {
        const int32_t v = p[i];
        sum += (uint32_t)(v * v);
    }
    return n ? (unsigned)(sum / n) : 0;
}

static inline bool xh_duck_update(xh_duck_t *d, int64_t now, bool usable,
                                  unsigned ref_power, bool clean_ready,
                                  unsigned clean_power) {
    if (!usable) {
        *d = (xh_duck_t){0};
        return false;
    }
    if (ref_power >= XH_DUCK_REF_POWER) d->audible_until = now + XH_DUCK_AUDIBLE_US;
    if (clean_ready) {
        // Learn the room while the cleaned signal is quiet. Do not teach
        // the baseline that our own utterance is background.
        if (!d->floor_power) d->floor_power = 400;
        unsigned threshold = 6u * d->floor_power;
        if (threshold < XH_DUCK_MIN_POWER) threshold = XH_DUCK_MIN_POWER;
        if (now < d->audible_until && clean_power >= threshold) {
            if (d->near_frames < XH_DUCK_START_FRAMES) ++d->near_frames;
            if (d->near_frames == XH_DUCK_START_FRAMES)
                d->duck_until = now + XH_DUCK_HOLD_US;
        } else {
            d->near_frames = 0;
            if (clean_power < threshold) {
                unsigned background = clean_power < 1800u ? clean_power : 1800u;
                d->floor_power = (31u * d->floor_power + background + 16u) / 32u;
            }
        }
    }
    return now < d->duck_until;
}
