#pragma once
#include <stdbool.h>
typedef enum {
    XH_IDLE, XH_CONNECTING, XH_LISTENING, XH_RECORDING, XH_SENDING,
    XH_THINKING, XH_REPLY, XH_ERROR, XH_ENDED
} xh_stage_t;

#if CONFIG_HOMEHUB_LED_BACKEND_XH_S3E_SSD1306 && CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
void xh_dash_stage(xh_stage_t stage);
void xh_dash_activity(void);
void xh_dash_caption_done(void);
bool xh_dash_key(int direction);
void xh_dash_long_key(int direction);
#if defined(ESP_PLATFORM)
#include <time.h>
time_t xh_dash_display_time(void);
#endif
void xh_dash_mic(bool sending, int peak);
void xh_dash_caption(const char *utf8, bool append);
void xh_dash_caption_clear(void);
void xh_dash_error(const char *utf8);
#else
static inline void xh_dash_stage(xh_stage_t s) {(void)s;}
static inline void xh_dash_activity(void) {}
static inline void xh_dash_caption_done(void) {}
static inline bool xh_dash_key(int direction) {(void)direction;return false;}
static inline void xh_dash_long_key(int direction) {(void)direction;}
static inline void xh_dash_mic(bool s, int p) {(void)s;(void)p;}
static inline void xh_dash_caption(const char *s, bool a) {(void)s;(void)a;}
static inline void xh_dash_caption_clear(void) {}
static inline void xh_dash_error(const char *s) {(void)s;}
#endif
