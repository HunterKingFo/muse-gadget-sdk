"""The button-only profile preserves standby wake but never enables voice interruption."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ButtonOnlyTests(unittest.TestCase):
    def test_disabled_voice_interrupt_cannot_be_enabled_over_usb(self):
        source = (ROOT / "main/voice.c").read_text()
        start = source.index("static atomic_bool s_can_barge")
        end = source.index("\n#endif\n\n// A realtime call", start)
        harness = """
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#define XH_WAKE_CALL 1
#define CONFIG_MUSE_VOICE_SOFTWARE_AEC 0
""" + source[start:end] + """
int main(void) {
    if (!voice_barge_console("barge")) return 1;
    if (!voice_barge_console("barge.on")) return 2;
    atomic_store(&s_can_barge, true);
    voice_request_barge_in();
    if (!atomic_exchange(&s_barge_button, false)) return 3;
    if (!voice_barge_console("barge")) return 4;
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            file = Path(tmp) / "button.c"
            exe = file.with_suffix("")
            file.write_text(harness)
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            str(file), "-o", str(exe)], check=True)
            lines = subprocess.check_output([str(exe)], text=True).splitlines()
        reports = [line for line in lines if line.startswith("@barge {")]
        self.assertEqual(len(reports), 3)
        for report in reports:
            self.assertIn('"voice_requested":false', report)
        self.assertIn('"interruptible":true', reports[-1])


if __name__ == "__main__":
    unittest.main()
