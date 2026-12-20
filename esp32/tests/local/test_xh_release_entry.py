"""Check the public board wrapper and the embedded guide without hardware."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "tools/board.sh"
STACK = [
    "sdkconfig.defaults", "devices/sdkconfig.xh-s3e-voice",
    "devices/sdkconfig.muse-wakeword", "devices/sdkconfig.xh-s3e-wakecall",
    "devices/sdkconfig.xh-s3e-button-barge",
]

class ReleaseEntryTests(unittest.TestCase):
    def test_build_uses_full_v11_profile_without_default_credentials(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp)
            stub = p / "idf.py"
            stub.write_text('#!/bin/sh\nprintf "%s\\n" "$@"\n')
            stub.chmod(0o700)
            config = p / ".config/muse-gadgets"
            config.mkdir(parents=True)
            (config / "sdkconfig.sdk_token").write_text('CONFIG_GADGET_SDK_TOKEN="dummy-for-test"\n')
            env = dict(os.environ, HOME=tmp, PATH=f"{tmp}:{os.environ['PATH']}")
            env.pop("MUSE_SDK_TOKEN_FRAGMENT", None)
            result = subprocess.run(["bash", BOARD, "xh-s3e-ai"], env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            args = result.stdout.splitlines()
            self.assertIn("-DIDF_TARGET=esp32s3", args)
            self.assertIn("-DSDKCONFIG_DEFAULTS=" + ";".join(STACK), args)
            self.assertEqual(args[-1], "build")

    def test_no_implicit_full_flash(self):
        result = subprocess.run(["bash", BOARD, "xh-s3e-ai", "flash", "/dev/test"],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn("XH-S3E-V11.md", result.stderr)

    def test_cmake_embeds_board_guide(self):
        guide_path = next((line.split('"')[1]
                           for line in (ROOT / STACK[-1]).read_text().splitlines()
                           if line.startswith("CONFIG_MUSE_DEVICE_GUIDE=")), "")
        self.assertEqual(guide_path, "devices/guides/xh-s3e-ai.md")
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "guide.md"
            subprocess.run(["cmake", f"-DGUIDE_OUT={output}",
                            f"-DCONFIG_MUSE_DEVICE_GUIDE={guide_path}",
                            "-P", ROOT / "cmake/device_guide.cmake"], check=True)
            guide = output.read_text()
            for text in ("XH-S3E-AI", "OLED", "Hey Muse", "BOOT", "0.7", "voice.configure"):
                self.assertIn(text, guide)

if __name__ == "__main__":
    unittest.main()
