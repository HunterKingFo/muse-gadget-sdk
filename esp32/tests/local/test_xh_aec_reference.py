"""Exercise the production DMA callback/math and voice-path privacy guards."""
import pathlib
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]


class EchoReferenceTest(unittest.TestCase):
    def test_post_gain_dma_blocks_order_and_staleness(self):
        board = (ROOT / "main/voice_board_xh_s3e_ai.c").read_text()
        production = board.split("#define XH_TX_DMA_FRAMES", 1)[1].split(
            "#endif\n/* BEGIN VOLUME KEYS */", 1
        )[0]
        with tempfile.TemporaryDirectory() as tmp:
            source = pathlib.Path(tmp) / "ref.c"
            source.write_text("""
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <assert.h>
#define VOICE_MIC_RATE 16000
#define VOICE_SPEAKER_RATE 48000
#define IRAM_ATTR
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) ((void)(p))
#define portEXIT_CRITICAL(p) ((void)(p))
#define portENTER_CRITICAL_ISR(p) ((void)(p))
#define portEXIT_CRITICAL_ISR(p) ((void)(p))
typedef int portMUX_TYPE;
typedef int SemaphoreHandle_t;
typedef int BaseType_t;
typedef unsigned TickType_t;
#define pdMS_TO_TICKS(ms) ((unsigned)(ms))
#define pdFALSE 0
#define pdTRUE 1
static void xSemaphoreGiveFromISR(int sem, int *wake) { (void)sem; (void)wake; }
static void vTaskDelay(int ticks);
typedef void *i2s_chan_handle_t;
typedef struct { const void *dma_buf; unsigned size; } i2s_event_data_t;
static int64_t fake_time;
static int64_t esp_timer_get_time(void) { return fake_time; }
#define XH_TX_DMA_FRAMES""" + production + """
static void put_tx(int64_t time, int value, bool valid) {
    int32_t pcm[480];
    for (unsigned i = 0; i < 480; ++i) pcm[i] = value * 65536;
    i2s_event_data_t event = {valid ? pcm : NULL, sizeof(pcm)};
    fake_time = time;
    xh_tx_sent(0, &event, 0);
}

static bool complete_tx_while_waiting;
static void vTaskDelay(int ticks) {
    fake_time += 1000 * ticks;
    if (complete_tx_while_waiting && fake_time == 30000) put_tx(30000, 300, true);
}

static void put_rx(int64_t time, bool valid) {
    int32_t pcm[160] = {0};
    i2s_event_data_t event = {valid ? pcm : NULL, sizeof(pcm)};
    fake_time = time;
    xh_rx_received(0, &event, 0);
}

static void take_capture(void) {
    int32_t raw[160];
    capture = (xh_capture_t){0};
    for (unsigned i = 0; i < 2; ++i) {
        // Exercise partial descriptor ownership and offset tracking.
        assert(xh_rx_take(raw, 128) == 128);
        assert(xh_rx_take(raw, 160) == 32);
    }
    capture_prev = true;
    capture_prev_sample = capture.last_sample;
}

int main(void) {
    int16_t ref[320];
    unsigned seq = 0;
    (void)rx_tap_ready;
    ref_amp = true;
    put_tx(10000, 100, true);
    put_tx(20000, -200, true);
    put_rx(12000, true);
    put_rx(22000, true);
    put_tx(30000, 300, true);
    // Later writes cannot shift the reference for lagging DMA reads.
    ref_amp = false;
    put_tx(40000, 400, true);
    put_tx(50000, 500, true);
    put_rx(32000, true);
    put_rx(42000, true);
    fake_time = 53000;
    take_capture();
    assert(voice_board_xh_aec_reference(ref, &seq));
    assert(seq == 2);
    for (unsigned i = 0; i < 320; ++i)
        assert(ref[i] == (i < 128 ? 100 : i < 288 ? -200 : 300));
    take_capture();
    assert(voice_board_xh_aec_reference(ref, &seq));
    assert(seq == 4);
    for (unsigned i = 0; i < 320; ++i) assert(ref[i] == (i < 128 ? 300 : 0));

    ref_amp = true;
    put_tx(60000, 600, true);
    put_tx(70000, 700, false);
    put_tx(80000, 800, true);
    put_tx(90000, 900, true);
    put_rx(62000, true);
    put_rx(72000, true);
    fake_time = 91000;
    take_capture();
    assert(!voice_board_xh_aec_reference(ref, &seq)); // both RX and TX skipped a block

    // Refill, then run ahead faster than the host consumes RX. A capture
    // that starts after a gap is rejected, but the next clean one recovers.
    for (int64_t t = 100000; t <= 210000; t += 10000) {
        put_tx(t, (int)(t / 1000), true);
        put_rx(t + 2000, true);
    }
    fake_time = 213000;
    take_capture();
    assert(!voice_board_xh_aec_reference(ref, &seq));
    take_capture();
    assert(voice_board_xh_aec_reference(ref, &seq));
    fake_time += 100000;
    assert(!voice_board_xh_aec_reference(ref, &seq));

    // TX may still be in flight when RX is consumed. Wait only through a
    // bounded DMA period, then use precisely that upcoming block.
    rx_head = rx_count = rx_offset = tx_next = tx_count = 0;
    capture_prev = false;
    put_tx(10000, 100, true);
    put_tx(20000, 200, true);
    put_rx(12000, true);
    put_rx(22000, true);
    take_capture();
    assert(!voice_board_xh_aec_reference(ref, &seq));
    assert(fake_time <= 34000);
    fake_time = 22000;
    complete_tx_while_waiting = true;
    assert(voice_board_xh_aec_reference(ref, &seq));
    assert(fake_time == 30000 && ref[319] == 300);
    return 0;
}
""")
            binary = pathlib.Path(tmp) / "ref"
            subprocess.run(
                ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary)],
                check=True,
            )
            subprocess.run([str(binary)], check=True)

    def test_no_keyword_audio_in_uplink(self):
        call = (ROOT / "main/voice.c").read_text().split("static void run_call(void)", 1)[1]
        call = call.split("led_status_set_voice(LED_VOICE_IDLE);", 1)[0]
        self.assertIn("keyword_running && playing && aec_synced", call)
        self.assertIn("xh_kw_feed(muse_aec_output(aec), cleaned, diag_active)", call)
        self.assertNotIn("muse_voice_call_audio(muse_aec_output", call)
        self.assertNotIn("wake_word_take_preroll", call)
        self.assertLess(call.index("muse_voice_call_end()"), call.index("if (button_barge || keyword_barge)"))
        self.assertLess(call.index("voice_player_stop();", call.index("if (button_barge")),
                        call.index("muse_voice_call_barge_in()"))
        self.assertIn("if (barge_pending) break;\n#endif\n            if (!n)", call)
