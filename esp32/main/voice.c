/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "voice.h"

#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "button.h"
#include "config_store.h"
#include "led_status.h"
#include "link_pairing.h"
#include "muse_chat.h"
#include "voice_board.h"
#include "voice_muse_chat.h"
#include "voice_player.h"
#include "xh_dashboard.h"
// "Hey Muse" on this (Link) voice path, through wake_word.c; the full UI
// has its own glue (components/muse/muse_wakeword_glue.c).
#define VOICE_WAKE_WORD (CONFIG_MUSE_WAKEWORD_ENABLE && !CONFIG_MUSE_ENABLED)
#define XH_WAKE_CALL (VOICE_WAKE_WORD && CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI && CONFIG_MUSE_REALTIME_VOICE)
#if VOICE_WAKE_WORD
#include "wake_word.h"
#endif
#if CONFIG_MUSE_REALTIME_VOICE
#include "muse_voice_call.h"
#include "muse_voice_call_core.h"
#endif
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
#include "muse_aec.h"
#include "xh_echo_diag.h"
#include "xh_barge_duck.h"
#include <math.h>
#endif
#if CONFIG_MUSE_GADGET_BLE_AUDIO
#include "mg_voice.h"
#include "mgcommands.h"
#else
#define MG_VOICE_ENCODER_STACK 0   // no musegadgets BLE capture, so no codec of its own on the voice task
#endif

#include "muse_vol_word.h"   // the bench volume's vol=, header-only

static const char *TAG = "link.voice";

#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
// Live emits snapshots of its current UTF-8 page, not raw text deltas.
static void dashboard_caption(char previous[96], const char *text) {
    if (!*text) return;
    size_t have = strlen(previous), n = strlen(text), prefix = 0;
    if (have && n <= have && !strncmp(previous, text, n)) return;
    if (!strncmp(previous, text, have)) prefix = have;
    if (!prefix && have && isalnum((unsigned char)previous[have - 1]) && isalnum((unsigned char)text[0])) {
        char spaced[98];
        snprintf(spaced, sizeof(spaced), " %s", text);
        xh_dash_caption(spaced, true);
    } else if (prefix < n) {
        xh_dash_caption(text + prefix, true);
    }
    strlcpy(previous, text, 96);
}

void muse_chat_xh_note_observe(void (*observer)(const char *));
static void dashboard_note_snapshot(const char *text) {
    if (*text) xh_dash_caption(text, false);
    else xh_dash_caption_clear();
}
#endif

#define KEY_VOLUME          "voice_volume"
#define DEFAULT_VOLUME      60
// Volume change per detent of the dial.
#define VOLUME_STEP         5
// Store a dialled volume once the dial has rested this long.
#define VOLUME_SAVE_MS      2000
#define DIAL_POLL_MS        20

#define CAPTURE_MAX_MS      15000
#define CAPTURE_MIN_MS      300
#define CAPTURE_CHUNK       (VOICE_MIC_RATE / 50)      // 20 ms
#define CAPTURE_MAX         (VOICE_MIC_RATE * CAPTURE_MAX_MS / 1000)
// Keep listening briefly after release so the last word is not clipped.
#define RELEASE_TAIL_MS     250
// The hold contract on the BLE path: a press counts once held this long; before that, nothing reaches the client.
#define HOLD_MS             250
#define HOLD_CHUNKS         ((HOLD_MS + 19) / 20)
#define REPLY_CHUNK         (VOICE_PLAYER_RATE / 50)   // 20 ms

#if VOICE_WAKE_WORD
// Re-check readiness while listening this often.
#define WAKE_POLL_US        1000000
// The detector runs on the voice task, so it gets the full UI's wake task
// stack (8 KB) instead of the push-to-talk-only 4 KB. The stack is in PSRAM.
#define VOICE_TASK_STACK    (8192 + MG_VOICE_ENCODER_STACK)
#else
#define VOICE_TASK_STACK    (4096 + MG_VOICE_ENCODER_STACK)
#endif

typedef enum { EVT_PRESS, EVT_RELEASE } voice_evt_t;

static QueueHandle_t s_events;
#if CONFIG_MUSE_GADGET_BLE_AUDIO
// Where the press being handled goes (mg_voice.h), decided on the button task.
static volatile mg_route_t s_route = MG_ROUTE_WIFI;
// The press's button_down went to the client (at the hold threshold): whoever takes it sends the button_up, so a
// client never sees an up alone (the button task at the release, or the turn if it sees the release first).
static atomic_bool s_gesture_down;
static void gesture_up(void) {
    if (atomic_exchange(&s_gesture_down, false)) mg_voice_gesture(false);
}
#endif
static atomic_bool s_ready;
// The voice task runs a turn or a call over Wi-Fi (voice_wifi_busy).
static atomic_bool s_wifi_turn;
static atomic_int s_volume;
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
typedef enum { XH_CUE_CONNECTED, XH_CUE_RECORDING, XH_CUE_ERROR } xh_cue_t;

// A gentle, tapered triangle wave. Generate PCM through the same software
// volume and single speaker owner as replies; never open the amp ourselves.
static void dashboard_cue_segment(unsigned hz, unsigned duration_ms) {
    static int16_t pcm[REPLY_CHUNK];
    const unsigned total = duration_ms * VOICE_PLAYER_RATE / 1000;
    const unsigned fade = VOICE_PLAYER_RATE / 250; // 4 ms each end
    const uint32_t step = hz * 65536u / VOICE_PLAYER_RATE;
    uint16_t phase = 0;
    for (unsigned offset = 0; offset < total;) {
        unsigned n = total - offset;
        if (n > REPLY_CHUNK) n = REPLY_CHUNK;
        for (unsigned j = 0; j < n; ++j) {
            unsigned at = offset + j;
            unsigned envelope = at < fade ? at : total - 1 - at < fade ? total - 1 - at : fade;
            int triangle = (phase < 32768 ? phase : 65535 - phase) - 16384;
            pcm[j] = hz ? (int16_t)(triangle * (int)envelope / (int)fade / 3) : 0;
            phase += step;
        }
        if (voice_player_write(pcm, n) != ESP_OK) break;
        offset += n;
    }
}

// Voice task only, at a boundary where there is no reply to preserve.
static bool dashboard_cue(xh_cue_t cue) {
    if (atomic_load(&s_volume) <= 0) return false;
    voice_player_begin();
    switch (cue) {
        case XH_CUE_CONNECTED:
            dashboard_cue_segment(720, 34);
            dashboard_cue_segment(1040, 44);
            break;
        case XH_CUE_RECORDING:
            dashboard_cue_segment(1320, 48);
            break;
        case XH_CUE_ERROR:
            dashboard_cue_segment(660, 46);
            dashboard_cue_segment(0, 26);
            dashboard_cue_segment(420, 66);
            break;
    }
    voice_player_end();
    return true;
}
#endif
// A bench volume holds (vol=N, RAM only, never stored); the dial and
// voice.configure end it.
static atomic_bool s_vol_ram;
// Whether the turn run_turn() is about to run was started by the wake word. voice_task sets it before the turn and a chained turn clears
// it. It travels here rather than as a parameter so run_turn() keeps its
// no-argument signature (the host harness calls run_turn()).
static bool s_wake_triggered;

static int load_volume(void) {
    char buf[8];
    if (!config_get_str(KEY_VOLUME, buf, sizeof(buf)) || !buf[0]) return DEFAULT_VOLUME;
    int v = atoi(buf);
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static bool store_volume(int volume) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", volume);
    return config_set_str(KEY_VOLUME, buf);
}

// Set the speaker volume and show it on the ring.
static void apply_volume(int volume) {
    atomic_store(&s_volume, volume);
    voice_board_set_volume(volume);
    led_status_show_volume(volume);
}

// Turns the volume with the dial. On an internal-RAM stack: storing the volume
// writes NVS.
static void dial_task(void *arg) {
    int64_t save_at = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(DIAL_POLL_MS));
        int steps = voice_board_dial_steps();
        if (steps) {
            atomic_store(&s_vol_ram, false);   // the user's own turn: saved below
            int volume = atomic_load(&s_volume) + steps * VOLUME_STEP;
            apply_volume(volume < 0 ? 0 : volume > 100 ? 100 : volume);
            save_at = esp_timer_get_time() + VOLUME_SAVE_MS * 1000LL;
        } else if (save_at && esp_timer_get_time() >= save_at) {
            save_at = 0;
            int volume = atomic_load(&s_volume);
            if (store_volume(volume)) ESP_LOGI(TAG, "volume %d", volume);
            else ESP_LOGW(TAG, "volume could not be stored");
        }
    }
}

// Did a press arrive? Releases are dropped.
static bool pressed_again(TickType_t wait) {
    voice_evt_t evt;
    while (xQueueReceive(s_events, &evt, wait) == pdTRUE) {
        if (evt == EVT_PRESS) return true;
        wait = 0;
    }
    return false;
}

// Stream the microphone into the turn until release (plus a tail) or the
// limit. A hands-free (wake-word) turn has no button to release: it starts
// with the wake word's pre-roll and ends after
// CONFIG_MUSE_WAKEWORD_END_SILENCE_MS without speech, or when listening is
// turned off. Returns the number of samples, 0 if the capture failed;
// *held gets those captured up to the release (the tail after it doesn't
// count toward the minimum, as in mg_turn), and *released whether the
// release came.
static size_t record(bool wake_triggered, size_t *held, bool *released) {
    static int16_t chunk[CAPTURE_CHUNK];
    *held = 0;
    *released = false;
    // A hands-free turn's mic is already on (kept from the listen).
    if (!wake_triggered && voice_board_mic_start() != ESP_OK) return 0;
    size_t samples = 0;
    size_t limit = CAPTURE_MAX;
    int64_t stop_at = 0;
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    bool shown_recording = false, note_cue_started = false;
    int64_t note_cue_tail_until = 0;
#endif
#if VOICE_WAKE_WORD
    int64_t silent_since = 0;   // when the current quiet stretch started
    bool button = false;        // the talk button went down during a hands-free note
    if (wake_triggered) {
        // The speech that followed the wake, from up to 1 s before it; nothing
        // if listening was turned off since (wifi_turn drops the note).
        const int16_t *pre;
        size_t n = wake_word_take_preroll(&pre);
        size_t sent = wake_word_turn_wanted() ? muse_chat_turn_audio_wait(pre, n, 500) : 0;
        samples += sent;
        *held += sent;
        // The hands-free limit is for the speech after that, within the note's.
        size_t speech = (size_t)VOICE_MIC_RATE * CONFIG_MUSE_WAKEWORD_MAX_CAPTURE_MS / 1000;
        limit = samples + speech < CAPTURE_MAX ? samples + speech : CAPTURE_MAX;
    }
#else
    (void)wake_triggered;
#endif
    while (samples < limit) {
        voice_evt_t evt;
        if (!stop_at && xQueueReceive(s_events, &evt, 0) == pdTRUE) {
            if (evt == EVT_RELEASE) stop_at = esp_timer_get_time() + RELEASE_TAIL_MS * 1000LL;
#if VOICE_WAKE_WORD
            // A press during a hands-free note holds it: its release ends it,
            // as on the full UI, not a pause in the speech.
            else if (wake_triggered) button = true;
#endif
        }
        if (stop_at && esp_timer_get_time() >= stop_at) break;
        int peak = 0;
        size_t want = limit - samples < CAPTURE_CHUNK ? limit - samples : CAPTURE_CHUNK;
        size_t got = voice_board_mic_read(chunk, want, &peak);
        // The mute switch wins: read after each chunk, before it's handed on (as in a call).
        if (!got || voice_board_muted()) break;
#if VOICE_WAKE_WORD
        // Turned off since the wake (even if on again): nothing more goes, and wifi_turn drops the note.
        if (wake_triggered && !wake_word_turn_wanted()) break;
#endif
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        // The real mic continues timing the note and its end while the local
        // chime plays, but its acoustic leakage must not reach the transcript.
        bool cue_suppressed = false;
        if (note_cue_started) {
            int64_t now = esp_timer_get_time();
            if (!voice_player_wait(0)) {
                cue_suppressed = true;
            } else {
                if (!note_cue_tail_until) note_cue_tail_until = now + 25000;
                cue_suppressed = now < note_cue_tail_until;
                if (!cue_suppressed) note_cue_started = false;
            }
        }
        if (cue_suppressed) memset(chunk, 0, got * sizeof(*chunk));
#endif
        muse_chat_turn_audio(chunk, got);
        samples += got;
        if (!stop_at) *held += got;
        led_status_set_level(peak / 12000.0f);
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        xh_dash_mic(!cue_suppressed, cue_suppressed ? 0 : peak);
        if (!shown_recording && *held >= VOICE_MIC_RATE * CAPTURE_MIN_MS / 1000) {
            shown_recording = true;
            xh_dash_caption_clear();
            xh_dash_stage(XH_RECORDING);
            note_cue_started = dashboard_cue(XH_CUE_RECORDING);
        }
        if (shown_recording && stop_at) xh_dash_stage(XH_SENDING);
#else
        xh_dash_mic(true, peak);
#endif
#if VOICE_WAKE_WORD
        if (wake_triggered && !button) {
            if (wake_word_voiced(chunk, got)) {
                silent_since = 0;
            } else if (!silent_since) {
                silent_since = esp_timer_get_time();
            } else if (esp_timer_get_time() - silent_since >= CONFIG_MUSE_WAKEWORD_END_SILENCE_MS * 1000LL) {
                ESP_LOGI(TAG, "wake turn ended on silence");
                break;
            }
        }
#endif
    }
    voice_board_mic_stop();
    xh_dash_mic(false, 0);
    *released = stop_at != 0;
    if (samples >= limit) ESP_LOGI(TAG, "capture limit reached");
    return samples;
}

static bool fail(const char *why) {
    ESP_LOGW(TAG, "turn failed: %s", why);
    xh_dash_mic(false, 0);
    xh_dash_error(why);
    xh_dash_stage(XH_ERROR);
    led_status_set_voice(LED_VOICE_ERROR);
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    dashboard_cue(XH_CUE_ERROR);
#endif
    return false;
}

// Play the reply as it arrives. Returns true if a new press interrupted it.
static bool reply(void) {
    static int16_t pcm[REPLY_CHUNK];
    char text[96];
    char incomplete[sizeof(text)] = "";
    bool done = false;
    size_t played = 0;
    int64_t t0 = esp_timer_get_time();
    voice_player_begin();
    for (;;) {
        if (pressed_again(0)) {
            muse_chat_turn_cancel();
            voice_player_stop();
            return true;
        }
        muse_chat_ev_t ev;
        while ((ev = muse_chat_turn_event(text, sizeof(text))) != MUSE_CHAT_EV_NONE) {
            switch (ev) {
            case MUSE_CHAT_EV_HEARD:
#if !CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
                ESP_LOGI(TAG, "heard: %s", text);
#else
                ESP_LOGI(TAG, "note transcribed");
#endif
                xh_dash_stage(XH_THINKING);
                led_status_set_voice(LED_VOICE_THINKING);
                break;
            case MUSE_CHAT_EV_SENT:
                ESP_LOGI(TAG, "note acknowledged");
                xh_dash_stage(XH_THINKING);
                break;
            case MUSE_CHAT_EV_REPLY:
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
                if (*text) xh_dash_stage(XH_REPLY);
#endif
                if (!voice_player_started()) led_status_set_voice(LED_VOICE_BUFFERING);
                break;
            case MUSE_CHAT_EV_DONE:
                done = true;
                strlcpy(incomplete, text, sizeof(incomplete));
                break;
            case MUSE_CHAT_EV_ERROR:
                voice_player_stop();
                return fail(text);
            default:
                break;
            }
        }
        // After DONE the reply's audio is all decoded; drain what's left.
        size_t n = muse_chat_turn_read(pcm, REPLY_CHUNK, done ? 0 : 20);
        if (n) {
            voice_player_write(pcm, n);
            played += n;
        } else if (done) {
            break;
        }
        if (voice_player_started()) led_status_set_voice(LED_VOICE_SPEAKING);
    }
    voice_player_end();
    while (!voice_player_wait(0)) {
        if (pressed_again(pdMS_TO_TICKS(40))) {
            voice_player_stop();
            return true;
        }
        if (voice_player_started()) led_status_set_voice(LED_VOICE_SPEAKING);
    }
    ESP_LOGI(TAG, "reply: %.1fs of speech, %.1fs total", (double)played / VOICE_PLAYER_RATE,
             (esp_timer_get_time() - t0) / 1e6);
    if (incomplete[0]) return fail(incomplete);
    xh_dash_caption_done();
    xh_dash_stage(XH_IDLE);
    led_status_set_voice(LED_VOICE_IDLE);
    return false;
}

#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI && !CONFIG_MUSE_REALTIME_VOICE
bool voice_can_barge_in(void) { return false; }
void voice_request_barge_in(void) {}
#endif

#if CONFIG_MUSE_REALTIME_VOICE
// How far the speaker runs behind the player's buffer (DMA), and how long the
// mic stays shut after Muse's voice stops when the call is half duplex.
#define CALL_SPEAKER_LAG_US 80000
#define CALL_TAIL_US        300000
#define CALL_END_WAIT_US    (20LL * 1000000)

// Full duplex only where the XMOS confirms echo cancellation; otherwise the
// mic is shut while Muse is audibly talking.
static bool call_full_duplex(void) {
#if CONFIG_MUSE_REALTIME_VOICE_AEC_DUPLEX
    return voice_board_echo_cancelled();
#else
    return false;
#endif
}

#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
static atomic_bool s_can_barge, s_barge_button;

bool voice_can_barge_in(void) {
    return atomic_load(&s_can_barge);
}

void voice_request_barge_in(void) {
    if (voice_can_barge_in()) atomic_store(&s_barge_button, true);
}

#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
static atomic_bool s_voice_barge_enabled = true;
static atomic_bool s_aec_ready;
// The only output is a one-second aggregate, over the USB console when
// requested. No PCM, text, IDs or credentials are written or transmitted.
static atomic_uint s_barge_diag_until;
static atomic_bool s_barge_duck_enabled = true;
#define XH_DIAG_LEN_MS 90000u
#include "xh_barge_worker.inc"
typedef struct {
    unsigned frames, valid_ref, eligible, aec_runs, aec_us;
    unsigned mic_n, clean_n, ref_n;
    uint64_t mic_sum, clean_sum, ref_sum;
} xh_barge_stats_t;

static uint64_t xh_barge_energy(const int16_t *samples, size_t count) {
    uint64_t sum = 0;
    for (size_t i = 0; i < count; i++) {
        const int32_t v = samples[i];
        sum += (uint32_t)(v * v);
    }
    return sum;
}

static int xh_barge_db(uint64_t sum, unsigned n) {
    return !sum || !n ? -100 : (int)lrintf(10.0f * log10f((float)sum / ((float)n * 1073741824.0f)));
}

static bool xh_barge_diag_active(void) {
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    const uint32_t until = atomic_load(&s_barge_diag_until);
    return until && (int32_t)(until - now) > 0;
}
#endif

bool voice_barge_console(const char *line) {
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
    if (!strcmp(line, "barge.duck.on") || !strcmp(line, "barge.duck.off")) {
        const bool on = !strcmp(line, "barge.duck.on");
        atomic_store(&s_barge_duck_enabled, on);
        puts(on ? "@barge_duck enabled" : "@barge_duck off");
        fflush(stdout);
        return true;
    }
    if (!strcmp(line, "barge.diag.on") || !strcmp(line, "barge.diag.off")) {
        const bool on = !strcmp(line, "barge.diag.on");
        atomic_store(&s_barge_diag_until, on ? ((uint32_t)(esp_timer_get_time() / 1000) + XH_DIAG_LEN_MS) : 0);
        puts(on ? "@barge_diag enabled for 90 seconds" : "@barge_diag off");
        fflush(stdout);
        return true;
    }
#endif
    if (strcmp(line, "barge") && strcmp(line, "barge.on") && strcmp(line, "barge.off"))
        return false;
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
    if (line[5] == '.') atomic_store(&s_voice_barge_enabled, !strcmp(line, "barge.on"));
    const bool voice_requested = atomic_load(&s_voice_barge_enabled);
    const bool aec_ready = atomic_load(&s_aec_ready);
#else
    if (!strcmp(line, "barge.on")) puts("@barge voice interruption not available; use volume keys");
    const bool voice_requested = false, aec_ready = false;
#endif
    printf("@barge {\"voice_requested\":%s,\"aec_ready\":%s,\"interruptible\":%s}\n",
           voice_requested ? "true" : "false", aec_ready ? "true" : "false",
           voice_can_barge_in() ? "true" : "false");
    fflush(stdout);
    return true;
}
#endif

// A realtime call, from a tap until it ends; a press (or the mute switch)
// hangs up. The mic read paces the loop; the player's own task drains the
// reply to the speaker.
static void run_call(void) {
    static int16_t chunk[CAPTURE_CHUNK];
    static int16_t pcm[REPLY_CHUNK];
    char text[96] = "";
    muse_vc_gate_t gate;
    bool duplex = call_full_duplex();
    muse_vc_gate_init(&gate, duplex, CALL_TAIL_US);
    bool live = false, hung_up = false, ended = false;
    int64_t give_up = 0;
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    char previous[96] = "";
    char reason[96] = "";
    bool mic_failed = false, reply_done_pending = false, drain_hold = false;
    bool call_cue_started = false, call_player_started = false;
    bool barge_pending = false;
    int64_t barge_mic_hold_until = 0;
    atomic_store(&s_can_barge, false);
    atomic_store(&s_barge_button, false);
    int64_t thinking_until = 0, caption_until = 0, queue_drained_since = 0;
    xh_dash_stage(XH_CONNECTING);
    xh_dash_mic(false, 0);
#endif
    voice_player_stop();
    led_status_set_level(0);
    led_status_set_voice(LED_VOICE_THINKING);
    if (voice_board_mic_start() != ESP_OK) {
        fail("microphone unavailable");
        return;
    }
#if !CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    voice_player_begin();
#endif
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
    // AEC feeds the local keyword detector only; the live uplink stays
    // half-duplex, including on misalignment or AEC allocation failure.
    static int16_t ref[CAPTURE_CHUNK];
    muse_aec_t *aec = wake_word_enabled() ? muse_aec_start() : NULL;
    bool keyword_running = aec && wake_word_start() && xh_kw_begin();
    bool keyword_feeding = false;
    bool duck_active = false;
    xh_duck_t duck = {0};
    voice_board_xh_set_duck(false);
    unsigned aec_synced_blocks = 0;
    bool diag_hook = false;
    int64_t diag_after = 0;
    xh_barge_stats_t diag = {0};
    static xh_echo_diag_t echo_diag;
    unsigned diag_last_ref = 0;
    bool diag_has_ref = false;
    if (keyword_running) wake_word_arm();
    atomic_store(&s_aec_ready, false);
#endif
    muse_voice_call_start();
    ESP_LOGI(TAG, "call: started (%s duplex)", duplex ? "full" : "half");
    while (!ended) {
        int peak = 0;
        size_t got = voice_board_mic_read(chunk, CAPTURE_CHUNK, &peak);
        int64_t now = esp_timer_get_time();
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
        unsigned ref_seq = 0;
        const bool have_ref = aec && got == CAPTURE_CHUNK && voice_board_xh_aec_reference(ref, &ref_seq);
#endif
        // The mute switch is read after the capture and before anything is
        // handed on: a chunk captured while the switch went on is dropped.
        bool muted = voice_board_muted();
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        bool mic_sent = false;
#endif
#if !CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        if (got && !muted && live && !hung_up && muse_vc_gate_mic_open(&gate, now)) {
            muse_voice_call_audio(chunk, got);
            led_status_set_level(peak / 12000.0f);
        }
#endif
        muse_voice_call_ev_t ev;
        while (!ended && (ev = muse_voice_call_event(text, sizeof(text))) != MUSE_VOICE_CALL_EV_NONE) {
            switch (ev) {
            case MUSE_VOICE_CALL_EV_READY:
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
                // Await the local chime's amplifier tail before opening the
                // uplink or touching the live audio FIFO. It keeps buffering
                // independently and BOOT can still hang up during the chime.
                if (!live) call_cue_started = dashboard_cue(XH_CUE_CONNECTED);
#else
                led_status_set_voice(LED_VOICE_LISTENING);
#endif
                live = true;
                break;
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
            case MUSE_VOICE_CALL_EV_HEARD:
                if (barge_pending || now < barge_mic_hold_until) break;
                thinking_until = now + 12000000LL;
                caption_until = 0;
                break;
            case MUSE_VOICE_CALL_EV_REPLY_START:
                if (barge_pending) break;
                reply_done_pending = drain_hold = false;
                queue_drained_since = 0;
                previous[0] = 0;
                xh_dash_caption_clear();
                thinking_until = 0;
                caption_until = now + 1600000LL;
                break;
            case MUSE_VOICE_CALL_EV_REPLY:
                if (barge_pending) break;
                dashboard_caption(previous, text);
                thinking_until = 0;
                caption_until = now + 1600000LL;
                break;
            case MUSE_VOICE_CALL_EV_REPLY_DRAINED:
                if (barge_pending) break;
                reply_done_pending = true;
                queue_drained_since = 0;
                break;
#endif
            case MUSE_VOICE_CALL_EV_SAY_AGAIN:
                // Push-to-talk calls only; this board has no caption to ask on.
                ESP_LOGI(TAG, "call: Muse dropped the input");
                break;
            case MUSE_VOICE_CALL_EV_ENDED:
                ESP_LOGI(TAG, "call: %s", text);
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
                strlcpy(reason, text, sizeof(reason));
#endif
                ended = true;
                break;
            default:
                break;
            }
        }
        if (ended) break;
        bool press = false;
        voice_evt_t evt;
        while (xQueueReceive(s_events, &evt, 0) == pdTRUE) press |= evt == EVT_PRESS;
        if (!hung_up && (press || muted || !got)) {
            ESP_LOGI(TAG, "call: hanging up (%s)", press ? "press" : muted ? "muted" : "microphone failed");
            hung_up = true;
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
            atomic_store(&s_can_barge, false);
            mic_failed = !got && !press && !muted;
            xh_dash_mic(false, 0);
            if (!mic_failed) xh_dash_stage(XH_ENDED);
#endif
            give_up = now + CALL_END_WAIT_US;
            muse_voice_call_end();
            voice_player_stop();
            led_status_set_voice(LED_VOICE_THINKING);
        }
        if (hung_up) {
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
            voice_board_xh_set_duck(false);
#endif
            if (now > give_up) {
                ESP_LOGW(TAG, "call: no word that it ended");
                break;
            }
            if (!got) vTaskDelay(pdMS_TO_TICKS(20));   // no mic to pace the loop
            continue;
        }
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        if (!call_player_started) {
            if (!live || (call_cue_started && !voice_player_wait(0))) continue;
            voice_player_begin();
            call_player_started = true;
        }
#endif
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        bool playing = live && !barge_pending && now >= barge_mic_hold_until &&
            voice_player_started() &&
            (voice_player_queued() || muse_vc_gate_audible(&gate, now) || drain_hold);
        const bool button_barge = atomic_exchange(&s_barge_button, false) && playing;
        bool keyword_barge = false;
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
        // After any missing reference, refill the delay and clean frame
        // before the keyword recognizer hears it again.
        if (!have_ref) aec_synced_blocks = 0;
        else if (aec_synced_blocks < 4) aec_synced_blocks++;
        const bool aec_synced = aec_synced_blocks == 4;
        atomic_store(&s_aec_ready, aec_synced);
        if (!have_ref && aec) {
            // Keep the AEC frame cadence even if the reference stalls, but
            // never detect a keyword from unfiltered or only partly valid PCM.
            if (got < CAPTURE_CHUNK) memset(chunk + got, 0, (CAPTURE_CHUNK - got) * sizeof(*chunk));
            memset(ref, 0, sizeof(ref));
        }
        const bool diag_active = keyword_running && xh_barge_diag_active();
        int64_t aec_start_us = diag_active ? esp_timer_get_time() : 0;
        size_t cleaned = aec ? muse_aec_feed(aec, chunk, ref, CAPTURE_CHUNK) : 0;
        unsigned aec_elapsed = diag_active ? (unsigned)(esp_timer_get_time() - aec_start_us) : 0;
        bool feed = !button_barge && keyword_running && playing && aec_synced &&
            atomic_load(&s_voice_barge_enabled) && wake_word_turn_wanted();
        if (diag_active != diag_hook) {
            diag = (xh_barge_stats_t){0};
            diag_has_ref = false;
            memset(&echo_diag, 0, sizeof(echo_diag));
            atomic_store(&s_kw_scores, 0);
            atomic_store(&s_kw_max, 0);
            atomic_store(&s_kw_us, 0);
            atomic_store(&s_kw_runs, 0);
            atomic_store(&s_kw_drop, 0);
            diag_hook = diag_active;
            diag_after = now + 1000000;
        }
        if (diag_active && playing && have_ref) {
            // Only correlate non-overlapping, consecutively sampled TX blocks.
            if (!diag_has_ref || ref_seq - diag_last_ref != 2u)
                memset(&echo_diag, 0, sizeof(echo_diag));
            xh_echo_diag_feed(&echo_diag, chunk, ref, CAPTURE_CHUNK);
            diag_last_ref = ref_seq;
            diag_has_ref = true;
        } else {
            diag_has_ref = false;
        }
        if (diag_active && playing) {
            diag.frames++;
            diag.valid_ref += have_ref;
            diag.eligible += feed;
            if (cleaned) {
                diag.aec_runs++;
                diag.aec_us += aec_elapsed;
            }
            diag.mic_sum += xh_barge_energy(chunk, got);
            diag.mic_n += got;
            if (have_ref) {
                diag.ref_sum += xh_barge_energy(ref, CAPTURE_CHUNK);
                diag.ref_n += CAPTURE_CHUNK;
            }
            if (cleaned && aec_synced) {
                diag.clean_sum += xh_barge_energy(muse_aec_output(aec), cleaned);
                diag.clean_n += cleaned;
            }
        }
        const bool can_duck = feed && atomic_load(&s_barge_duck_enabled);
        const bool duck_now = xh_duck_update(&duck, now, can_duck,
            can_duck ? xh_duck_power(ref, CAPTURE_CHUNK) : 0,
            cleaned != 0, can_duck && cleaned ? xh_duck_power(muse_aec_output(aec), cleaned) : 0);
        if (duck_now != duck_active) {
            duck_active = duck_now;
            voice_board_xh_set_duck(duck_now);
            if (diag_active) puts(duck_now ? "@barge_duck down" : "@barge_duck restored");
        }
        if (feed != keyword_feeding) {
            xh_kw_invalidate();
            keyword_feeding = feed;
        }
        if (feed) {
            keyword_barge = xh_kw_take() && wake_word_turn_wanted() &&
                atomic_load(&s_voice_barge_enabled);
            if (!keyword_barge && cleaned) xh_kw_feed(muse_aec_output(aec), cleaned, diag_active);
        }
        if (diag_active && (now >= diag_after || keyword_barge || button_barge)) {
            if (diag.frames) {
                xh_echo_result_t echo;
                const bool estimated = diag_has_ref && xh_echo_diag_estimate(&echo_diag, &echo);
                unsigned scores = atomic_exchange(&s_kw_scores, 0);
                unsigned score_max = atomic_exchange(&s_kw_max, 0);
                unsigned kw_us = atomic_exchange(&s_kw_us, 0);
                unsigned kw_runs = atomic_exchange(&s_kw_runs, 0);
                unsigned drops = atomic_exchange(&s_kw_drop, 0);
                printf("@barge_diag blocks=%u ref=%u eligible=%u inferences=%u score_max=%u "
                       "mic_db=%d clean_db=%d speaker_db=%d lag_ms=%d correlation=%u"
                       " aec_us=%u kw_us=%u kw_drop=%u\n",
                       diag.frames, diag.valid_ref, diag.eligible, scores, score_max,
                       xh_barge_db(diag.mic_sum, diag.mic_n), xh_barge_db(diag.clean_sum, diag.clean_n),
                       xh_barge_db(diag.ref_sum, diag.ref_n), estimated ? echo.lag_ms : -999,
                       estimated ? echo.strength_1000 : 0,
                       diag.aec_runs ? diag.aec_us / diag.aec_runs : 0,
                       kw_runs ? kw_us / kw_runs : 0, drops);
            }
            diag = (xh_barge_stats_t){0};
            diag_after = now + 1000000;
        }
#endif
        if (button_barge || keyword_barge) {
            atomic_store(&s_can_barge, false);
            ESP_LOGI(TAG, "call: interrupt via %s", button_barge ? "volume keys" : "Hey Muse");
            barge_pending = true;
            barge_mic_hold_until = esp_timer_get_time() + CALL_TAIL_US;
            voice_player_stop();
            // Cancel/retire the old response on the SDK task. The reader
            // won't hand anything to the player until that task's flush.
            muse_voice_call_barge_in();
            xh_dash_caption_clear();
            xh_dash_mic(false, 0);
            previous[0] = 0;
            thinking_until = caption_until = 0;
        } else {
            atomic_store(&s_can_barge, playing);
            if (got && !muted && live && call_player_started && !barge_pending &&
                now >= barge_mic_hold_until && muse_vc_gate_mic_open(&gate, now) &&
                (!drain_hold || duplex)) {
                mic_sent = muse_voice_call_audio(chunk, got);
                led_status_set_level(peak / 12000.0f);
            }
        }
#endif
        // Move what has arrived to the player (up to 200 ms per pass).
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        bool reply_fifo_empty = false;
#endif
        for (int i = 0; i < 10; i++) {
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
            if (!barge_pending && voice_player_room() < REPLY_CHUNK) break;
#endif
            bool flushed = false;
            size_t n = muse_voice_call_read(pcm, REPLY_CHUNK, &flushed);
            if (flushed) {
                // The caller barged in: drop what the player still holds.
                voice_player_begin();
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
                reply_done_pending = drain_hold = false;
                queue_drained_since = 0;
                if (barge_pending) {
                    barge_pending = false;
                    xh_dash_caption_clear();
                }
#endif
                muse_vc_gate_flush(&gate, now);
            }
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
            if (barge_pending) break;
#endif
            if (!n) {
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
                reply_fifo_empty = true;
#endif
                break;
            }
            int64_t queued = (int64_t)voice_player_queued() * 1000000 / VOICE_PLAYER_RATE;
            muse_vc_gate_playout(&gate, pcm, n, now, queued + CALL_SPEAKER_LAG_US);
            voice_player_write(pcm, n);
        }
        if (live) {
            bool mic_open = muse_vc_gate_mic_open(&gate, now);
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
            if (reply_done_pending) {
                const size_t pending = voice_player_queued();
                if (!reply_fifo_empty || pending) {
                    queue_drained_since = 0;
                    drain_hold = true; // includes a complete reply below the initial prebuffer
                    if (reply_fifo_empty) voice_player_release_prebuffer();
                } else if (!queue_drained_since) {
                    queue_drained_since = now;
                }
                // An emptied player queue can still have audio in its DMA.
                if (queue_drained_since && mic_open &&
                    now - queue_drained_since >= CALL_SPEAKER_LAG_US + CALL_TAIL_US) {
                    xh_dash_caption_done();
                    reply_done_pending = drain_hold = false;
                }
            }
            mic_open = mic_open && (!drain_hold || duplex) &&
                !barge_pending && now >= barge_mic_hold_until;
            xh_dash_stage(!mic_open || now < caption_until ? XH_REPLY :
                          now < thinking_until ? XH_THINKING : XH_LISTENING);
            xh_dash_mic(mic_open && mic_sent, mic_open && mic_sent ? peak : 0);
#endif
            led_status_set_voice(mic_open ? LED_VOICE_LISTENING : LED_VOICE_SPEAKING);
        }
    }
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    atomic_store(&s_can_barge, false);
    atomic_store(&s_barge_button, false);
#endif
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
    atomic_store(&s_aec_ready, false);
    voice_board_xh_set_duck(false);
    if (keyword_running) xh_kw_end();
    if (diag_hook) memset(&echo_diag, 0, sizeof(echo_diag));
    muse_aec_stop(aec);
#endif
    voice_board_mic_stop();
    xh_dash_mic(false, 0);
    led_status_set_level(0);
    if (ended && !hung_up) {
        // Muse ended it (a goodbye, say): let what it already said finish.
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        if (live && !call_player_started) voice_player_begin();
#endif
        bool flushed;
        size_t n;
        while ((n = muse_voice_call_read(pcm, REPLY_CHUNK, &flushed)) > 0) voice_player_write(pcm, n);
        voice_player_end();
        while (!voice_player_wait(0)) {
            if (pressed_again(pdMS_TO_TICKS(40))) break;
        }
    }
    voice_player_stop();
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    if (mic_failed) {
        fail("microphone unavailable");
    } else if (!ended || !live || !strcmp(reason, "CALL FAILED") ||
               !strcmp(reason, "LOST CONNECTION TO MUSE")) {
        if (hung_up && ended && !strcmp(reason, "CALL ENDED")) {
            xh_dash_caption_done();
            xh_dash_stage(XH_ENDED);
        } else {
            fail(*reason ? reason : "CALL TIMEOUT");
        }
    } else {
        xh_dash_caption_done();
        xh_dash_stage(XH_ENDED);
    }
#endif
    led_status_set_voice(LED_VOICE_IDLE);
}
#endif


#if CONFIG_MUSE_GADGET_BLE_AUDIO
// A press (or the client's start_mic) streamed to a musegadgets BLE client, or
// recorded to the offline queue for one. No reply to play: the client has it.
// The ring after a musegadgets utterance, as on the Wi-Fi path: thinking once
// push-to-talk ends, then the client's assistant_state (responding: speaking,
// done or idle: idle, error: the error colour for 3 s), idle after 60 s
// without an update or when the client disconnects.
#define RING_TIMEOUT_US (60LL * 1000000)
#define RING_ERROR_US (3LL * 1000000)
static volatile int s_ring_pending = -1;
static bool s_ring_turn;
static int64_t s_ring_until;

void voice_assistant_state(uint8_t state) {
    s_ring_pending = state;
}

static void ring(led_voice_t v, int64_t for_us, const char *name) {
    led_status_set_voice(v);
    s_ring_turn = v != LED_VOICE_IDLE;
    s_ring_until = esp_timer_get_time() + for_us;
    char what[24];
    snprintf(what, sizeof(what), "ring %s", name);
    mg_voice_face(what);
}

static void ring_update(void) {
    int st = s_ring_pending;
    if (st >= 0) {
        s_ring_pending = -1;
        switch (st) {
        case mg_assistant_state_thinking: ring(LED_VOICE_THINKING, RING_TIMEOUT_US, "thinking"); break;
        case mg_assistant_state_responding: ring(LED_VOICE_SPEAKING, RING_TIMEOUT_US, "responding"); break;
        case mg_assistant_state_error: ring(LED_VOICE_ERROR, RING_ERROR_US, "error"); break;
        default: ring(LED_VOICE_IDLE, 0, st == mg_assistant_state_done ? "done" : "idle"); break;
        }
    }
    if (s_ring_turn && esp_timer_get_time() >= s_ring_until) ring(LED_VOICE_IDLE, 0, "idle");
}

static void mg_turn(mg_route_t route, bool from_client) {
    static int16_t chunk[CAPTURE_CHUNK];
    voice_player_stop();
    led_status_set_level(0);
    led_status_set_voice(LED_VOICE_LISTENING);
    // The mute switch wins over a press and a client's start_mic alike, also while a held turn waits for its
    // proof: the mic never opens with it on (the end still tells the client, and clears its request).
    bool muted = voice_board_muted();
    // The hold contract (a press, not a client's start_mic): the capture starts at the press into a pre-roll;
    // a release before HOLD_MS is a tap (nothing reaches the client: no gesture, audio or stop_mic); held past it,
    // the turn opens with its button_down and the pre-roll first.
    static int16_t pre[HOLD_CHUNKS][CAPTURE_CHUNK];
    size_t pre_got[HOLD_CHUNKS] = { 0 };
    int npre = 0;
    if (!from_client && muted) {
        ESP_LOGI(TAG, "capture refused: muted");   // a press: nothing reached the client, nothing to end
        ring(LED_VOICE_IDLE, 0, "idle");
        return;
    }
    if (!from_client) {
        if (voice_board_mic_start() != ESP_OK) {
            fail("mic");
            return;
        }
        for (; npre < HOLD_CHUNKS; npre++) {
            voice_evt_t evt;
            if (xQueueReceive(s_events, &evt, 0) == pdTRUE && evt == EVT_RELEASE) break;   // a tap
            int peak = 0;
            pre_got[npre] = voice_board_mic_read(pre[npre], CAPTURE_CHUNK, &peak);
            if (!pre_got[npre] || (muted = voice_board_muted())) break;
            led_status_set_level(peak / 12000.0f);
        }
        if (npre < HOLD_CHUNKS) {
            voice_board_mic_stop();
            led_status_set_level(0);
            if (muted) ESP_LOGI(TAG, "capture refused: muted");
            else ESP_LOGI(TAG, "a tap (%d ms): nothing sent", npre * 20);
            ring(LED_VOICE_IDLE, 0, "idle");
            return;
        }
        if (route == MG_ROUTE_HELD) {
            mg_voice_held_begin();   // the connect burst: held until the client is proven and ready
        }
        if (mg_voice_gesture(true)) atomic_store(&s_gesture_down, true);   // held past the threshold: the press now
    }
    if (!mg_voice_begin(route, from_client) || muted || (from_client && voice_board_mic_start() != ESP_OK)) {
        if (!from_client) voice_board_mic_stop();
        gesture_up();
        mg_voice_end(false);
        if (muted) {
            ESP_LOGI(TAG, "capture refused: muted");
            ring(LED_VOICE_IDLE, 0, "idle");
        } else {
            fail("BLE client not ready");
        }
        return;
    }
    size_t samples = 0, held = 0;   // held: up to the release (the tail after it doesn't count toward the minimum)
    for (int i = 0; i < npre; i++) {
        samples += pre_got[i];
        held += pre_got[i];
        if (!mg_voice_audio(pre[i], pre_got[i])) break;   // the pre-roll first, in order
    }
    int64_t stop_at = 0;
    for (;;) {
        voice_evt_t evt;
        if (!from_client && !stop_at && xQueueReceive(s_events, &evt, 0) == pdTRUE && evt == EVT_RELEASE) {
            stop_at = esp_timer_get_time() + RELEASE_TAIL_MS * 1000LL;
            gesture_up();   // (the button task's, if it hasn't: an up only after its down)
        }
        if ((stop_at && esp_timer_get_time() >= stop_at) || (!from_client && samples >= CAPTURE_MAX)) break;
        int peak = 0;
        size_t got = voice_board_mic_read(chunk, CAPTURE_CHUNK, &peak);
        // The mute switch wins: read after each chunk, before it's handed on; the capture ends unsent.
        if (!got || (muted = voice_board_muted())) break;
        samples += got;
        if (!stop_at) held += got;
        led_status_set_level(peak / 12000.0f);
        if (!mg_voice_audio(chunk, got)) break;
    }
    voice_board_mic_stop();
    gesture_up();
    bool keep = !muted && (from_client || held >= VOICE_MIC_RATE * CAPTURE_MIN_MS / 1000);
    mg_voice_end(keep);
    led_status_set_level(0);
    if (keep && route == MG_ROUTE_BLE && !from_client && mg_voice_client_linked()) {
        s_ring_pending = -1;
        ring(LED_VOICE_THINKING, RING_TIMEOUT_US, "thinking");   // with the assistant now
    } else {   // (a client gone mid-turn has nothing to think about: idle, not 60 s of thinking)
        ring(LED_VOICE_IDLE, 0, "idle");
    }
}
#endif

#if VOICE_WAKE_WORD
// After a wake: wait up to CONFIG_MUSE_WAKEWORD_START_TIMEOUT_MS for speech,
// keeping what's heard in the pre-roll. Nothing has gone to Muse yet, so a
// wake that no speech follows (or one turned off or muted meanwhile) sends
// nothing at all.
static bool wake_speech_follows(void) {
    // The mic is still on from the listen that heard the wake.
    static int16_t chunk[CAPTURE_CHUNK];
    bool speech = false;
    int64_t until = esp_timer_get_time() + CONFIG_MUSE_WAKEWORD_START_TIMEOUT_MS * 1000LL;
    while (esp_timer_get_time() < until) {
        // The talk button pressed meanwhile: the wake gives way, and the
        // press, left queued, is a turn of its own (a hold's note, a tap's
        // call), with nothing of the wake's audio.
        voice_evt_t evt;
        if (xQueuePeek(s_events, &evt, 0) == pdTRUE && evt == EVT_PRESS) break;
        int peak = 0;
        size_t got = voice_board_mic_read(chunk, CAPTURE_CHUNK, &peak);
        if (!got || voice_board_muted() || !wake_word_turn_wanted()) break;
        // A press during that read wins over what it heard.
        if (xQueuePeek(s_events, &evt, 0) == pdTRUE && evt == EVT_PRESS) break;
        wake_word_note_audio(chunk, got);
        led_status_set_level(peak / 12000.0f);
        if (wake_word_voiced(chunk, got)) {
            speech = true;
            break;
        }
    }
    if (!speech) {
        voice_board_mic_stop();
        ESP_LOGI(TAG, "wake ignored (no speech followed)");
        wake_word_reset();
    }
    // With speech, the mic stays on: record() carries on from here, gapless.
    return speech;
}
#endif

// A turn over Wi-Fi: a voice note and its reply, or a tap's call. Returns
// true if a new press interrupted it. A turn the wake word started has no
// release, so a short capture there is a failed mic, never a tap.
static bool wifi_turn(void) {
    voice_player_stop();
    led_status_set_level(0);
    led_status_set_voice(LED_VOICE_LISTENING);
#if VOICE_WAKE_WORD
    if (s_wake_triggered && !wake_speech_follows()) {
        led_status_set_voice(LED_VOICE_IDLE);
        return false;
    }
#endif
    muse_chat_turn_begin();
#if VOICE_WAKE_WORD
    // A hands-free note goes up only while listening is on: turned off, the
    // session sends no more of it, even once its end is queued.
    if (s_wake_triggered) muse_chat_turn_guard(wake_word_turn_wanted);
#endif
    size_t held;
    bool released;
    size_t samples = record(s_wake_triggered, &held, &released);
#if VOICE_WAKE_WORD
    if (s_wake_triggered && !wake_word_turn_wanted()) {
        muse_chat_turn_cancel();
        ESP_LOGI(TAG, "hands-free note dropped: listening turned off");
        led_status_set_voice(LED_VOICE_IDLE);
        return false;
    }
#endif
    if (voice_board_muted()) {
        // Muted during the press: the turn ends unsent, no call.
        muse_chat_turn_cancel();
        ESP_LOGI(TAG, "turn cancelled: muted");
        led_status_set_voice(LED_VOICE_IDLE);
        return false;
    }
    if (held < VOICE_MIC_RATE * CAPTURE_MIN_MS / 1000) {
        muse_chat_turn_cancel();
        // A capture cut short while the button is still down is no tap.
        if (!samples || !released) return fail("microphone unavailable");
#if CONFIG_MUSE_REALTIME_VOICE
        // A tap: a call, beside holding for a note. Never for a wake-word
        // turn: a short capture there means the mic failed, not a tap.
        if (!s_wake_triggered && muse_voice_call_ready()) {
            run_call();
            return false;
        }
#endif
        ESP_LOGI(TAG, "press too short");
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
        if (!s_wake_triggered) return fail("CALL NOT READY");
#endif
        led_status_set_voice(LED_VOICE_IDLE);
        return false;
    }
    ESP_LOGI(TAG, "recorded %.1fs", (double)samples / VOICE_MIC_RATE);
    xh_dash_stage(XH_SENDING);
    led_status_set_voice(LED_VOICE_TRANSCRIBING);
    muse_chat_turn_end();
    return reply();
}

bool voice_wifi_busy(void) {
    return atomic_load(&s_wifi_turn);
}

// Returns true if a new press interrupted the turn.
static bool run_turn(void) {
#if CONFIG_MUSE_GADGET_BLE_AUDIO
    mg_route_t route = s_route;
    if (route == MG_ROUTE_BLE || route == MG_ROUTE_QUEUE || route == MG_ROUTE_HELD) {
        mg_turn(route, false);
        return false;
    }
#endif
    atomic_store(&s_wifi_turn, true);
    bool again = wifi_turn();
    atomic_store(&s_wifi_turn, false);
    return again;
}

// Runs on the button task. Claims the press only when a turn can run, so the
// button keeps its setup role otherwise.
static bool on_press(bool pressed) {
    if (pressed) {
        xh_dash_activity();
        if (!atomic_load(&s_ready) || voice_board_muted()) return false;
        // A pairing waiting for its confirmation takes the button (a press,
        // or a re-setup's hold): never push to talk meanwhile.
        if (link_pairing_confirmation_required()) return false;
        voice_chat_refresh();
#if CONFIG_MUSE_GADGET_BLE_AUDIO
        // The voice transport: this press goes to a BLE client, the offline
        // queue, or Muse over Wi-Fi; if nowhere, the button keeps its setup role.
        s_route = mg_voice_route(muse_chat_ready());
        if (s_route == MG_ROUTE_NONE || (s_route == MG_ROUTE_WIFI && !muse_chat_ready())) return false;
#else
        if (!muse_chat_ready()) return false;
#endif
    }
#if CONFIG_MUSE_GADGET_BLE_AUDIO
    if (s_route == MG_ROUTE_BLE || s_route == MG_ROUTE_HELD || s_route == MG_ROUTE_QUEUE) {
        // A turn's gestures follow the hold threshold (mg_turn sends the down there); the up only after it.
        if (!pressed) gesture_up();
    } else {
        mg_voice_gesture(pressed);
    }
#endif
    voice_evt_t evt = pressed ? EVT_PRESS : EVT_RELEASE;
    xQueueSend(s_events, &evt, 0);
    return true;
}

#if VOICE_WAKE_WORD
typedef enum { WAKE_WAIT_PRESS, WAKE_WAIT_WAKE, WAKE_WAIT_IDLE, WAKE_WAIT_ERROR } wake_wait_t;

// Wait for a turn trigger: the wake word, or the button. While listening is
// off, or the device cannot take a turn (not paired, or muted), only the
// button counts, and it is polled so readiness is re-checked; listening
// starts by itself once it's on, paired and unmuted. Listening owns the mic while it waits; a turn takes
// it over with its own mic_start/stop. Returns IDLE when nothing came (the
// caller waits again at once, so a press is never held up) and ERROR on a
// mic failure, which the caller retries after a short delay. The ring shows
// listening (wake_word_listening) only while the model hears the mic.
static wake_wait_t wake_word_wait(void) {
    if (!wake_word_available() || !wake_word_enabled()) {
        wake_word_stop();   // listening is off: the model gives its RAM back
        return pressed_again(pdMS_TO_TICKS(1000)) ? WAKE_WAIT_PRESS : WAKE_WAIT_IDLE;
    }
    // Loaded only once it can listen, so never during pairing.
    static const char *s_held;   // why listening is on but not running, logged once per change
    const char *held = !muse_chat_ready()                     ? "not linked to Muse"
                       : link_pairing_confirmation_required() ? "a pairing waits for its press"
                       : voice_board_muted()                  ? "muted"
                                                              : NULL;
#if XH_WAKE_CALL
    if (!held && !muse_voice_call_ready()) held = "live call not ready";
#endif
    if (held != s_held) {
        s_held = held;
        if (held) ESP_LOGI(TAG, "wake word on, waiting: %s", held);
    }
    if (held || !wake_word_start()) {
        return pressed_again(pdMS_TO_TICKS(1000)) ? WAKE_WAIT_PRESS : WAKE_WAIT_IDLE;
    }
    if (voice_board_mic_start() != ESP_OK) {
        ESP_LOGW(TAG, "wake word: microphone unavailable");
        return WAKE_WAIT_ERROR;
    }
    wake_word_arm();
    wake_word_listening(true);
    static int16_t chunk[CAPTURE_CHUNK];
    wake_wait_t out = WAKE_WAIT_IDLE;
    int64_t next_poll = esp_timer_get_time() + WAKE_POLL_US;
    for (;;) {
        int peak = 0;
        size_t got = voice_board_mic_read(chunk, CAPTURE_CHUNK, &peak);
        if (!got) {
            out = WAKE_WAIT_ERROR;
            break;
        }
        if (!wake_word_enabled()) break;   // turned off: stop at once
#if XH_WAKE_CALL
        if (pressed_again(0)) {
            out = WAKE_WAIT_PRESS;
            break;
        }
#endif
        if (wake_word_feed(chunk, got)) {
            out = WAKE_WAIT_WAKE;
            break;
        }
        // The button still works while listening: on_press only queues a
        // press when a turn can run, so a queued press here is a real one.
        voice_evt_t evt;
        if (xQueueReceive(s_events, &evt, 0) == pdTRUE && evt == EVT_PRESS) {
            out = WAKE_WAIT_PRESS;
            break;
        }
        if (esp_timer_get_time() >= next_poll) {
            next_poll += WAKE_POLL_US;
            // Muted, unlinked or a pairing to confirm mid-listen: stop
            // listening and let the caller fall back to waiting for the button.
            if (!muse_chat_ready() || voice_board_muted() || link_pairing_confirmation_required()) break;
#if XH_WAKE_CALL
            if (!muse_voice_call_ready()) break;
#endif
        }
    }
    wake_word_listening(false);
    // Only wake-to-note keeps the mic and pre-roll. XH's call starts a
    // fresh capture; the wake phrase is never forwarded into the call.
    bool keep_preroll = out == WAKE_WAIT_WAKE;
#if XH_WAKE_CALL
    keep_preroll = false;
#endif
    if (!keep_preroll) {
        voice_board_mic_stop();
        wake_word_reset();
    }
    return out;
}
#endif

#if XH_WAKE_CALL
// True consumes the vocal wake (including an ineligible call). False means
// a real press arrived during inference or the mic handoff and owns this turn.
static bool xh_dispatch_wake_call(void) {
    if (pressed_again(0)) return false;
    if (wake_word_turn_wanted() && !voice_board_muted() &&
        !link_pairing_confirmation_required() && muse_chat_ready() &&
        muse_voice_call_ready()) {
        atomic_store(&s_wifi_turn, true);
        ESP_LOGI(TAG, "wake word: starting realtime call");
        run_call();
        atomic_store(&s_wifi_turn, false);
    }
    return true; // Never let a wake fall through to the voice-note path.
}
#endif

static void voice_task(void *arg) {
    if (voice_board_init() != ESP_OK || voice_player_init() != ESP_OK) {
        ESP_LOGE(TAG, "audio hardware unavailable; voice chat disabled");
        xh_dash_error("audio hardware unavailable");
        xh_dash_stage(XH_ERROR);
        vTaskSuspend(NULL);
        return;
    }
    voice_board_set_volume(atomic_load(&s_volume));
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    led_status_show_volume(atomic_load(&s_volume));
#endif
    atomic_store(&s_ready, true);
    if (xTaskCreate(dial_task, "dial", 3072, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "no memory for the dial");
    }
    ESP_LOGI(TAG, "ready");

    for (;;) {
#if CONFIG_MUSE_GADGET_BLE_AUDIO
        // A musegadgets client may start capture itself (start_mic).
        if (mg_voice_capture_requested()) {
            mg_turn(MG_ROUTE_BLE, true);
            continue;
        }
        ring_update();
#endif
#if VOICE_WAKE_WORD
        wake_wait_t w = wake_word_wait();
        if (w == WAKE_WAIT_IDLE) continue;
        if (w == WAKE_WAIT_ERROR) {
            vTaskDelay(pdMS_TO_TICKS(200));   // the mic failed: a moment before trying it again
            continue;
        }
        bool wake = (w == WAKE_WAIT_WAKE);
#if XH_WAKE_CALL
        if (wake) {
            if (xh_dispatch_wake_call()) continue;
            wake = false; // A queued BOOT press keeps its tap/hold path.
        }
#endif
#else
#if CONFIG_MUSE_GADGET_BLE_AUDIO
        if (!pressed_again(pdMS_TO_TICKS(100))) continue;
#else
        if (!pressed_again(portMAX_DELAY)) continue;
#endif
        bool wake = false;
#endif
        s_wake_triggered = wake;
        while (run_turn()) {
            s_wake_triggered = false;
        }
#if VOICE_WAKE_WORD
        wake_word_reset();   // nothing from the turn carries into the next listen
#endif
    }
}

void voice_init(void) {
    s_events = xQueueCreate(8, sizeof(voice_evt_t));
    if (!s_events) {
        ESP_LOGE(TAG, "no memory for voice chat");
        return;
    }
    atomic_store(&s_volume, load_volume());
    voice_chat_refresh();
#if CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI
    muse_chat_xh_note_observe(dashboard_note_snapshot);
#endif
    muse_chat_start();
#if VOICE_WAKE_WORD
    // The saved opt-in and the pre-roll before the voice task starts (the
    // model loads once listening starts). On failure the device is
    // push-to-talk only; wake_word_init logs why.
    if (!wake_word_init()) ESP_LOGW(TAG, "wake word unavailable; push-to-talk only");
#endif
    // The stack is in PSRAM, so the task must not touch flash (NVS): pairing
    // needs an 8 KB internal block for its TLS task.
#if XH_WAKE_CALL && CONFIG_MUSE_VOICE_SOFTWARE_AEC
    BaseType_t created = xTaskCreatePinnedToCoreWithCaps(voice_task, "voice", VOICE_TASK_STACK,
                                                        NULL, 4, NULL, 1, MALLOC_CAP_SPIRAM);
#else
    BaseType_t created = xTaskCreateWithCaps(voice_task, "voice", VOICE_TASK_STACK,
                                            NULL, 4, NULL, MALLOC_CAP_SPIRAM);
#endif
    if (created != pdPASS) {
        ESP_LOGE(TAG, "failed to start voice chat");
        return;
    }
    button_set_press_cb(on_press);
}

// The bench volume (bench and test mutes are RAM-only), on the USB console (sdk_token_console.c): vol=N sets the speaker
// in RAM only, never stored, and the ring shows it; vol=saved goes back to
// the stored volume; vol? reads both. Answered as on the Muse boards
// (muse_vol_word.h). A reboot comes back at the stored volume.
bool voice_volume_word(const char *line) {
    int pct = 0;
    muse_vol_word_t w = muse_vol_word(line, &pct);
    if (w == MUSE_VOL_WORD_NONE) return false;
    if (w == MUSE_VOL_WORD_BAD) {
        printf("@vol error: " MUSE_VOL_USAGE "\n");
        fflush(stdout);
        return true;
    }
    int saved = load_volume();
    int now = -1;
    if (w == MUSE_VOL_WORD_SET) {
        atomic_store(&s_vol_ram, true);
        now = pct;
    } else if (w == MUSE_VOL_WORD_SAVED && atomic_exchange(&s_vol_ram, false)) {
        now = saved;
    }
    if (now >= 0) {
        if (atomic_load(&s_ready)) apply_volume(now);
        else {
            atomic_store(&s_volume, now);
            led_status_show_volume(now);
        }
    }
    char out[48];
    muse_vol_text(out, sizeof(out), w == MUSE_VOL_WORD_SET, atomic_load(&s_volume), saved);
    printf("@%s\n", out);
    fflush(stdout);
    ESP_LOGI(TAG, "%s", out);
    return true;
}

cJSON *voice_configure_command(cJSON *params) {
    cJSON *volume = cJSON_GetObjectItem(params, "volume");
    const char *why = NULL;
    if (volume) {
        if (!cJSON_IsNumber(volume) || volume->valueint < 0 || volume->valueint > 100) {
            why = "volume must be 0-100";
        } else if (volume->valueint != atomic_load(&s_volume) || atomic_load(&s_vol_ram)) {
            // A change from outside (Muse): saved, and the ring shows it at once
            // (a screenless gadget plays its volume
            // cue), before voice is up too. The level it already plays at
            // changes nothing.
            if (!store_volume(volume->valueint)) why = "volume could not be stored";
            else {
                atomic_store(&s_vol_ram, false);
                if (atomic_load(&s_ready)) apply_volume(volume->valueint);
                else {
                    atomic_store(&s_volume, volume->valueint);
                    led_status_show_volume(volume->valueint);
                }
            }
        }
    }

    cJSON *result = cJSON_CreateObject();
    if (why) {
        cJSON_AddBoolToObject(result, "ok", false);
        cJSON *error = cJSON_CreateObject();
        cJSON_AddStringToObject(error, "code", "invalid_params");
        cJSON_AddStringToObject(error, "message", why);
        cJSON_AddItemToObject(result, "error", error);
        return result;
    }
    cJSON_AddBoolToObject(result, "ok", true);
    cJSON_AddNumberToObject(result, "volume", atomic_load(&s_volume));
    return result;
}
