"""Exercise the dashboard's real key dispatcher without ESP hardware."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "main/xh_dashboard.inc").read_text()
dispatch = source[source.index("static bool xh_stage_quiet("):source.index("void xh_dash_long_key(")]
with tempfile.TemporaryDirectory() as path:
    c = Path(path) / "key.c"
    binary = Path(path) / "key"
    c.write_text("""
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#define ESP_PLATFORM 1
typedef enum { XH_IDLE, XH_ENDED, XH_ERROR, XH_REPLY, XH_LISTENING } xh_stage_t;
static struct { xh_stage_t stage; int64_t activity; bool review; unsigned review_page; } xh_state;
static bool eligible;
static int locked, requests;
#define portENTER_CRITICAL(lock) (++locked)
#define portEXIT_CRITICAL(lock) (--locked)
static int64_t esp_timer_get_time(void) { return 1; }
static bool voice_can_barge_in(void) { return eligible; }
static void voice_request_barge_in(void) { assert(!locked); ++requests; }
""" + dispatch + """
int main(void) {
    assert(xh_dash_key(0) && xh_state.review && requests == 0);
    assert(xh_dash_key(1) && xh_state.review_page == 1);
    assert(xh_dash_key(0) && !xh_state.review);
    xh_state.stage = XH_REPLY;
    assert(xh_dash_key(0) && requests == 0);
    eligible = true;
    assert(xh_dash_key(0) && requests == 1);
    assert(!xh_dash_key(-1) && requests == 1);
    xh_state.stage = XH_LISTENING;
    assert(xh_dash_key(0) && requests == 1 && !xh_state.review);
}
""")
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(c), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
