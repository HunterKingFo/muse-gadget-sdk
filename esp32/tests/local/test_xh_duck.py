"""Check the actual XH TX duck envelope with host UBSan."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
board = (root / "main/voice_board_xh_s3e_ai.c").read_text()
envelope = board.split("/* BEGIN XH DUCK */")[1].split("/* END XH DUCK */")[0]
with tempfile.TemporaryDirectory() as path:
    c = Path(path) / "duck.c"
    binary = Path(path) / "duck"
    c.write_text("""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#define VOICE_SPEAKER_RATE 48000
""" + envelope + """
int main(void) {
    int32_t out = INT32_MAX;
    assert(xh_duck_sample(INT32_MIN, false) == INT32_MIN);
    assert(xh_duck_sample(INT32_MAX, false) == INT32_MAX);
    voice_board_xh_set_duck(true);
    for (int i=0; i<960; ++i) {
        int32_t next=xh_duck_sample(INT32_MAX, atomic_load(&duck_requested));
        assert(next<out);
        out=next;
    }
    assert(out==INT32_MAX/2);
    assert(xh_duck_sample(INT32_MIN, true)==INT32_MIN/2);
    assert(xh_duck_sample(0, true)==0);
    voice_board_xh_set_duck(false);
    for (int i=0; i<5760; ++i) {
        int32_t next=xh_duck_sample(INT32_MAX, atomic_load(&duck_requested));
        assert(next>out);
        out=next;
    }
    assert(out==INT32_MAX);
    (void)xh_duck_sample(INT32_MAX, true);
    duck_last_write=90000;
    xh_duck_after_gap(209999,false);
    assert(duck_gain != XH_DUCK_FULL);
    xh_duck_after_gap(210000,true);
    assert(duck_gain != XH_DUCK_FULL);
    xh_duck_after_gap(210000,false);
    assert(xh_duck_sample(INT32_MIN,false)==INT32_MIN);
}
""")
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=undefined","-fno-sanitize-recover=all",
                    str(c), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
