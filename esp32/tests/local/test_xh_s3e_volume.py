"""Exercise the production GPIO volume handler with a fake clock and pins."""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

BOARD = Path(__file__).resolve().parents[2] / "main/voice_board_xh_s3e_ai.c"


class VolumeKeys(unittest.TestCase):
    def test_press_release_bounce_and_both_buttons(self):
        board = BOARD.read_text()
        self.assertRegex(board, r"#define VOL_UP GPIO_NUM_40")
        self.assertRegex(board, r"#define VOL_DOWN GPIO_NUM_39")
        self.assertRegex(board, r"\.pin_bit_mask\s*=\s*\(1ULL << VOL_UP\) \| \(1ULL << VOL_DOWN\)")
        self.assertIn("GPIO_PULLUP_ENABLE", board)
        unit = re.search(r"/\* BEGIN VOLUME KEYS \*/(.*?)/\* END VOLUME KEYS \*/", board, re.S)
        self.assertIsNotNone(unit)
        source = """
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define VOL_UP 40
#define VOL_DOWN 39
static int levels[41];
static int64_t now;
static int gpio_get_level(int pin) { return levels[pin]; }
static int64_t esp_timer_get_time(void) { return now; }
static int chord_count, plus_count, minus_count, long_plus_count, long_minus_count;
void xh_dash_long_key(int direction) {
    if (direction > 0) ++long_plus_count;
    else ++long_minus_count;
}
static bool replay_consumes;
bool xh_dash_key(int direction) {
    if (direction == 0) { ++chord_count; return true; }
    if (direction > 0) ++plus_count;
    else ++minus_count;
    return replay_consumes;
}
""" + unit.group(1) + """
static void expect(int ms, int up_pressed, int down_pressed, int steps) {
    now = (int64_t)ms * 1000;
    levels[VOL_UP] = !up_pressed;
    levels[VOL_DOWN] = !down_pressed;
    assert(voice_board_dial_steps() == steps);
}
int main(void) {
    expect(0,0,0,0);
    volume_keys_ready = true;
    expect(20,0,0,0);
    expect(40,1,0,0);
    expect(60,0,0,0);  /* bounced */
    expect(80,1,0,0);
    expect(100,1,0,0);
    expect(120,1,0,0);
    expect(180,1,0,0);
    expect(200,1,0,0);
    expect(500,1,0,0);  /* one callback and step per press */
    assert(plus_count == 0);
    expect(520,0,0,0);
    expect(560,0,0,1);
    assert(plus_count == 1);
    replay_consumes = true;
    expect(580,0,1,0);
    expect(620,0,1,0);
    expect(700,0,1,0);  /* replay consumes a normal key */
    assert(minus_count == 0);
    expect(720,0,0,0);
    expect(760,0,0,0);
    assert(minus_count == 1);
    replay_consumes = false;
    expect(800,1,0,0);
    expect(840,1,0,0);
    expect(880,1,1,0);  /* staggered chord cancels pending volume */
    expect(920,1,1,0);
    expect(1600,1,1,0);
    assert(chord_count == 0);
    expect(1620,1,1,0);
    expect(2400,1,1,0);
    assert(chord_count == 1 && plus_count == 1 && minus_count == 1);
    expect(2440,0,1,0);
    expect(3100,0,1,0); /* still suppressed until both are released */
    expect(3120,0,0,0);
    expect(3160,0,0,0);
    expect(3200,1,1,0);
    expect(3240,1,1,0);
    expect(3500,0,0,0); /* too short for replay or volume */
    expect(3540,0,0,0);
    assert(chord_count == 1);
    expect(3600,0,1,0);
    expect(3640,0,1,0);
    expect(3660,0,0,0);
    expect(3700,0,0,-1); /* normal short tap still works */
    assert(minus_count == 2);
    expect(3800,1,0,0);
    expect(3840,1,0,0);
    expect(4639,1,0,0);
    assert(long_plus_count == 0);
    expect(4640,1,0,0);
    expect(4700,1,0,0);
    assert(long_plus_count == 1);
    expect(4720,0,0,0);
    expect(4760,0,0,0);
    assert(plus_count == 1);
    expect(4800,0,1,0);
    expect(4840,0,1,0);
    expect(5640,0,1,0);
    expect(5650,0,0,0);
    expect(5690,0,0,0);
    assert(long_minus_count == 1 && minus_count == 2);
    expect(5800,0,1,0);
    expect(5840,0,1,0);
    expect(6630,1,1,0); /* late chord still has priority over an unfired long */
    expect(6670,1,1,0);
    expect(7370,1,1,0);
    assert(chord_count == 2 && long_minus_count == 1);
}
"""
        with tempfile.TemporaryDirectory() as directory:
            main = Path(directory) / "main.c"
            main.write_text(source)
            output = Path(directory) / "test"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(main), "-o", str(output)], check=True)
            subprocess.run([str(output)], check=True)


if __name__ == "__main__":
    unittest.main()
