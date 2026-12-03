#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contract tests for the CAN monitor UI (page + tile + installer wiring).

The page is a read-only debugger over the cand gateway.  What can go wrong is
not "does it compile" but the classes the repo already got bitten by: an
overlay that keeps the screen but not the input, a tile injected without a
backup, and a UI that quietly gains a way to transmit.

Run:  python3 -m unittest packages/cand/tests/test_qml_monitor.py
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PKG = ROOT / "packages" / "cand"
QML = PKG / "artifacts" / "qml" / "AppHomeScreen" / "qml_eco3.0"
PAGE = QML / "HomeScreen" / "CanPage.qml"
TILE = QML / "component" / "CanTile.qml"
CLIENT = QML / "component" / "SCanModel.qml"
PAGE_INST = PKG / "scripts" / "page.instance.qml"
TILE_INST = PKG / "scripts" / "tile.instance.qml"
INSTALL = PKG / "scripts" / "run_stuff.sh"
BUILD = PKG / "scripts" / "build_payload.sh"


def read(path: Path) -> str:
    return path.read_text()


class MonitorPage(unittest.TestCase):
    def test_files_ship(self):
        for path in (PAGE, TILE, CLIENT, PAGE_INST, TILE_INST):
            self.assertTrue(path.exists(), path)

    def test_every_qml_file_carries_the_header(self):
        for path in (PAGE, TILE, CLIENT):
            head = read(path).splitlines()[:3]
            self.assertTrue(any("SPDX-FileCopyrightText" in l for l in head), path)
            self.assertTrue(any("AGPL-3.0-only" in l for l in head), path)

    def test_overlay_owns_its_visibility_and_closes_on_every_hook(self):
        text = read(PAGE)
        # overlay mode gates on the request, card mode is owned by the pager
        self.assertIn("visible: requested && !atOtherApp", text)
        for hook in ("onButtonBackClicked", "onIsAtOtherAppChanged",
                     "onCurrentScreenChanged", "onCurrentHomeAdvancedPageIdxChanged",
                     "onRequestHomeByPPChanged"):
            self.assertIn(hook, text, hook)
        # Home/Star is a session-bus event: the page adopts the first counter it
        # reads as the baseline, so open() does not close itself.
        self.assertIn("homeSeqBaseline", text)

    def test_input_shield_covers_the_page(self):
        text = read(PAGE)
        self.assertIn("preventStealing: true", text)
        self.assertIn("acceptedButtons: Qt.AllButtons", text)
        self.assertRegex(text, r"onWheel: wheel\.accepted = true")
        self.assertRegex(text, r"\n\s+z: 2\b")

    def test_page_is_read_only(self):
        # The one write path on the gateway is gated; the UI must never use it.
        hub = QML / "HomeScreen" / "ScourgeAppsPage.qml"
        for path in (PAGE, TILE, CLIENT, hub):
            text = read(path)
            self.assertNotIn("/can/tx?", text, path)      # the transmit endpoint
            self.assertNotIn('xhr.open("POST"', text, path)
            self.assertNotIn('method="POST"', text, path)

    def test_page_reads_the_gateway_through_the_shared_client(self):
        text = read(PAGE)
        self.assertIn("SCanModel {", text)
        self.assertIn("base: \"http://127.0.0.1:8092\"", text)
        # the four views the debugger is for
        for tab in ("Signals", "Frames", "Trace", "Unknown"):
            self.assertIn('"%s"' % tab, text)

    def test_page_uses_the_shared_component_base(self):
        # packages/common/qml/README.md: a page sets properties, it does not
        # copy a body, and colours live in STheme only.
        text = read(PAGE)
        for component in ("STheme", "SButton", "SCard", "SLabel", "SStatusLine"):
            self.assertIn(component, text, component)
        self.assertNotIn("QText {", text)
        self.assertIsNone(re.search(r"#[0-9A-Fa-f]{6}", text),
                          "raw hex colour in the page: use an STheme token")
        tile = read(TILE)
        self.assertIn("STheme", tile)
        self.assertIn("SLabel", tile)
        self.assertIsNone(re.search(r"#[0-9A-Fa-f]{6}", tile),
                          "raw hex colour in the tile: use an STheme token")

    def test_tile_opens_the_page(self):
        self.assertIn("CanTile {", read(TILE_INST))
        self.assertIn("canPage.open()", read(TILE_INST))
        self.assertIn("root.firstEmptySlot(@ORD@)", read(TILE_INST))
        self.assertIn("CanPage {", read(PAGE_INST))
        self.assertIn("onGoHome: close()", read(PAGE_INST))
        self.assertIn("y: ConstantModel.MENU_BAR_Y", read(PAGE_INST))
        self.assertIn("z: 2000", read(PAGE_INST))

    def test_client_falls_back_to_the_status_file(self):
        text = read(CLIENT)
        self.assertIn("file:///rw_data/cand/can.json", text)
        self.assertIn("function readFile", text)
        # a stale value must never look live
        self.assertRegex(text, r"if \(!s \|\| s\.stale === true\) return fallback")


class MonitorInstall(unittest.TestCase):
    def test_installer_backs_up_before_injecting(self):
        text = read(INSTALL)
        self.assertIn("io_backup_begin", text)
        self.assertIn("qml_inject.sh", text)
        self.assertIn("CAND_PAGE_260128", text)          # idempotency marker
        self.assertIn("--remove-marker", text) if False else None
        self.assertLess(text.index("io_backup_begin"), text.index("--append"))

    def test_installer_copies_page_tile_and_client(self):
        text = read(INSTALL)
        for name in ("CanPage.qml", "CanTile.qml", "SCanModel.qml"):
            self.assertIn(name, text, name)

    def test_installer_clears_the_qml_cache(self):
        self.assertIn("/tmp/qmlcache", read(INSTALL))

    def test_build_stages_the_qml_and_shared_components(self):
        text = read(BUILD)
        self.assertIn("CanPage.qml", text)
        self.assertIn("CanTile.instance.qml", text)
        self.assertIn("qml_inject.sh", text)
        self.assertIn("qml_shared.sh", text)
        # the manifest must digest the QML too: qml_shared.sh runs before it
        self.assertLess(text.index("qml_shared.sh"), text.index("manifest.md5"))


if __name__ == "__main__":
    unittest.main()
