/* Included only by the XH-S3E OLED backend. The display task owns its
 * framebuffer; voice publishers only update the small synchronized snapshot. */
#include "xh_dash_font.inc"
#include "xh_dash_layout.h"
#include "xh_dash_caption.h"
#include "xh_dash_timing.h"
#include "esp_wifi.h"
#include <time.h>
#ifdef ESP_PLATFORM
#include "config_store.h"
#include "esp_heap_caps.h"
#include "miniz.h"
#include "voice.h"
#include <stdlib.h>
#else
#include <zlib.h>
#endif

#define XH_TEXT_CAP 1536
typedef struct {
    xh_stage_t stage;
    int64_t stage_since, caption_since, activity;
    uint32_t revision;
    bool complete, review, has_history, always_on;
    int speaker, remembered, gesture_notice;
    int64_t notice_until;
    unsigned review_page;
    bool mic;
    int peak;
    char caption[XH_TEXT_CAP];
} xh_snapshot_t;

static portMUX_TYPE xh_lock = portMUX_INITIALIZER_UNLOCKED;
static xh_snapshot_t xh_state = { .speaker = 60, .remembered = 60 };
static xh_snapshot_t xh_draw;
static char xh_history[XH_TEXT_CAP];
static bool xh_display_asleep;
static xh_ending_t xh_caption_clock;
static size_t xh_auto_page;
static int64_t xh_last_caption_since, xh_page_since;

static uint8_t xh_frame[OLED_WIDTH * OLED_PAGES];
static xh_line_t xh_rows[192];
static char xh_visible_text[3*XH_TEXT_CAP];

void xh_dash_stage(xh_stage_t stage) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&xh_lock);
    if (stage != xh_state.stage) {
        xh_state.stage = stage;
        xh_state.stage_since = now;
        xh_state.activity = now;
        if (stage != XH_IDLE && stage != XH_ENDED && stage != XH_ERROR) xh_state.review = false;
    }
    if (stage != XH_LISTENING && stage != XH_RECORDING) {
        xh_state.mic = false;
        xh_state.peak = 0;
    }
    portEXIT_CRITICAL(&xh_lock);
}

static bool xh_stage_quiet(xh_stage_t s) {
    return s == XH_IDLE || s == XH_ENDED || s == XH_ERROR;
}

void xh_dash_activity(void) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&xh_lock);
    xh_state.activity = now;
    xh_state.review = false;
    portEXIT_CRITICAL(&xh_lock);
}

static bool xh_live_reply(xh_stage_t stage) {
#ifdef ESP_PLATFORM
    return stage == XH_REPLY && voice_can_barge_in();
#else
    (void)stage;
    return false;
#endif
}

bool xh_dash_key(int direction) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&xh_lock);
    xh_state.activity = now;
    bool used = direction == 0;
    xh_stage_t stage = xh_state.stage;
    if (direction == 0 && xh_stage_quiet(xh_state.stage)) {
        xh_state.review = !xh_state.review;
        xh_state.review_page = 0;
    } else if (direction && xh_state.review) {
        used = true;
        if (direction > 0 && xh_state.review_page < 95) ++xh_state.review_page;
        if (direction < 0 && xh_state.review_page) --xh_state.review_page;
    }
    portEXIT_CRITICAL(&xh_lock);
#ifdef ESP_PLATFORM
    // Never call into the voice task with the dashboard lock held.
    if (direction == 0 && xh_live_reply(stage)) voice_request_barge_in();
#else
    (void)stage;
#endif
    return used;
}

void xh_dash_long_key(int direction) {
    if (!direction || xh_dash_key(direction)) return;
    int64_t now=esp_timer_get_time();
    if (direction > 0) {
        portENTER_CRITICAL(&xh_lock);
        bool enabled=xh_state.always_on=!xh_state.always_on;
        xh_state.gesture_notice=enabled ? 1 : 2;
        xh_state.notice_until=now+2200000;
        portEXIT_CRITICAL(&xh_lock);
#ifdef ESP_PLATFORM
        if (!config_set_str("xh_lit",enabled ? "1" : "0"))
            ESP_LOGW(TAG,"XH OLED could not save lighting preference");
        ESP_LOGI(TAG,"XH OLED always on %s",enabled ? "on" : "off");
#endif
        return;
    }
    int remembered,current;
    portENTER_CRITICAL(&xh_lock);
    current=xh_state.speaker;
    remembered=xh_state.remembered;
    portEXIT_CRITICAL(&xh_lock);
    int next=xh_toggle_speaker_volume(current,remembered);
#ifdef ESP_PLATFORM
    cJSON *params=cJSON_CreateObject();
    if (!params || !cJSON_AddNumberToObject(params,"volume",next)) {
        cJSON_Delete(params);
        return;
    }
    cJSON *res=voice_configure_command(params);
    bool ok=cJSON_IsTrue(cJSON_GetObjectItem(res,"ok"));
    cJSON_Delete(res);
    cJSON_Delete(params);
    if (!ok) return;
    if (!next && current > 0 && current <= 100) {
        char buf[5];
        snprintf(buf,sizeof(buf),"%d",current);
        if (!config_set_str("xh_vol_restore",buf))
            ESP_LOGW(TAG,"XH OLED could not persist previous volume");
    }
    ESP_LOGI(TAG,"XH knob volume %d",next);
#else
    portENTER_CRITICAL(&xh_lock);
    xh_state.speaker=next;
    portEXIT_CRITICAL(&xh_lock);
#endif
    portENTER_CRITICAL(&xh_lock);
    xh_state.gesture_notice=next ? 4 : 3;
    xh_state.notice_until=now+2200000;
    portEXIT_CRITICAL(&xh_lock);
}

#ifdef ESP_PLATFORM
static void xh_dash_options_init(void) {
    char buf[8];
    if (config_get_str("xh_lit",buf,sizeof(buf))) xh_state.always_on=strcmp(buf,"1")==0;
    if (config_get_str("xh_vol_restore",buf,sizeof(buf))) {
        long v=strtol(buf,NULL,10);
        if (v>0 && v<=100) xh_state.remembered=(int)v;
    }
}
static void xh_dash_volume_changed(int volume) {
    portENTER_CRITICAL(&xh_lock);
    xh_state.speaker=volume;
    if (volume>0) xh_state.remembered=volume;
    portEXIT_CRITICAL(&xh_lock);
}
#endif

void xh_dash_caption_done(void) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&xh_lock);
    if (xh_state.caption[0] && !xh_state.complete) {
        xh_state.complete = true;
        xh_state.activity = now;
        memcpy(xh_history, xh_state.caption, strlen(xh_state.caption)+1);
        xh_state.has_history = true;
    }
    portEXIT_CRITICAL(&xh_lock);
}

void xh_dash_mic(bool sending, int peak) {
    portENTER_CRITICAL(&xh_lock);
    xh_state.mic = sending;
    xh_state.peak = sending ? peak : 0;
    portEXIT_CRITICAL(&xh_lock);
}

void xh_dash_caption_clear(void) {
    portENTER_CRITICAL(&xh_lock);
    xh_state.caption[0] = 0;
    xh_state.caption_since = 0;
    xh_state.complete = false;
    ++xh_state.revision;
    portEXIT_CRITICAL(&xh_lock);
}

void xh_dash_caption(const char *str, bool append) {
    if (!str || !*str) return;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&xh_lock);
    if (!append && strcmp(xh_state.caption, str)==0) {
        portEXIT_CRITICAL(&xh_lock);
        return;
    }
    size_t start = append ? strlen(xh_state.caption) : 0;
    size_t at = start;
    const char *p = str;
    while (*p) {
        uint32_t cp;
        size_t bytes = xh_utf8_next(p, &cp);
        if (at + bytes >= XH_TEXT_CAP) break;
        memcpy(xh_state.caption + at, p, bytes);
        p += bytes;
        at += bytes;
    }
    xh_state.caption[at] = 0;
    if (!xh_state.caption_since) xh_state.caption_since = now;
    xh_state.complete = false;
    xh_state.activity = now;
    ++xh_state.revision;
    portEXIT_CRITICAL(&xh_lock);
}

void xh_dash_error(const char *detail) {
    const char *translated = "語音暫時無法使用";
    if (detail && (strstr(detail, "microphone") || strstr(detail, "MICROPHONE"))) translated = "麥克風無回應";
    else if (detail && (strstr(detail, "TIMEOUT") || strstr(detail, "timeout"))) translated = "等待逾時，請重試";
    else if (detail && strstr(detail, "NO REPLY")) translated = "沒有收到回覆";
    xh_dash_stage(XH_ERROR);
    xh_dash_caption(translated, false);
    portENTER_CRITICAL(&xh_lock);
    xh_state.complete = true; // Clear the warning normally, but do not overwrite reply history.
    portEXIT_CRITICAL(&xh_lock);
}

static void xh_px(int x, int y) {
    if ((unsigned)x < OLED_WIDTH && (unsigned)y < OLED_HEIGHT)
        xh_frame[(y / 8) * OLED_WIDTH + x] |= 1u << (y % 8);
}

static void xh_rect(int x, int y, int w, int h) {
    for (int row = 0; row < h; ++row)
        for (int col = 0; col < w; ++col) xh_px(x + col, y + row);
}

static void xh_hollow(int x, int y, int w, int h) {
    xh_rect(x,y,w,1); xh_rect(x,y+h-1,w,1);
    xh_rect(x,y,1,h); xh_rect(x+w-1,y,1,h);
}

static void xh_ascii(unsigned ch, int x, int y) {
    if (ch < PIXEL_FONT_FIRST || ch > PIXEL_FONT_LAST) ch = '?';
    const uint8_t *glyph = pixel_font[ch - PIXEL_FONT_FIRST];
    for (int dx = 0; dx < PIXEL_FONT_WIDTH; ++dx)
        for (int dy = 0; dy < PIXEL_FONT_HEIGHT; ++dy)
            if ((glyph[dx] >> dy) & 1) xh_px(x+dx,y+dy);
}

// Single-owner: only the OLED drawing task uses these caches. The inflater
// and 8 KiB block cache are in PSRAM, not the small LED task's stack.
#define XH_CJK_BLOCK_BYTES (XH_CJK_BLOCK_GLYPHS * 32)
static const uint8_t *xh_glyph_bitmap(size_t index, size_t count) {
    typedef struct {
        uint8_t bytes[2][XH_CJK_BLOCK_BYTES];
#ifdef ESP_PLATFORM
        tinfl_decompressor decoder;
#endif
    } xh_font_scratch_t;
#ifdef ESP_PLATFORM
    static xh_font_scratch_t *scratch;
    if (!scratch) scratch = heap_caps_malloc(sizeof(*scratch), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!scratch) return NULL;
#else
    static xh_font_scratch_t storage;
    xh_font_scratch_t *scratch = &storage;
#endif
    static size_t cached[2] = { SIZE_MAX, SIZE_MAX };
    static unsigned victim;
    const size_t block = index / XH_CJK_BLOCK_GLYPHS;
    const size_t offset = (index % XH_CJK_BLOCK_GLYPHS) * 32;
    for (unsigned i = 0; i < 2; i++) {
        if (cached[i] == block) {
            victim = i ^ 1u;
            return scratch->bytes[i] + offset;
        }
    }
    const size_t remaining = count - block * XH_CJK_BLOCK_GLYPHS;
    const size_t expected = remaining < XH_CJK_BLOCK_GLYPHS ? remaining * 32 : XH_CJK_BLOCK_BYTES;
    size_t input = xh_cjk_offsets[block + 1] - xh_cjk_offsets[block];
    const uint8_t *src = xh_cjk_pack + xh_cjk_offsets[block];
    uint8_t *dst = scratch->bytes[victim];
    cached[victim] = SIZE_MAX;
#ifdef ESP_PLATFORM
    size_t length = sizeof(scratch->bytes[0]);
    tinfl_init(&scratch->decoder);
    if (tinfl_decompress(&scratch->decoder, src, &input, dst, dst, &length,
                         TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF)
        != TINFL_STATUS_DONE || length != expected) return NULL;
#else
    uLongf length = sizeof(scratch->bytes[0]);
    if (uncompress(dst, &length, src, input) != Z_OK || length != expected) return NULL;
#endif
    cached[victim] = block;
    victim ^= 1u;
    return dst + offset;
}

static void xh_glyph(uint32_t cp, int x, int y) {
    if (cp < 128) { xh_ascii(cp,x,y+4); return; }
    size_t lo = 0, hi = sizeof(xh_cjk_codes)/sizeof(xh_cjk_codes[0]);
    size_t count = hi;
    while (lo < hi) {
        size_t mid = lo + (hi-lo)/2;
        if (xh_cjk_codes[mid] < cp) lo = mid+1; else hi = mid;
    }
    if (lo >= count || xh_cjk_codes[lo] != cp) { xh_hollow(x+3,y+3,10,10); return; }
    const uint8_t *bits = xh_glyph_bitmap(lo, count);
    if (!bits) { xh_hollow(x+3,y+3,10,10); return; }
    for (int dy=0;dy<16;dy++) for (int dx=0;dx<16;dx++)
        if ((bits[2*dy+dx/8] >> (7-dx%8)) & 1) xh_px(x+dx,y+dy);
}

static void xh_text(const char *p, size_t size, int x, int y, int limit) {
    size_t i=0;
    while (i<size) {
        uint32_t cp;
        size_t step = xh_utf8_next(p+i,&cp);
        int w = xh_cell_px(cp);
        if (!step || x+w > limit) break;
        xh_glyph(cp,x,y);
        x += w;
        i += step;
    }
}

static void xh_small(const char *s, int x, int y) {
    for (; *s; s++,x+=6) xh_ascii((uint8_t)*s,x,y);
}

static void xh_top(int64_t now, int volume, bool mic, bool recording) {
    static int bars;
    static int64_t next_rssi;
    if (now >= next_rssi) {
        wifi_ap_record_t ap;
        bars = 0;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK)
            bars = ap.rssi >= -55 ? 4 : ap.rssi >= -67 ? 3 : ap.rssi >= -76 ? 2 : 1;
        next_rssi = now + 1000000;
    }
    for (int i=0;i<4;i++) {
        if (i<bars) xh_rect(1+i*3,5-i,2,2+i);
        else xh_px(1+i*3,6);
    }
#ifdef ESP_PLATFORM
    time_t local = xh_dash_display_time();
#else
    time_t local = time(NULL);
#endif
    char stamp[8] = "--:--", vol[6];
    if (local >= 1704067200) {
        local += 8 * 3600; // Taiwan time, independent of the device C library timezone.
        struct tm tw;
        if (gmtime_r(&local,&tw)) strftime(stamp,sizeof(stamp),"%H:%M",&tw);
    }
    xh_small(stamp,26,0);
    // Speaker icon; at zero use an x. Mic has a separate slash when not sending.
    xh_rect(71,2,2,3); xh_rect(73,1,2,5);
    if (volume == 0) {
        for (int i=0;i<5;i++) {xh_px(77+i,1+i); xh_px(81-i,1+i);}
    } else {xh_px(77,2);xh_px(78,3);xh_px(77,4);}
    snprintf(vol,sizeof(vol),"%d%%",volume);
    xh_small(vol,83,0);
    xh_hollow(113,0,3,5); xh_rect(112,4,5,1); xh_rect(114,5,1,2);
    if (!mic) for (int i=0;i<6;i++) xh_px(117-i,i);
    if (recording && mic) xh_rect(123,2,3,3);
    xh_rect(0,8,128,1);
}

static void xh_dashboard_power(bool off) {
    if (off==xh_display_asleep || !s_oled) return;
    uint8_t command = off ? 0xae : 0xaf;
    if (oled_cmds(&command,1)==ESP_OK) {
        xh_display_asleep=off;
#ifdef ESP_PLATFORM
        ESP_LOGI(TAG, "XH OLED %s", off ? "sleep" : "wake");
#endif
        if (!off) s_oled_dirty=true;
    }
}

static void xh_dashboard_render(led_state_t conn, int volume) {
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&xh_lock);
    if (xh_state.review && now-xh_state.activity>=25000000) xh_state.review=false;
    xh_draw = xh_state;
    if (xh_draw.review) {
        // Only the latest completed reply is available on-device; RAM only.
        size_t n = strlen(xh_history);
        memcpy(xh_draw.caption,xh_history,n+1);
    }
    portEXIT_CRITICAL(&xh_lock);

    bool online = conn == LED_STATE_WS_CONNECTED;
    xh_caption_normalize(xh_visible_text,sizeof(xh_visible_text),xh_draw.caption);
    size_t rows = xh_layout_lines(xh_visible_text,xh_rows,sizeof(xh_rows)/sizeof(xh_rows[0]));
    size_t pages = xh_layout_pages(rows);
    int64_t now_ms = now/1000;
    size_t page=0;
    if (xh_draw.review) {
        page = !pages ? 0 : xh_draw.review_page>=pages ? pages-1 : xh_draw.review_page;
        if (page != xh_draw.review_page) {
            portENTER_CRITICAL(&xh_lock);
            if (xh_state.review && xh_state.review_page==xh_draw.review_page) xh_state.review_page=page;
            portEXIT_CRITICAL(&xh_lock);
        }
    } else {
        if (xh_draw.caption_since!=xh_last_caption_since || (pages && xh_auto_page>=pages)) {
            xh_last_caption_since=xh_draw.caption_since;
            xh_auto_page=0;
            xh_page_since=now_ms;
        }
        if (!pages || xh_auto_page+1>=pages) {
            // Time spent waiting on the last *available* page does not count toward a page that hasn't arrived.
            xh_page_since=now_ms;
        } else if (now_ms-xh_page_since>=3800) {
            ++xh_auto_page;
            xh_page_since=now_ms;
        }
        page=xh_auto_page;
    }
    static uint32_t last_hidden_revision=UINT32_MAX;
    bool hidden = !xh_draw.review &&
        xh_hide_caption(&xh_caption_clock,now_ms,xh_draw.revision,xh_draw.complete,
                        pages && page+1>=pages);
    if (hidden) {
        rows=0;
        if (last_hidden_revision!=xh_draw.revision) {
            last_hidden_revision=xh_draw.revision;
#ifdef ESP_PLATFORM
            ESP_LOGI(TAG, "XH OLED subtitle hidden");
#endif
        }
    }
    bool sleep = online && xh_dashboard_should_sleep(now_ms,xh_draw.activity/1000,
                                   xh_stage_quiet(xh_draw.stage),rows!=0,xh_draw.review,xh_draw.always_on);
    xh_dashboard_power(sleep);
    if (sleep) return;
    memset(xh_frame,0,sizeof(xh_frame));
    xh_stage_t stage = xh_draw.stage;
    bool mic = online && xh_draw.mic;
    xh_top(now, volume, mic, stage == XH_RECORDING);
    static const char *const names[] = {
        [XH_IDLE]="待命", [XH_CONNECTING]="通話連線中", [XH_LISTENING]="聆聽中",
        [XH_RECORDING]="錄音中", [XH_SENDING]="送出中", [XH_THINKING]="等回覆",
        [XH_REPLY]="回覆中", [XH_ERROR]="出錯", [XH_ENDED]="已掛斷",
    };
    if ((unsigned)stage >= sizeof(names)/sizeof(names[0])) stage = XH_IDLE;
    const char *name = online ? (xh_draw.review ? "回看上一則" : names[stage])
                             : conn == LED_STATE_ERROR ? "連線出錯" : "重連中";
    if (online && !xh_draw.review && xh_stage_quiet(stage) && now<xh_draw.notice_until) {
        switch (xh_draw.gesture_notice) {
            case 1: name="螢幕常亮"; break;
            case 2: name="自動熄屏"; break;
            case 3: name="喇叭靜音"; break;
            case 4: name="音量已恢復"; break;
        }
    }
    const bool interruptible = online && !xh_draw.review && xh_live_reply(stage);
    xh_text(name,strlen(name),0,interruptible ? 9 : 10,96);
    if (interruptible) xh_small("HOLD +/-",0,25);
    if (online && stage != XH_IDLE && stage != XH_ENDED && stage != XH_ERROR) {
        int64_t elapsed = (now-xh_draw.stage_since)/1000000;
        unsigned sec = (unsigned)(elapsed < 0 ? 0 : elapsed > 999 ? 999 : elapsed);
        char seconds[8]; snprintf(seconds,sizeof(seconds),"%us",sec);
        xh_small(seconds,104,13);
    }
    if (mic) {
        int peak = xh_draw.peak < 0 ? 0 : xh_draw.peak > 12000 ? 12000 : xh_draw.peak;
        int lit = (peak * 12 + 11999)/12000;
        for (int i=0;i<12;i++) {
            if (i<lit) xh_rect(i*8,27,6,3);
            else xh_rect(i*8,29,6,1);
        }
    }
    if (!rows && !hidden) {
        if (xh_draw.review) {
            const char *hint = "尚無回覆";
            xh_text(hint,strlen(hint),0,32,128);
        } else if (online && stage == XH_LISTENING) {
            const char *hint = "請說話";
            xh_text(hint,strlen(hint),0,32,128);
        } else if (online && (stage == XH_IDLE || stage == XH_ENDED)) {
            const char *tap = "短按通話", *hold = "長按錄音";
            xh_text(tap,strlen(tap),0,32,128);
            xh_text(hold,strlen(hold),0,48,128);
        }
    } else if (rows) {
        for (size_t i=0;i<2 && page*2+i<rows;i++) {
            xh_line_t l=xh_rows[page*2+i];
            xh_text(xh_visible_text+l.start,l.end-l.start,0,32+16*(int)i,128);
        }
        if (xh_layout_pages(rows)>1) {
            char index[9]; snprintf(index,sizeof(index),"%u/%u",(unsigned)(page+1),(unsigned)xh_layout_pages(rows));
            xh_small(index,128-6*(int)strlen(index),24);
        }
    }
    if (memcmp(s_oled_fb,xh_frame,sizeof(xh_frame))) {
        memcpy(s_oled_fb,xh_frame,sizeof(xh_frame));
        s_oled_dirty=true;
    }
    s_oled_status=NULL; // Pairing mode must redraw on its next frame.
    oled_flush();
}
