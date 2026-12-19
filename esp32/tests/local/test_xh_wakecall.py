"""Exercise the actual XH wake-to-call dispatcher with mock mic/chat state."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class WakeCallTests(unittest.TestCase):
    def test_dispatch(self):
        voice = (ROOT / "main/voice.c").read_text()
        dispatch = "static bool xh_dispatch_wake_call(void)" + voice.split(
            "static bool xh_dispatch_wake_call(void)", 1
        )[1].split("\n#endif", 1)[0]
        stubs = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdatomic.h>
#define ESP_LOGI(...)
static bool press, armed, muted, pairing, linked, ready;
static unsigned calls;
static atomic_bool s_wifi_turn;
static bool pressed_again(int ms) { assert(ms == 0); return press; }
static bool wake_word_turn_wanted(void) { return armed; }
static bool voice_board_muted(void) { return muted; }
static bool link_pairing_confirmation_required(void) { return pairing; }
static bool muse_chat_ready(void) { return linked; }
static bool muse_voice_call_ready(void) { return ready; }
static void run_call(void) { assert(atomic_load(&s_wifi_turn)); ++calls; }
"""
        exercise = r"""
int main(void) {
    armed = linked = ready = true;
    press = true;
    assert(!xh_dispatch_wake_call() && calls == 0);
    press = false;
    armed = false;
    assert(xh_dispatch_wake_call() && calls == 0);
    armed = true;
    muted = true;
    assert(xh_dispatch_wake_call() && calls == 0);
    muted = false;
    pairing = true;
    assert(xh_dispatch_wake_call() && calls == 0);
    pairing = false;
    linked = false;
    assert(xh_dispatch_wake_call() && calls == 0);
    linked = true;
    ready = false;
    assert(xh_dispatch_wake_call() && calls == 0);
    ready = true;
    assert(xh_dispatch_wake_call() && calls == 1);
    assert(!atomic_load(&s_wifi_turn));
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            file = Path(tmp) / "dispatch.c"
            exe = Path(tmp) / "dispatch"
            file.write_text(stubs + dispatch + exercise)
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(file), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_call_keeps_original_gate_and_hangup(self):
        voice = (ROOT / "main/voice.c").read_text()
        self.assertIn("if (xh_dispatch_wake_call()) continue;", voice)
        self.assertIn("keep_preroll = false;", voice)
        call = voice.split("static void run_call(void)", 1)[1]
        self.assertIn("if (got && !muted && live && !hung_up", call)
        self.assertIn("if (!hung_up && (press || muted || !got))", call)
        self.assertIn("muse_voice_call_end();", call)


if __name__ == "__main__":
    unittest.main()
