#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Structural checks for the Ambience QML.

The car's own Qt 5.4 qmllint is the real gate (docs/07) and is not available
on a host, so these are the cheap invariants that catch the two bugs the
overlay checklist exists for: geometry/foreground ownership, the input shield,
and the session-bus Home/Star close path.
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
QML = ROOT / "artifacts/qml/AppHomeScreen/qml_eco3.0"
PAGE = QML / "HomeScreen/AmbientPage.qml"
TILE = QML / "component/AmbientTile.qml"
SLIDER = QML / "component/AmbientSlider.qml"


def text(path: Path) -> str:
    return path.read_text(encoding="utf-8")


class OverlayContractTests(unittest.TestCase):
    def setUp(self):
        self.page = text(PAGE)

    def test_spdx_header(self):
        for path in (PAGE, TILE, SLIDER):
            body = text(path)
            self.assertIn("SPDX-FileCopyrightText: 2026 The SCOURGE Project", body)
            self.assertIn("SPDX-License-Identifier: AGPL-3.0-only", body)

    def test_qml_ids_are_unique(self):
        ids = re.findall(r"^\s*id:\s*([A-Za-z_]\w*)", self.page, re.MULTILINE)
        duplicates = sorted({name for name in ids if ids.count(name) > 1})
        self.assertEqual(duplicates, [])
    def test_launcher_slot_contract(self):
        # The luce page is a fixed 1920x720 design; the SCOURGE wrapper scales
        # it into the launcher slot (MENU_BAR_Y..bottom) and exposes the
        # launcher contract (open/goHome/launcherManaged).
        self.assertIn("signal goHome()", self.page)
        self.assertIn("function open()", self.page)
        self.assertIn("property bool launcherManaged", self.page)
        self.assertIn("scale: root.height > 0 ? root.height / 720 : 1", self.page)
        self.assertIn("width: 1920", self.page)
        self.assertIn("height: 720", self.page)

    def test_close_wiring(self):
        # The wrapped page closes through the launcher contract: its own
        # closeRequested signal is wired to goHome, which the launcher
        # Loader uses to unload the page.
        self.assertIn("signal closeRequested()", self.page)
        self.assertIn("onCloseRequested: root.goHome()", self.page)


    def test_input_areas(self):
        self.assertIn("MouseArea", self.page)
        self.assertIn("onClicked:", self.page)

    def test_luced_api(self):
        self.assertIn('apiBase: "http://127.0.0.1:8790"', self.page)
        self.assertIn('apiBase + "/status"', self.page)
        self.assertIn('"/mode?set="', self.page)
        self.assertIn('"/sim?speed=60"', self.page)
        self.assertIn("cabin_bg.png", self.page)
        self.assertIn("cabin_mask_upper.png", self.page)
        self.assertIn("cabin_mask_lower.png", self.page)

    def test_day_night_palette(self):
        # The luce page carries its own day/night palette driven by the vendor
        # AppHomeModel day-light suffix, like the stock USM light page.
        self.assertIn("dayLightSuffix", self.page)
        self.assertIn("#GUI_DAY", self.page)
        self.assertIn("#F2F3F5", self.page)
        self.assertIn("#0A0B0D", self.page)

    def test_tile_shape(self):
        tile = text(TILE)
        self.assertIn("signal clicked()", tile)
        self.assertIn("EVT_HOME_SOUND_BEEP_PLAY", tile)
        self.assertIn("ambient_icon_n.png", tile)
        self.assertIn("width: 306", tile)
        self.assertIn("height: 249", tile)

    def test_slider_contract(self):
        slider = text(SLIDER)
        self.assertIn("signal committed(real v)", slider)
        self.assertIn("signal moved(real v)", slider)

    def test_braces_balanced(self):
        for path in (PAGE, TILE, SLIDER):
            body = text(path)
            self.assertEqual(body.count("{"), body.count("}"), path.name)
            self.assertEqual(body.count("("), body.count(")"), path.name)


class InjectionSnippetTests(unittest.TestCase):
    def test_tile_instance_uses_the_allocator_and_marker(self):
        snippet = text(ROOT / "scripts/tile.instance.qml")
        self.assertIn("AMBIENT_PAYLOAD_260128", snippet)
        self.assertIn("AMBIENT_TILE_V2", snippet)
        # One instance per grid page, placed by the same allocator the battery/wifi
        # tiles use; the installer rewrites the page, menu id and ordinal.
        self.assertIn("root.firstEmptySlot(@ORD@)", snippet)
        self.assertIn("slot.page === @PAGE0@", snippet)
        self.assertIn("id: ambientTile@PAGE@", snippet)
        self.assertNotIn("menuList", snippet)
        self.assertNotIn("firstEmptyIndex", snippet)
        self.assertIn("onClicked: ambientPage.open()", snippet)

    def test_page_instance_geometry(self):
        snippet = text(ROOT / "scripts/page.instance.qml")
        self.assertIn("AMBIENT_PAYLOAD_260128", snippet)
        self.assertIn("y: ConstantModel.MENU_BAR_Y", snippet)
        self.assertIn("z: 2000", snippet)
        self.assertIn("onGoHome: close()", snippet)

    def test_snippets_carry_no_imports(self):
        for name in ("tile.instance.qml", "page.instance.qml"):
            body = text(ROOT / "scripts" / name)
            self.assertNotIn("\nimport ", body, name)


if __name__ == "__main__":
    unittest.main(verbosity=2)
