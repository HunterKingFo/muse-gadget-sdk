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


/* XH-S3E-AI V1.0: board mapping from xiaozhi-esp32 PR #2194.
 * Separate master buses, 32-bit left slot, like Muse's SpotPear adapter.
 * This port has no hardware AEC. Tap timestamped TX/RX DMA for software AEC.
 */
#include "voice_board.h"
#include "xh_dashboard.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <stdatomic.h>
#include <limits.h>
#include <string.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define MIC_BCLK GPIO_NUM_5
#define MIC_WS GPIO_NUM_4
#define MIC_DIN GPIO_NUM_6
#define SPK_BCLK GPIO_NUM_15
#define SPK_WS GPIO_NUM_16
#define SPK_DOUT GPIO_NUM_7
#define SPK_EN GPIO_NUM_17
#define VOL_UP GPIO_NUM_40
#define VOL_DOWN GPIO_NUM_39
#define CHUNK 128

static i2s_chan_handle_t rx, tx;
static bool mic_on;
static int32_t mic_dc;
static atomic_int volume = 40;

void voice_board_set_volume(int n) {
    atomic_store(&volume, n < 0 ? 0 : n > 100 ? 100 : n);
}
bool voice_board_muted(void) { return rx == NULL; }
bool voice_board_echo_cancelled(void) { return false; }
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
// Timestamp the actual post-gain TX and microphone RX DMA descriptors.
// Own the RX queue when enabled: the driver's public read API doesn't say
// which descriptor it consumed and can skip a partly-read one on overflow.
#define XH_TX_DMA_FRAMES 480
#define XH_DMA_FRAMES (VOICE_MIC_RATE / 100)
#define XH_REF_FRAMES (VOICE_MIC_RATE / 50)
#define XH_DMA_US 10000
#define XH_TX_HISTORY 12u
#define XH_RX_HISTORY 8u
static portMUX_TYPE ref_lock = portMUX_INITIALIZER_UNLOCKED;
typedef struct {
    int64_t eof_us;
    unsigned seq;
    int16_t pcm[XH_DMA_FRAMES];
} xh_dma_block_t;
static xh_dma_block_t tx_history[XH_TX_HISTORY], rx_history[XH_RX_HISTORY];
static unsigned tx_sequence, tx_next, tx_count, rx_sequence, rx_head, rx_count, rx_offset;
static bool ref_amp;
static SemaphoreHandle_t rx_available;
static bool rx_tap_ready;
// Capture metadata belongs to the voice task that immediately requests ref.
typedef struct {
    int64_t first_us, last_us;
    unsigned last_sample;
    unsigned count;
    bool continuous;
} xh_capture_t;
static xh_capture_t capture;
static bool capture_prev;
static unsigned capture_prev_sample;

_Static_assert(VOICE_SPEAKER_RATE == 3 * VOICE_MIC_RATE, "reference decimates 3:1");
_Static_assert(XH_TX_DMA_FRAMES == 3 * XH_DMA_FRAMES, "matching DMA periods");

// Track a sample boundary in half-microseconds so 16 kHz (62.5 us per
// sample) is represented exactly without roundoff. EOF is the end boundary.
static int64_t xh_sample_time(const xh_dma_block_t *block, unsigned i) {
    return 2 * block->eof_us - 125 * (int64_t)(XH_DMA_FRAMES - i);
}

static bool IRAM_ATTR xh_tx_sent(i2s_chan_handle_t chan, i2s_event_data_t *event, void *ctx) {
    (void)chan;
    (void)ctx;
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL_ISR(&ref_lock);
    ++tx_sequence;
    if (event->dma_buf && event->size == XH_TX_DMA_FRAMES * sizeof(int32_t)) {
        const int32_t *samples = event->dma_buf;
        xh_dma_block_t *block = &tx_history[tx_next];
        block->seq = tx_sequence;
        block->eof_us = now;
        for (unsigned i = 0, j = 0; i < XH_TX_DMA_FRAMES; i += 3, ++j) {
            block->pcm[j] = ref_amp ? (int16_t)(((samples[i] >> 16) +
                    (samples[i + 1] >> 16) + (samples[i + 2] >> 16)) / 3) : 0;
        }
        tx_next = (tx_next + 1u) % XH_TX_HISTORY;
        if (tx_count < XH_TX_HISTORY) ++tx_count;
    }
    portEXIT_CRITICAL_ISR(&ref_lock);
    return false;
}

static bool IRAM_ATTR xh_rx_received(i2s_chan_handle_t chan, i2s_event_data_t *event, void *ctx) {
    (void)chan;
    (void)ctx;
    const int64_t now = esp_timer_get_time();
    BaseType_t wake = pdFALSE;
    portENTER_CRITICAL_ISR(&ref_lock);
    ++rx_sequence;
    if (event->dma_buf && event->size == XH_DMA_FRAMES * sizeof(int32_t)) {
        if (rx_count == XH_RX_HISTORY) {
            rx_head = (rx_head + 1u) % XH_RX_HISTORY;
            --rx_count;
            rx_offset = 0;
        }
        const int32_t *samples = event->dma_buf;
        xh_dma_block_t *block = &rx_history[(rx_head + rx_count) % XH_RX_HISTORY];
        block->seq = rx_sequence;
        block->eof_us = now;
        for (unsigned i = 0; i < XH_DMA_FRAMES; ++i) block->pcm[i] = samples[i] >> 16;
        ++rx_count;
    }
    portEXIT_CRITICAL_ISR(&ref_lock);
    xSemaphoreGiveFromISR(rx_available, &wake);
    return wake == pdTRUE;
}

static unsigned xh_rx_take(int32_t *out, unsigned n) {
    portENTER_CRITICAL(&ref_lock);
    if (!rx_count) { portEXIT_CRITICAL(&ref_lock); return 0; }
    const xh_dma_block_t *block = &rx_history[rx_head];
    const unsigned available = XH_DMA_FRAMES - rx_offset;
    if (n > available) n = available;
    const unsigned first = block->seq * XH_DMA_FRAMES + rx_offset;
    const int64_t t = xh_sample_time(block, rx_offset);
    if (!capture.count) {
        capture.first_us = t;
        capture.continuous = !capture_prev || first == capture_prev_sample + 1u;
    } else {
        const int64_t delta = t - capture.last_us;
        if (first != capture.last_sample + 1u || delta < -4000 || delta > 4000)
            capture.continuous = false;
    }
    capture.last_sample = first + n - 1u;
    capture.last_us = xh_sample_time(block, rx_offset + n);
    capture.count += n;
    for (unsigned i = 0; i < n; ++i) out[i] = (int32_t)block->pcm[rx_offset + i] * 65536;
    rx_offset += n;
    if (rx_offset == XH_DMA_FRAMES) {
        rx_head = (rx_head + 1u) % XH_RX_HISTORY;
        --rx_count;
        rx_offset = 0;
    }
    portEXIT_CRITICAL(&ref_lock);
    return n;
}

// Copy the reference window at the capture's actual time, even when the
// voice task is behind the DMA. Reject gaps instead of stitching unrelated
// frames. Future TX EOF may arrive a fraction of one 10 ms DMA period late.
static bool xh_ref_copy(int16_t *dst, bool *pending) {
    *pending = false;
    const unsigned oldest = (tx_next + XH_TX_HISTORY - tx_count) % XH_TX_HISTORY;
    if (!tx_count) return false;
    const unsigned newest = (tx_next + XH_TX_HISTORY - 1u) % XH_TX_HISTORY;
    const int64_t want = capture.first_us;
    const int64_t finish = want + 125 * (int64_t)XH_REF_FRAMES;
    if (want < xh_sample_time(&tx_history[oldest], 0) - 63) return false;
    if (finish > xh_sample_time(&tx_history[newest], XH_DMA_FRAMES) + 63) {
        *pending = true;
        return false;
    }
    for (unsigned index = 0; index < tx_count; ++index) {
        const xh_dma_block_t *block = &tx_history[(oldest + index) % XH_TX_HISTORY];
        int64_t diff = want - xh_sample_time(block, 0);
        if (diff < -63 || diff > 125 * (int64_t)XH_DMA_FRAMES - 64) continue;
        unsigned first = (unsigned)((diff + 63) / 125);
        if (first >= XH_DMA_FRAMES) continue;
        unsigned copied = 0;
        for (;;) {
            unsigned take = XH_DMA_FRAMES - first;
            if (take > XH_REF_FRAMES - copied) take = XH_REF_FRAMES - copied;
            memcpy(dst + copied, block->pcm + first, take * sizeof(*dst));
            copied += take;
            if (copied == XH_REF_FRAMES) return true;
            if (++index >= tx_count) {
                *pending = true;
                return false;
            }
            const xh_dma_block_t *next = &tx_history[(oldest + index) % XH_TX_HISTORY];
            const int64_t gap = next->eof_us - block->eof_us;
            if (next->seq != block->seq + 1u || gap < 8000 || gap > 12000) return false;
            block = next;
            first = 0;
        }
    }
    return false;
}

bool voice_board_xh_aec_reference(int16_t *dst, unsigned *eof_sequence) {
    if (!dst || !capture.continuous || capture.count != XH_REF_FRAMES) return false;
    // Ignore stale capture after an extended stall, even if history survives.
    const int64_t elapsed = esp_timer_get_time() - capture.last_us / 2;
    if (elapsed < 0 || elapsed > 100000) return false;
    bool pending;
    portENTER_CRITICAL(&ref_lock);
    bool valid = xh_ref_copy(dst, &pending);
    portEXIT_CRITICAL(&ref_lock);
    // At most one TX DMA period, independent of FreeRTOS tick rate.
    // Once primed, the mic simply stays one descriptor behind; do not
    // abandon all frames when the clocks have an ordinary phase offset.
    const int64_t deadline = esp_timer_get_time() + 11000;
    for (TickType_t ticks = pdMS_TO_TICKS(11) + 1;
         !valid && pending && ticks && esp_timer_get_time() < deadline; --ticks) {
        vTaskDelay(1);
        portENTER_CRITICAL(&ref_lock);
        valid = xh_ref_copy(dst, &pending);
        portEXIT_CRITICAL(&ref_lock);
    }
    if (valid && eof_sequence) *eof_sequence = capture.last_sample / XH_DMA_FRAMES;
    return valid;
}
#endif
/* BEGIN VOLUME KEYS */
#define VOL_DEBOUNCE_US 30000
#define VOL_LONG_HOLD_US 800000
#define VOL_CHORD_HOLD_US 700000
typedef struct {
    bool raw_down;
    bool stable_down;
    int64_t changed_at;
    int64_t pressed_at;
    bool long_fired;
} volume_key_t;

static bool volume_keys_ready;
static volume_key_t volume_up, volume_down;
static int64_t both_since = -1;
static bool chord_latched, chord_fired;

static bool volume_key_sample(volume_key_t *key, bool down, int64_t now) {
    if (down != key->raw_down) {
        key->raw_down = down;
        key->changed_at = now;
    } else if (down != key->stable_down && now - key->changed_at >= VOL_DEBOUNCE_US) {
        key->stable_down = down;
        if (down) {
            key->pressed_at = now;
            key->long_fired = false;
        }
        return !down;
    }
    return false;
}

static int volume_key_dispatch(volume_key_t *key, bool down, bool released, int direction, int64_t now) {
    if (key->long_fired) return 0;
    if (((down && key->stable_down) || released) &&
            (released ? key->changed_at : now) - key->pressed_at >= VOL_LONG_HOLD_US) {
        key->long_fired = true;
        (void)xh_dash_long_key(direction);
        return 0;
    }
    return released && !xh_dash_key(direction) ? direction : 0;
}

int voice_board_dial_steps(void) {
    if (!volume_keys_ready) return 0;
    const int64_t now = esp_timer_get_time();
    const bool plus = gpio_get_level(VOL_UP) == 0;
    const bool minus = gpio_get_level(VOL_DOWN) == 0;
    const bool plus_release = volume_key_sample(&volume_up, plus, now);
    const bool minus_release = volume_key_sample(&volume_down, minus, now);
    // Give the chord first refusal, including staggered presses of a pair.
    // Only a debounced, continuously held pair can wake caption replay.
    if (plus && minus) {
        chord_latched = true;
        if (volume_up.stable_down && volume_down.stable_down && !chord_fired) {
            if (both_since < 0) both_since = now;
            if (now - both_since >= VOL_CHORD_HOLD_US) {
                chord_fired = true;
                (void)xh_dash_key(0);
            }
        }
        return 0;
    }
    both_since = -1;
    if (chord_latched) {
        if (!plus && !minus && !volume_up.stable_down && !volume_down.stable_down) {
            chord_latched = false;
            chord_fired = false;
        }
        return 0;
    }

    const int up_step = volume_key_dispatch(&volume_up, plus, plus_release, 1, now);
    const int down_step = volume_key_dispatch(&volume_down, minus, minus_release, -1, now);
    return up_step + down_step;
}
/* END VOLUME KEYS */
void voice_board_amp(bool on) {
    if (tx) gpio_set_level(SPK_EN, on);
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
    portENTER_CRITICAL(&ref_lock);
    ref_amp = on;
    portEXIT_CRITICAL(&ref_lock);
#endif
}

esp_err_t voice_board_mic_start(void) {
    if (!rx) return ESP_ERR_INVALID_STATE;
    if (mic_on) return ESP_OK;
    mic_dc = 0;
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
    if (rx_tap_ready) {
        portENTER_CRITICAL(&ref_lock);
        rx_head = rx_count = rx_offset = 0;
        portEXIT_CRITICAL(&ref_lock);
        (void)xSemaphoreTake(rx_available, 0);
        capture_prev = false;
        capture = (xh_capture_t){0};
    }
#endif
    esp_err_t e = i2s_channel_enable(rx);
    mic_on = e == ESP_OK;
    return e;
}
void voice_board_mic_stop(void) {
    if (mic_on) { i2s_channel_disable(rx); mic_on = false; }
}
size_t voice_board_mic_read(int16_t *pcm, size_t frames, int *peak) {
    *peak = 0;
    if (!mic_on) return 0;
    int32_t buf[CHUNK];
    size_t handled = 0;
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
    capture = (xh_capture_t){0};
#endif
    while (handled < frames) {
        size_t n = frames - handled;
        if (n > CHUNK) n = CHUNK;
        size_t got = 0;
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
        if (rx_tap_ready) {
            while (!(got = xh_rx_take(buf, n))) {
                if (xSemaphoreTake(rx_available, pdMS_TO_TICKS(250)) != pdTRUE) break;
            }
            if (!got) break;
        } else
#endif
        {
            esp_err_t e = i2s_channel_read(rx, buf, n * sizeof(*buf), &got, 250);
            if (e != ESP_OK || !got) break;
            got /= sizeof(*buf);
        }
        for (size_t i = 0; i < got; i++) {
            int32_t v = buf[i] >> 16;
            mic_dc += (v * 256 - mic_dc) >> 8;
            v -= mic_dc >> 8;
            if (v > INT16_MAX) v = INT16_MAX;
            if (v < INT16_MIN) v = INT16_MIN;
            pcm[handled++] = (int16_t)v;
            int abs_v = v < 0 ? -v : v;
            if (abs_v > *peak) *peak = abs_v;
        }
    }
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
    if (capture.count) {
        capture_prev_sample = capture.last_sample;
        capture_prev = true;
    }
#endif
    return handled;
}
/* BEGIN XH DUCK */
#define XH_DUCK_RELEASE_US 120000
#define XH_DUCK_HALF (VOICE_SPEAKER_RATE * 120 / 1000)
#define XH_DUCK_FULL (2 * XH_DUCK_HALF)
#define XH_DUCK_ATTACK_STEP 6

static atomic_bool duck_requested;
// Envelope and write timestamp are exclusively owned by voice_player's TX task.
static int duck_gain = XH_DUCK_FULL;
static int64_t duck_last_write;

void voice_board_xh_set_duck(bool active) {
    atomic_store(&duck_requested, active);
}

static int32_t xh_duck_sample(int32_t pcm, bool active) {
    if (active && duck_gain > XH_DUCK_HALF) {
        duck_gain -= XH_DUCK_ATTACK_STEP;
        if (duck_gain < XH_DUCK_HALF) duck_gain = XH_DUCK_HALF;
    } else if (!active && duck_gain < XH_DUCK_FULL) {
        ++duck_gain;
    }
    if (duck_gain == XH_DUCK_FULL) return pcm;
    return (int32_t)((int64_t)pcm * duck_gain / XH_DUCK_FULL);
}

static void xh_duck_after_gap(int64_t now, bool active) {
    if (!active && now - duck_last_write >= XH_DUCK_RELEASE_US) duck_gain = XH_DUCK_FULL;
}
/* END XH DUCK */

esp_err_t voice_board_speaker_write(const int32_t *frames, size_t count) {
    if (!tx) return ESP_ERR_INVALID_STATE;
    int32_t mono[CHUNK];
    const int gain = atomic_load(&volume);
    while (count) {
        size_t n = count > CHUNK ? CHUNK : count;
        const bool duck = atomic_load(&duck_requested);
        xh_duck_after_gap(esp_timer_get_time(), duck);
        for (size_t i = 0; i < n; i++) {
            int64_t sum = (int64_t)frames[2*i] + frames[2*i+1];
            // TX EOF captures these actual post-volume, post-duck samples.
            mono[i] = xh_duck_sample((int32_t)(sum * gain / 200), duck);
        }
        size_t sent = 0;
        esp_err_t e = i2s_channel_write(tx, mono, n * sizeof(*mono), &sent, 250);
        duck_last_write = esp_timer_get_time();
        if (e != ESP_OK) return e;
        if (sent != n * sizeof(*mono)) return ESP_ERR_TIMEOUT;
        count -= n;
        frames += 2*n;
    }
    return ESP_OK;
}
esp_err_t voice_board_init(void) {
    gpio_config_t amp = { .pin_bit_mask = 1ULL << SPK_EN, .mode = GPIO_MODE_OUTPUT };
    esp_err_t e = gpio_config(&amp);
    if (e != ESP_OK) return e;
    gpio_set_level(SPK_EN, 0);
    const gpio_config_t keys = {
        .pin_bit_mask = (1ULL << VOL_UP) | (1ULL << VOL_DOWN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    volume_keys_ready = gpio_config(&keys) == ESP_OK;
    if (!volume_keys_ready) ESP_LOGW("xh_s3e.voice", "volume keys unavailable");
    i2s_chan_config_t a = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    i2s_chan_config_t b = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_1, I2S_ROLE_MASTER);
    a.auto_clear_after_cb = true;
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
    // Match the TX EOF cadence to the RX DMA, not the speaker prebuffer.
    a.dma_frame_num = XH_TX_DMA_FRAMES;
    a.dma_desc_num = 4;
    b.dma_frame_num = XH_DMA_FRAMES;
#endif
    e = i2s_new_channel(&a, &tx, NULL);
    if (e != ESP_OK) goto fail;
    e = i2s_new_channel(&b, NULL, &rx);
    if (e != ESP_OK) goto fail;
    i2s_std_config_t c = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(VOICE_SPEAKER_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {.mclk=I2S_GPIO_UNUSED,.bclk=SPK_BCLK,.ws=SPK_WS,.dout=SPK_DOUT,.din=I2S_GPIO_UNUSED},
    };
    c.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
    e = i2s_channel_init_std_mode(tx, &c);
    if (e != ESP_OK) goto fail;
    c.clk_cfg.sample_rate_hz = VOICE_MIC_RATE;
    c.gpio_cfg.bclk = MIC_BCLK;
    c.gpio_cfg.ws = MIC_WS;
    c.gpio_cfg.dout = I2S_GPIO_UNUSED;
    c.gpio_cfg.din = MIC_DIN;
    e = i2s_channel_init_std_mode(rx, &c);
    if (e != ESP_OK) goto fail;
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
    const i2s_event_callbacks_t cbs = { .on_sent = xh_tx_sent };
    e = i2s_channel_register_event_callback(tx, &cbs, NULL);
    if (e == ESP_OK && (rx_available = xSemaphoreCreateBinary())) {
        const i2s_event_callbacks_t mic_cbs = { .on_recv = xh_rx_received };
        rx_tap_ready = i2s_channel_register_event_callback(rx, &mic_cbs, NULL) == ESP_OK;
    }
    if (!rx_tap_ready) {
        if (rx_available) { vSemaphoreDelete(rx_available); rx_available = NULL; }
        const i2s_event_callbacks_t none = {0};
        (void)i2s_channel_register_event_callback(tx, &none, NULL);
        ESP_LOGW("xh_s3e.voice", "no synchronized software AEC reference; use buttons");
    }
#endif
    e = i2s_channel_enable(tx);
    if (e == ESP_OK) return ESP_OK;
fail:
#if CONFIG_MUSE_VOICE_SOFTWARE_AEC
    if (rx_available) { vSemaphoreDelete(rx_available); rx_available = NULL; }
    rx_tap_ready = false;
#endif
    if (rx) i2s_del_channel(rx);
    if (tx) i2s_del_channel(tx);
    rx = NULL;
    tx = NULL;
    return e;
}
