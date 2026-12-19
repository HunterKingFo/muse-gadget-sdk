#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct { uint32_t revision; int64_t until_ms; bool armed; } xh_ending_t;
static inline bool xh_hide_caption(xh_ending_t *clock, int64_t now_ms, uint32_t revision,
                                   bool complete, bool last_page) {
    if (!complete || !last_page) { clock->armed=false; return false; }
    if (!clock->armed || clock->revision!=revision) {
        clock->armed=true; clock->revision=revision; clock->until_ms=now_ms+8000;
    }
    return now_ms>=clock->until_ms;
}
static inline bool xh_screen_expired(int64_t now_ms, int64_t last_ms,
                                     bool idle, bool subtitle, bool review) {
    return idle && !subtitle && !review && now_ms-last_ms >= 60000;
}
static inline int xh_toggle_speaker_volume(int current,int remembered) {
    return current > 0 ? 0 : remembered > 0 && remembered <= 100 ? remembered : 60;
}
static inline bool xh_dashboard_should_sleep(int64_t now_ms,int64_t last_ms,
                                              bool idle,bool subtitle,bool review,bool always_on) {
    return !always_on && xh_screen_expired(now_ms,last_ms,idle,subtitle,review);
}
