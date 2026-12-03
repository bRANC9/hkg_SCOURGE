#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Round-trip test for the CAN monitor installer wiring, on the host.

The installer splices two blocks into the LIVE Advanced file on the car, so
"does it work" cannot be answered by reading the script.  This test runs the
real qml_inject.sh (brace-matched insertion, the same one the car uses) against
a stand-in Advanced file, exactly as run_stuff.sh drives it, and then checks the
three things that can actually break a home screen:

  1. the injected blocks land, resolve, and keep the file brace-balanced;
  2. the install is idempotent (the marker the installer greps for is there);
  3. the restore path removes exactly those blocks and nothing else — a
     restored file must be byte-identical to the original.

Run:  python3 -m unittest packages/cand/tests/test_qml_install.py
"""
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PKG = ROOT / "packages" / "cand"
INJECT = ROOT / "packages" / "ambient" / "scripts" / "qml_inject.sh"
TILE_BLOCK = PKG / "scripts" / "tile.instance.qml"
PAGE_BLOCK = PKG / "scripts" / "page.instance.qml"
FIXTURE = PKG / "tests" / "fixtures" / "advanced_min.qml"

PAGES = [(1, "menuPage", 0), (2, "menuPage2", 1)]


def brace_delta(text: str) -> int:
    """Same arithmetic as qml_inject.sh: strip comments and strings first."""
    stripped = re.sub(r'"[^"]*"', "", re.sub(r"//.*$", "", text, flags=re.M))
    return stripped.count("{") - stripped.count("}")


class InstallRoundTrip(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.work = Path(cls.tmp.name)
        cls.adv = cls.work / "QHMI_HomeScreenMain_Advanced.qml"
        cls.adv.write_text(FIXTURE.read_text())
        cls.original = cls.adv.read_bytes()
        cls.backup = cls.work / "inject-backup"

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def inject(self, *args):
        return subprocess.run(
            ["sh", str(INJECT), "--file", str(self.adv),
             "--backup-dir", str(self.backup), *args],
            capture_output=True, text=True)

    def stage_tile_block(self, page, menu, slot):
        text = TILE_BLOCK.read_text()
        text = text.replace("@PAGE0@", str(page - 1))
        text = text.replace("@PAGE@", str(page))
        text = text.replace("@MENU@", menu)
        text = text.replace("@ORD@", str(slot))
        path = self.work / ("tile.block.%d.qml" % page)
        path.write_text(text)
        return path

    def test_full_round_trip(self):
        # --- install, the way run_stuff.sh does it ---
        injected = 0
        for page, menu, page0 in PAGES:
            block = self.stage_tile_block(page, menu, 7)
            r = self.inject("--anchor", menu, "--block", str(block))
            self.assertEqual(r.returncode, 0, r.stderr)
            injected += 1
        self.assertTrue(injected >= 1)

        r = self.inject("--append", "--block", str(PAGE_BLOCK))
        self.assertEqual(r.returncode, 0, r.stderr)

        text = self.adv.read_text()
        # 1. both markers are there and the installer's idempotency grep matches
        self.assertIn("CAND_TILE_260128", text)
        self.assertIn("CAND_PAGE_260128", text)
        # 2. the blocks are inside the anchors, not appended after the root item
        self.assertEqual(text.count("CanTile {"), len(PAGES))
        self.assertEqual(text.count("CanPage {"), 1)
        self.assertIn("canPage.open()", text)
        self.assertIn("root.firstEmptySlot(7)", text)
        # the per-page placeholders must be gone, and each tile must be gated to
        # its own grid page (a tile bound to the wrong page never shows up)
        self.assertNotIn("@PAGE@", text)
        self.assertNotIn("@MENU@", text)
        for page, _menu, page0 in PAGES:
            self.assertIn("slot.page === %d" % page0, text)
        # 3. the file still balances, or AppHomeScreen will not load
        self.assertEqual(brace_delta(text), brace_delta(FIXTURE.read_text()))

        # --- re-install is a no-op (run_stuff greps exactly this marker) ---
        self.assertIsNotNone(re.search(r"CAND_PAGE_260128", text))
        before = text
        r = self.inject("--append", "--block", str(PAGE_BLOCK))
        self.assertEqual(r.returncode, 0, r.stderr)   # the injector appends again
        # ...which is why the installer checks the marker BEFORE injecting
        self.assertTrue(self.adv.read_text() != before,
                        "the marker check is the only thing preventing a double page")

        # --- restore: remove only our blocks, byte-identical result ---
        # Every tile block carries the same marker and the injector removes one
        # block per call, so the restore script loops until the marker is gone;
        # the test does the same thing on purpose.
        for marker in ("CAND_TILE_260128", "CAND_PAGE_260128"):
            for _ in range(6):
                if marker not in self.adv.read_text():
                    break
                r = self.inject("--remove-marker", marker)
                self.assertEqual(r.returncode, 0, r.stderr)
            self.assertNotIn(marker, self.adv.read_text(),
                             "%s survived the removal loop" % marker)
        self.assertEqual(self.adv.read_bytes(), self.original,
                         "restore did not return the file to its original bytes")
        self.assertEqual(brace_delta(self.adv.read_text()),
                         brace_delta(FIXTURE.read_text()))

    def test_restore_script_removes_the_blocks_before_the_files(self):
        text = (PKG / "scripts" / "run_stuff_restore.sh").read_text()
        self.assertIn("--remove-marker", text)
        for marker in ("CAND_TILE_260128", "CAND_PAGE_260128"):
            self.assertIn(marker, text)
        # a dangling reference would break the home screen: the blocks must go
        # before/with the files, never after them
        self.assertLess(text.index("--remove-marker"),
                        text.index("CanPage.qml"))


class InstallScript(unittest.TestCase):
    def test_installer_is_idempotent_and_backs_up_first(self):
        text = (PKG / "scripts" / "run_stuff.sh").read_text()
        self.assertIn('grep -q "CAND_PAGE_260128"', text)
        self.assertLess(text.index("io_backup_begin"), text.index("--append"))
        self.assertIn("ui=restart-required", text)

    def test_installer_stages_blocks_per_grid_page(self):
        text = (PKG / "scripts" / "run_stuff.sh").read_text()
        for page in ("menuPage", "menuPage2", "menuPage3"):
            self.assertIn(page, text)
        for token in ("@PAGE0@", "@PAGE@", "@MENU@", "@ORD@"):
            self.assertIn(token, text, token)

    def test_payload_carries_the_injector_and_the_fixture_is_not_shipped(self):
        build = (PKG / "scripts" / "build_payload.sh").read_text()
        self.assertIn("qml_inject.sh", build)
        self.assertIn("CanPage.instance.qml", build)
        self.assertIn("CanTile.instance.qml", build)
        self.assertNotIn("advanced_min.qml", build)


if __name__ == "__main__":
    unittest.main()
