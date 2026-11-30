#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Package contract tests for the optional, target-ABI Bluetooth tap."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
WIFI = ROOT / "packages" / "wifi"
BUILDER = ROOT / "tools" / "bttap" / "build_target.py"


class BtTapPackageTests(unittest.TestCase):
    def test_wifi_build_includes_diagnostics_but_does_not_arm_them(self):
        build = (WIFI / "scripts" / "build_payload.sh").read_text()
        stage = (WIFI / "scripts" / "run_stuff.sh").read_text()
        self.assertIn("target-bt-owner", build)
        self.assertIn("tools/bttap/build_target.py", build)
        self.assertIn('"$OUT/payload/bin/libbttap.so"', build)
        self.assertIn('_bttap_src="$PAYLOAD/bin/libbttap.so"', stage)
        start = stage.index('if [ -f "$STICK_ROOT/bt_tap_run" ]; then')
        consume = stage.index('rm -f "$STICK_ROOT/bt_tap_run"', start)
        stop = stage.index('kill -TERM "$_btpid"', start)
        self.assertLess(consume, stop)  # an armed capture cannot retrigger on every plug
        self.assertIn("no bt_tap_run marker", stage.lower())
        self.assertNotIn('touch "$STICK_ROOT/bt_tap_run"', build)

    def test_target_glibc_builder_when_rootfs_is_available(self):
        rootfs = ROOT / "work" / "rootfs"
        libc = rootfs / "lib" / "libc-2.25.so"
        libdl = rootfs / "lib" / "libdl-2.25.so"
        if not (libc.is_file() and libdl.is_file()):
            self.skipTest("decrypted target rootfs glibc 2.25 is not staged")
        with tempfile.TemporaryDirectory(prefix="bttap-test-") as tmp:
            output = Path(tmp) / "libbttap.so"
            subprocess.run([sys.executable, str(BUILDER), "--rootfs", str(rootfs),
                            "--out", str(output)], check=True, timeout=60)
            self.assertTrue(output.is_file())
            self.assertTrue(output.stat().st_mode & 0o111)
            dynamic = subprocess.run(["readelf", "-d", str(output)], check=True,
                                     text=True, stdout=subprocess.PIPE).stdout
            self.assertIn("libc.so.6", dynamic)
            self.assertIn("libdl.so.2", dynamic)
            self.assertNotIn("RPATH", dynamic)
            versions = subprocess.run(["readelf", "--version-info", str(output)],
                                      check=True, text=True,
                                      stdout=subprocess.PIPE).stdout
            self.assertNotIn("GLIBC_2.26", versions)
            self.assertNotIn("GLIBC_2.34", versions)


if __name__ == "__main__":
    unittest.main()
