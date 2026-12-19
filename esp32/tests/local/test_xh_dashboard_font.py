"""Offline checks for the XH-S3E dashboard's Traditional and Simplified Chinese glyph table."""
from pathlib import Path
import re
import hashlib
import zlib
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "main/xh_dash_font.inc"
GENERATOR = ROOT / "tools/gen_xh_dashboard_font.py"


class DashboardFontTest(unittest.TestCase):
    def read_tables(self):
        text = OUT.read_text(encoding="utf-8")
        codes, data = text.split("static const uint32_t xh_cjk_offsets[] = {")
        code_table = codes.split("static const uint16_t xh_cjk_codes[] = {")[1]
        chars = [int(s, 16) for s in re.findall(r"0x[\da-f]{4}\b", code_table)]
        offsets, packed = data.split("static const uint8_t xh_cjk_pack[] = {")
        offsets = [int(s) for s in re.findall(r"\b\d+\b", offsets)]
        packed = bytes(int(s, 16) for s in re.findall(r"0x[\da-f]{2}\b", packed))
        self.assertEqual(offsets[0], 0)
        self.assertEqual(offsets[-1], len(packed))
        self.assertGreaterEqual(32*len(chars) - len(packed) - 4*len(offsets), 90*1024)
        blocks = [zlib.decompress(packed[a:b]) for a,b in zip(offsets, offsets[1:])]
        self.assertTrue(all(len(block) == 256*32 for block in blocks[:-1]))
        uncompressed = b"".join(blocks)
        glyphs = [uncompressed[i:i+32] for i in range(0,len(uncompressed),32)]
        return chars, glyphs

    def test_big5_and_gb2312_coverage_and_flash_limit(self):
        chars, glyphs = self.read_tables()
        self.assertEqual(chars, sorted(set(chars)))
        self.assertEqual(len(chars), len(glyphs))
        self.assertGreaterEqual(len(chars), 10887)
        self.assertLess(len(chars) * 34, 385 * 1024)
        self.assertTrue(all(len(pixels) == 32 for pixels in glyphs))
        table = dict(zip(chars, glyphs))
        identity = b"".join(c.to_bytes(2, "little") + row for c, row in zip(chars, glyphs))
        self.assertEqual(hashlib.sha256(identity).hexdigest(),
                         "68f8ac8323c2b24b2f318618669d8986c4bf5811817155baf32497fa864e3273")
        required = "待命連線中聆聽錄音送出思考回覆錯已掛斷請說話配對重時間短按通長麥克風靜辨識繁體臺灣你好測試，很高興見到。今天想聊什麼？…—–×℃°→←↑↓±✓✔✗★☆●○•％"
        self.assertFalse(set(map(ord, required)) - table.keys())
        self.assertTrue(all(any(table[ord(char)]) for char in required))
        simplified = set()
        for lead in range(0xB0, 0xF8):
            for trail in range(0xA1, 0xFF):
                try:
                    simplified.add(ord(bytes([lead, trail]).decode("gb2312")))
                except UnicodeDecodeError:
                    pass
        self.assertEqual(len(simplified), 6763)
        self.assertTrue(simplified <= table.keys())
        self.assertTrue(all(any(table[code]) for code in simplified))
        for traditional, simplified_char in zip("設備聽說讀寫網絡確認臺灣", "设备听说读写网络确认台湾"):
            if traditional != simplified_char:
                self.assertNotEqual(table[ord(traditional)], table[ord(simplified_char)])
        # Stable landmarks guard against swapped bytes, flipped rows,
        # row padding mistakes, or a shifted LVGL glyph mapping.
        self.assertEqual(table[ord("，")].hex(),
                         "00000000000000000000000000000000000000000e000e0006000e000c000000")
        self.assertEqual(table[ord("中")].hex(),
                         "01000100010001003ff8210821082108210821083ff821080100010001000100")
        # This source bitmap was 17 pixels tall; keep its final strokes.
        self.assertEqual(table[ord("灣")][30:], bytes.fromhex("603c"))

    def test_generator_is_reproducible(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "generated.inc"
            subprocess.run([sys.executable, str(GENERATOR), "--output", str(out)], check=True)
            self.assertEqual(out.read_bytes(), OUT.read_bytes())


if __name__ == "__main__":
    unittest.main()
