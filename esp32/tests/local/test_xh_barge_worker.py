"""Check task boundaries and that skipped/late blocks cannot trigger the next reply."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class TestXhBargeWorker(unittest.TestCase):
    def test_epoch_mailbox_is_consumed_and_invalidated(self):
        src = (ROOT / "main/xh_barge_worker.inc").read_text()
        functions = src[src.index("static void xh_kw_invalidate"):src.index("static void xh_kw_end")]
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory)
            (p / "test.c").write_text("""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stddef.h>
#include <string.h>
#define pdTRUE 1
#define XH_KW_JOB_SAMPLES 512
static atomic_uint s_kw_epoch = 1, s_kw_hit, s_kw_drop;
static int s_kw_jobs, fake_full;
static struct { unsigned epoch, n; int64_t ready_at; bool profile; int16_t pcm[512]; } s_kw_submit;
static int64_t esp_timer_get_time(void) { return 27; }
static int xQueueSend(int q, void *p, int ticks) {
    (void)q; (void)p;
    assert(ticks == 0);
    return !fake_full;
}
""" + functions + """
int main(void) {
    int16_t pcm[10] = {15, -2};
    xh_kw_feed(pcm, 10, true);
    assert(s_kw_submit.epoch == 1 && s_kw_submit.n == 10 && s_kw_submit.ready_at == 27);
    assert(s_kw_submit.pcm[0] == 15 && s_kw_submit.pcm[1] == -2);
    atomic_store(&s_kw_hit, 1);
    assert(xh_kw_take());
    assert(!xh_kw_take());
    fake_full = 1;
    xh_kw_feed(pcm, 10, true);
    assert(atomic_load(&s_kw_drop) == 1 && atomic_load(&s_kw_epoch) == 2);
    atomic_store(&s_kw_hit, 1);  // stale asynchronous result cannot escape into a later reply
    assert(!xh_kw_take());
    atomic_store(&s_kw_hit, 2);
    assert(xh_kw_take());
    xh_kw_invalidate();
    assert(!xh_kw_take());
    return 0;
}
""")
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(p / "test.c"), "-o", str(p / "test")], check=True)
            subprocess.run([str(p / "test")], check=True)

    def test_no_network_calls_in_keyword_worker(self):
        src = (ROOT / "main/xh_barge_worker.inc").read_text()
        self.assertNotIn("muse_voice_call_audio", src)
        self.assertIn("XH_KW_MAX_AGE_US", src)
        self.assertIn("xTaskNotifyGive(owner)", src)
        self.assertIn("ulTaskNotifyTake(pdTRUE, portMAX_DELAY)", src)
