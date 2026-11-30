#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""End-to-end host run of the cand USB installer against a fake rootfs.

The stage script writes to /app and /etc on the car, so reading it proves
nothing.  packages/common/install_io.sh already supports a fake root
(INSTALL_IO_ROOT / INSTALL_IO_MOUNTS + a stub mount), the same seam
packages/common/test_install_io.py uses; this test drives the real
run_stuff.sh and run_stuff_restore.sh through it:

  1. build the payload (real build script, real musl binary);
  2. install into the fake root, with stubs for systemctl/curl/mount;
  3. assert: result = OK, daemon + service + page + tile + shared components
     landed, and the Advanced file gained the two blocks and still balances;
  4. restore, and assert the Advanced file is byte-identical and the files are
     gone (a dangling CanPage reference would break the home screen).

Run:  python3 -m unittest packages/cand/tests/test_installer.py
"""
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PKG = ROOT / "packages" / "cand"
BUILD = PKG / "scripts" / "build_payload.sh"
FIXTURE = PKG / "tests" / "fixtures" / "advanced_min.qml"

STUB = "#!/bin/sh\nexit 0\n"


def brace_delta(text: str) -> int:
    stripped = re.sub(r'"[^"]*"', "", re.sub(r"//.*$", "", text, flags=re.M))
    return stripped.count("{") - stripped.count("}")


class Installer(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (ROOT / "work" / "x86_64-linux-musl-cross" / "bin" / "musl-gcc").exists():
            raise unittest.SkipTest("musl cross toolchain missing")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.top = Path(cls.tmp.name)
        cls.usb = cls.top / "usb"
        r = subprocess.run(["sh", str(BUILD), str(cls.usb)],
                           capture_output=True, text=True)
        if r.returncode:
            raise AssertionError("payload build failed: " + r.stdout + r.stderr)

        cls.bin = cls.top / "bin"
        cls.bin.mkdir()
        for name in ("mount", "systemctl", "curl", "getfattr", "setfattr"):
            path = cls.bin / name
            path.write_text(STUB)
            path.chmod(0o755)

        cls.root = cls.top / "root"
        qml = cls.root / "app/share/AppHomeScreen/qml_eco3.0"
        (qml / "HomeScreen").mkdir(parents=True)
        (qml / "component/common").mkdir(parents=True)
        (cls.root / "etc/systemd/system").mkdir(parents=True)
        cls.adv = qml / "HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
        cls.adv.write_text(FIXTURE.read_text())
        cls.original = cls.adv.read_bytes()

        cls.mounts = cls.top / "mounts"
        cls.mounts.write_text("device %s ext4 rw,noatime 0 0\n" % cls.root)

        cls.rw = cls.top / "rw"
        cls.env = dict(
            os.environ,
            PATH="%s:%s" % (cls.bin, os.environ.get("PATH", "/usr/bin:/bin")),
            CAND_PATH="%s:/usr/bin:/bin:/usr/sbin:/sbin" % cls.bin,
            USB_DIR=str(cls.usb),
            CAND_RW_DIR=str(cls.rw),
            CAND_SERVICE=str(cls.root / "etc/systemd/system/cand.service"),
            CAND_QML_ROOT=str(cls.root / "app/share/AppHomeScreen"),
            INSTALL_IO_ROOT=str(cls.root),
            INSTALL_IO_MOUNTS=str(cls.mounts),
        )

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        # Each test starts from the stock home screen.  The stage is idempotent for
        # the daemon and the unit file but NOT for the QML injection: a shared
        # fixture made the second test see "qml=already" and no restart to do.
        self.adv.write_bytes(self.original)

    def stage(self, script):
        return subprocess.run(["sh", str(self.usb / script)],
                              capture_output=True, text=True, env=self.env)

    def test_deferred_ui_restart(self):
        """SCOURGE_DEFER_UI_RESTART=1 must hand the restart to the combo master.

        The stage runs under set -u, so the plain risk here is a variable that
        only exists in the non-deferred branch: the combo run would then die with
        status=missing instead of installing.  Both branches have to work.
        """
        env = dict(self.env, SCOURGE_DEFER_UI_RESTART="1")
        r = subprocess.run(["sh", str(self.usb / "run_stuff.sh")],
                           capture_output=True, text=True, env=env)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        result = (self.usb / "run_stuff_result.txt").read_text()
        self.assertIn("status=OK", result)
        self.assertIn("ui_restart=deferred", result)

    def test_install_then_restore(self):
        r = self.stage("run_stuff.sh")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

        result = (self.usb / "run_stuff_result.txt").read_text()
        self.assertIn("CAND_PAYLOAD", result)
        self.assertIn("status=OK", result)
        self.assertRegex(result, r"qml=pages=\d+ slot=\d+")
        # Standalone run: this stage owns the UI restart (the injected page only
        # appears after AppHomeScreen reloads).  A combo run defers it to the
        # master instead - see test_deferred_ui_restart.
        self.assertIn("ui_restart=ok", result)
        self.assertIn("http=running", result)   # stubbed curl answered

        # daemon + unit
        self.assertTrue((self.rw / "cand").exists())
        self.assertTrue(self.env["CAND_SERVICE"] and
                        Path(self.env["CAND_SERVICE"]).exists())
        # page + tile + the shared component set
        qml = self.root / "app/share/AppHomeScreen/qml_eco3.0"
        for rel in ("HomeScreen/CanPage.qml", "component/CanTile.qml",
                    "component/SCanModel.qml", "component/SButton.qml",
                    "component/SLabel.qml", "component/STheme.qml",
                    "component/SCard.qml", "component/SStatusLine.qml"):
            self.assertTrue((qml / rel).exists(), rel)
        # the live file gained both blocks and still balances
        text = self.adv.read_text()
        self.assertIn("CAND_TILE_260128", text)
        self.assertIn("CAND_PAGE_260128", text)
        self.assertEqual(text.count("CanTile {"), 2)     # menuPage + menuPage2
        self.assertIn("canPage.open()", text)
        self.assertEqual(brace_delta(text), brace_delta(FIXTURE.read_text()))

        # re-running is idempotent: no second page block
        r = self.stage("run_stuff.sh")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.adv.read_text().count("CanPage {"), 1)
        self.assertIn("qml=already", (self.usb / "run_stuff_result.txt").read_text())

        # --- restore ---
        r = self.stage("run_stuff_restore.sh")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.adv.read_bytes(), self.original,
                         "restore left the Advanced file changed")
        self.assertFalse((qml / "HomeScreen/CanPage.qml").exists())
        self.assertFalse((qml / "component/CanTile.qml").exists())
        self.assertFalse(Path(self.env["CAND_SERVICE"]).exists())
        restore = (self.usb / "restore_result.txt").read_text()
        self.assertIn("qml=reverted", restore)


if __name__ == "__main__":
    sys.exit(unittest.main())
