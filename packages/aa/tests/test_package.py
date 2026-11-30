#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Package-level checks for the dormant AA bootstrap payload."""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[1]
BUILD = ROOT / "scripts" / "build_payload.sh"
RUN = ROOT / "scripts" / "run_stuff.sh"
RESTORE = ROOT / "scripts" / "run_stuff_restore.sh"
COMPOSE = ROOT.parent / "compose.sh"


class PackageTests(unittest.TestCase):
    def test_compose_exposes_aa(self) -> None:
        text = COMPOSE.read_text()
        self.assertIn("battery wifi aa tweaks", text)
        self.assertIn("aa      — dormant Android Auto Bluetooth bootstrap", text)
        self.assertIn("battery|wifi|aa|tweaks", text)
        self.assertIn('stage_pkg "$pkg"', text)

    def test_payload_scripts_have_spdx_and_syntax(self) -> None:
        for path in (BUILD, RUN, RESTORE):
            text = path.read_text()
            self.assertIn("SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors", text)
            self.assertIn("SPDX-License-Identifier: AGPL-3.0-only", text)
            subprocess.run(["sh", "-n", str(path)], check=True)

    def test_build_uses_target_abi_builder(self) -> None:
        text = BUILD.read_text()
        self.assertIn("tools/aa/build_target.py", text)
        self.assertIn("--rootfs", text)
        self.assertIn("libaa_bootstrap.so", text)
        self.assertNotIn("target-aa_daemon", text)

    def test_installer_is_dormant(self) -> None:
        text = RUN.read_text()
        self.assertIn("/rw_data/aa/bt/libaa_bootstrap.so", text)
        self.assertIn("AA_BOOTSTRAP_RUN=1", text)
        self.assertIn("ACTIVATION.txt", text)
        self.assertNotIn("systemctl restart", text)
        self.assertNotIn("exec /app/bin/vbtd", text)

    def test_payload_build_install_restore(self) -> None:
        rootfs = REPO / "work" / "rootfs"
        if not (rootfs / "lib" / "libc-2.25.so").is_file():
            self.skipTest("target rootfs is not available")
        with tempfile.TemporaryDirectory(prefix="aa-package-") as temp:
            tempdir = Path(temp)
            usb = tempdir / "usb"
            subprocess.run(["sh", str(BUILD), str(usb)], check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            # A compose rebuild calls the same script again; it must replace the
            # previous tree, not refuse it.
            subprocess.run(["sh", str(BUILD), str(usb)], check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            lib = usb / "payload" / "bin" / "libaa_bootstrap.so"
            self.assertTrue(lib.is_file())
            subprocess.run(["md5sum", "-c", "manifest.md5"], cwd=usb,
                           check=True, stdout=subprocess.PIPE, text=True)

            rw = tempdir / "rw"
            env = dict(os.environ, USB_DIR=str(usb), AA_RW_DIR=str(rw))
            subprocess.run(["sh", str(usb / "run_stuff.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            installed = rw / "bt" / "libaa_bootstrap.so"
            self.assertTrue(installed.is_file())
            self.assertEqual(installed.read_bytes(), lib.read_bytes())
            activation = (rw / "ACTIVATION.txt").read_text()
            self.assertIn("AA_BOOTSTRAP_RUN=1", activation)
            self.assertIn("parked", activation.lower())
            result = (usb / "run_stuff_result.txt").read_text()
            self.assertIn("status=OK", result)
            self.assertIn("armed=no", result)

            subprocess.run(["sh", str(usb / "run_stuff_restore.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertFalse(installed.exists())
            self.assertIn("status=OK", (usb / "run_stuff_result.txt").read_text())

    def test_build_target_verifies_target_glibc(self) -> None:
        text = (REPO / "tools" / "aa" / "build_target.py").read_text()
        self.assertIn("MAX_GLIBC = (2, 25, 999)", text)
        self.assertIn("libaa_bootstrap.so", text)
        self.assertIn("GLIBC_PRIVATE", text)
        self.assertIn("RPATH", text)


if __name__ == "__main__":
    unittest.main(verbosity=2)
