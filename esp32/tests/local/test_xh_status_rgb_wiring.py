"""Check the RGB is driven from the OLED task, not the voice/wake task."""
from pathlib import Path
import unittest

MAIN = Path(__file__).resolve().parents[2] / "main"
LED = (MAIN / "led_status.c").read_text()
DASHBOARD = (MAIN / "xh_dashboard.inc").read_text()


class StatusRgbWiringTest(unittest.TestCase):
    def test_rgb_uses_the_oled_sleep_state_after_render(self):
        self.assertIn("xh_status_rgb(xh_display_asleep, conn, stage,", LED)
        self.assertRegex(LED, r"xh_dashboard_render\(state, volume\);\s*xh_rgb_render\(state, xh_draw.stage\);")
        self.assertIn("xh_display_asleep=off;", DASHBOARD)
        self.assertRegex(DASHBOARD, r"xh_dashboard_power\(sleep\);\s*if \(sleep\) return;")

    def test_rgb_setup_is_board_specific_and_failure_preserves_oled(self):
        self.assertIn(".strip_gpio_num = 48,", LED)
        self.assertIn(".max_leds = 1,", LED)
        self.assertIn("led_strip_clear(s_xh_rgb)", LED)
        self.assertRegex(LED, r"CONFIG_HOMEHUB_LED_BACKEND_XH_S3E_SSD1306 && CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI\s+#include \"led_strip.h\"")
        self.assertRegex(LED, r"xh_rgb_init\(\);\s*#endif\s*ESP_LOGI\(TAG, \"LED status ready:")
