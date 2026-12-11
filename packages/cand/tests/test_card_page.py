#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Host tests for card_page.sh — the installer's page-capacity patch.

The Advanced home has three grid pages and no fourth appears by itself, so a
custom tile can have no cell at all.  The installer therefore gives the CAN
monitor its own CAROUSEL page (mode B), which needs no grid cell.  That patch
rewrites existing lines in the live home file, so it gets the same treatment as
the injection: all-or-nothing anchors, verification, brace balance, a backup and
a byte-exact revert.

Run:  python3 -m unittest packages/cand/tests/test_card_page.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PKG = ROOT / "packages" / "cand"
PATCHER = PKG / "scripts" / "card_page.sh"
BLOCK = PKG / "scripts" / "card.instance.qml"
FIXTURE = PKG / "tests" / "fixtures" / "advanced_min.qml"


def brace_delta(text: str) -> int:
    stripped = re.sub(r'"[^"]*"', "", re.sub(r"//.*$", "", text, flags=re.M))
    return stripped.count("{") - stripped.count("}")


class CardPage(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.work = Path(self.tmp.name)
        self.adv = self.work / "QHMI_HomeScreenMain_Advanced.qml"
        self.adv.write_text(FIXTURE.read_text())
        self.original = self.adv.read_bytes()
        self.backup = self.work / "backup"

    def tearDown(self):
        self.tmp.cleanup()

    def run_patcher(self, *args):
        return subprocess.run(
            ["sh", str(PATCHER), "--file", str(self.adv),
             "--backup-dir", str(self.backup), *args],
            capture_output=True, text=True)

    def apply(self):
        return self.run_patcher("--block", str(BLOCK))

    def test_patch_adds_registry_pages_and_keeps_the_file_balanced(self):
        r = self.apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        text = self.adv.read_text()
        self.assertIn("CAND_CARD_260128", text)
        self.assertIn("SCOURGE_APPS_CAROUSEL_260128", text)
        self.assertIn("ScourgeAppsRegistry { id: scourgeAppsRegistry }", text)
        self.assertIn("property var scourgeApps: scourgeAppsRegistry.apps", text)
        self.assertIn("property int scourgeHubPageCount", text)
        self.assertIn("function appendScourgePages(pages)", text)
        self.assertIn("id: scourgeAppPage0", text)
        self.assertIn("id: scourgeAppPage7", text)
        self.assertIn("ScourgeAppsPage {", text)
        self.assertIn("property int totalPageCount: totalPagesNormalMode + 1 + scourgeHubPageCount", text)
        self.assertIn("model: totalPagesNormalMode == 0 ? 0 : totalPageCount", text)
        self.assertIn("width: (totalPageCount * 39) + ((totalPageCount - 1) * 9)", text)
        self.assertIn("displayMarginBeginning: homepage.width*totalPageCount", text)
        self.assertIn("currentHomeAdvancedPageIdx <= totalPagesNormalMode + scourgeHubPageCount", text)
        for branch in (
                "return appendScourgePages([pluginPage, listPage1, listPage2, listPage3])",
                "return appendScourgePages([pluginPage, listPage1, listPage2])",
                "return appendScourgePages([pluginPage, listPage1])"):
            self.assertIn(branch, text)
        self.assertNotIn("canCardPage", text)
        self.assertEqual(brace_delta(text), brace_delta(FIXTURE.read_text()))

    def test_old_direct_can_card_migrates_to_native_carousel_pages(self):
        # Construct the previously-installed direct-card version: fixed +1 card,
        # arrays append canCardPage, and the card itself renders CanPage.
        text = FIXTURE.read_text()
        text = text.replace("return [pluginPage, listPage1, listPage2, listPage3]",
                            "return [pluginPage, listPage1, listPage2, listPage3, canCardPage]")
        text = text.replace("return [pluginPage, listPage1, listPage2]",
                            "return [pluginPage, listPage1, listPage2, canCardPage]")
        text = text.replace("return [pluginPage, listPage1]",
                            "return [pluginPage, listPage1, canCardPage]")
        text = text.replace("property int totalPagesNormalMode: 0",
                            "property int totalPagesNormalMode: 0\n    property int totalPageCount: totalPagesNormalMode + 2")
        text = text.replace("model: totalPagesNormalMode == 0 ? 0: totalPagesNormalMode + 1",
                            "model: totalPagesNormalMode == 0 ? 0 : totalPageCount")
        text = text.replace("width: ((totalPagesNormalMode + 1) * 39) + (totalPagesNormalMode * 9)",
                            "width: (totalPageCount * 39) + ((totalPageCount - 1) * 9)")
        text = text.replace("model: (totalPagesNormalMode + 1)", "model: totalPageCount")
        text = text.replace("displayMarginBeginning: homepage.width*(totalPagesNormalMode + 1)",
                            "displayMarginBeginning: homepage.width*totalPageCount")
        text = text.replace("currentHomeAdvancedPageIdx <= totalPagesNormalMode",
                            "currentHomeAdvancedPageIdx <= totalPagesNormalMode + 1")
        text = text.replace("AppHomeModel.currentHomeAdvancedPageIdx = totalPagesNormalMode",
                            "AppHomeModel.currentHomeAdvancedPageIdx = totalPagesNormalMode + 1")
        old_block = (
            "               // CAND_PAYLOAD_260128 CAND_CARD_260128\n"
            "               Component {\n"
            "                   id: canCardPage\n"
            "                   Item {\n"
            "                       width: AppHomeModel.isWideScr ? DEVICE_WIDTH : ConstantModel.SCREEN_WIDTH\n"
            "                       height: DEVICE_HEIGHT\n"
            "                       CanPage {\n"
            "                           anchors.fill: parent\n"
            "                           cardMode: true\n"
            "                           onGoHome: homepage.currentIndex = 0\n"
            "                       }\n"
            "                   }\n"
            "               }\n")
        pos = text.rfind("}\n")
        self.assertGreater(pos, 0)
        text = text[:pos] + old_block + text[pos:]
        self.adv.write_text(text)
        before = self.adv.read_bytes()

        r = self.apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        migrated = self.adv.read_text()
        self.assertIn("SCOURGE_APPS_CAROUSEL_260128", migrated)
        self.assertIn("ScourgeAppsPage {", migrated)
        self.assertIn("property int totalPageCount: totalPagesNormalMode + 1 + scourgeHubPageCount", migrated)
        self.assertIn("return appendScourgePages([pluginPage, listPage1, listPage2, listPage3])", migrated)
        self.assertNotIn("canCardPage", migrated)
        self.assertNotIn("cardMode: true", migrated)
        self.assertEqual(brace_delta(migrated), brace_delta(FIXTURE.read_text()))
        self.assertNotEqual(self.adv.read_bytes(), before)

    def test_a_second_run_is_a_no_op(self):
        self.assertEqual(self.apply().returncode, 0)
        first = self.adv.read_bytes()
        r = self.apply()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("already patched", r.stdout)
        self.assertEqual(self.adv.read_bytes(), first)

    def test_revert_restores_the_exact_bytes(self):
        self.assertEqual(self.apply().returncode, 0)
        r = self.run_patcher("--revert")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(self.adv.read_bytes(), self.original)

    def test_a_missing_anchor_changes_nothing(self):
        # drop one anchor line: the patch must refuse and leave the file alone
        text = FIXTURE.read_text()
        broken = text.replace(
            "model: totalPagesNormalMode == 0 ? 0: totalPagesNormalMode + 1",
            "model: evil")
        self.adv.write_text(broken)
        r = self.apply()
        self.assertEqual(r.returncode, 4, r.stdout + r.stderr)
        self.assertIn("anchor not found", r.stderr)
        self.assertEqual(self.adv.read_text(), broken)
        self.assertFalse((self.backup / self.adv.name).exists(),
                         "a refused patch must not leave a backup behind")

    def test_dry_run_does_not_write(self):
        r = self.run_patcher("--block", str(BLOCK), "--dry-run")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("dry run", r.stdout)
        self.assertEqual(self.adv.read_bytes(), self.original)

    def test_no_python_and_no_awk_are_used(self):
        # the unit has no guaranteed python3 and its vendor awk aborts, so the
        # patcher must be pure shell + sed.  The prose may name them; no code
        # line may run them.
        code = [l for l in PATCHER.read_text().splitlines()
                if l.strip() and not l.lstrip().startswith("#")]
        for line in code:
            self.assertIsNone(re.search(r"\bpython3?\b", line), line)
            self.assertIsNone(re.search(r"\bawk\b", line), line)


class CanPageOverlay(unittest.TestCase):
    def test_the_monitor_remains_a_normal_overlay_opened_by_a_hub_tile(self):
        page = (PKG / "artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/CanPage.qml").read_text()
        self.assertIn("visible: requested && !atOtherApp", page)
        self.assertIn("function open()", page)
        self.assertIn("onButtonBackClicked", page)
        self.assertNotIn("cardMode", page)

    def test_the_card_block_registers_native_carousel_pages(self):
        block = BLOCK.read_text()
        self.assertIn("ScourgeAppsRegistry { id: scourgeAppsRegistry }", block)
        self.assertIn("property var scourgeApps: scourgeAppsRegistry.apps", block)
        self.assertNotIn("onLaunchRequested", block)
        self.assertNotIn("onGoHome", block)
        self.assertIn("property int scourgeHubPageCount", block)
        self.assertIn("property var scourgeAppComponents", block)
        self.assertIn("id: scourgeAppPage0", block)
        self.assertIn("id: scourgeAppPage7", block)
        self.assertIn("onGoBack", block)
        self.assertIn("homepage.currentIndex = homepage.currentIndex - 1", block)
        self.assertIn("ScourgeAppsPage {", block)
        self.assertNotIn("canPage.open()", block)

    def test_launcher_is_one_oem_tile_grid_page(self):
        page = (PKG.parent / "launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ScourgeAppsPage.qml").read_text()
        self.assertIn("property var apps: []", page)
        self.assertIn("property int pageIndex: 0", page)
        self.assertIn("function appsForPage()", page)
        self.assertIn("STile {", page)
        self.assertIn("tileTitle: modelData.title", page)
        self.assertIn("Grid {", page)
        self.assertNotIn("ListView {", page)
        self.assertNotIn("Flickable", page)
        self.assertIn("property var activeApp: null", page)
        self.assertIn("Loader {", page)
        self.assertIn("source: root.activeApp ? root.activeApp.page : \"\"", page)
        self.assertIn('if (typeof item.open === "function") item.open()', page)
        self.assertIn("else item.visible = true", page)
        self.assertIn("onClosed: root.activeApp = null", page)
        self.assertIn("onGoHome: root.activeApp = null", page)
        registry = (PKG.parent / "launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ScourgeAppsRegistry.qml").read_text()
        self.assertIn("readonly property var catalog:", registry)
        self.assertIn("GENERATED (apps_generate)", registry)
        self.assertNotIn('page: "CanPage.qml"', registry)  # catalog is generated at install time
        self.assertIn("component.status === Component.Ready", registry)
        self.assertIn("Qt.resolvedUrl(entry.page)", registry)
        self.assertIn("Q_ThemeImage", (PKG / "artifacts/qml/AppHomeScreen/qml_eco3.0/component/CanTile.qml").read_text())
        self.assertIn("property int tileWidth: 306", page)
        self.assertIn("property int tileHeight: 249", page)
        self.assertIn("x: Math.max(0, (root.width - width) / 2)", page)
        self.assertIn("y: ConstantModel.MENU_BAR_Y + ConstantModel.MENU_BAR_Y / 2", page)
        self.assertIn('objectName: "scourgeLauncherBack"', page)
        self.assertIn("x: 132", page)
        self.assertIn("y: ConstantModel.MENU_BAR_Y - 49", page)
        self.assertIn("height: 74", page)
        self.assertIn("fontSize: 48", page)
        self.assertIn('label: "‹"', page)
        self.assertIn('bg: "transparent"', page)
        self.assertIn("onClicked: root.goBack()", page)
        self.assertIn("onClicked: root.goBack()", page)


    @unittest.skipUnless(shutil.which("qmltestrunner"), "Qt Quick Test unavailable")
    def test_registry_lists_only_loadable_apps(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        work = Path(temp.name)
        qml = PKG / "artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen"
        registry_text = (PKG.parent / "launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ScourgeAppsRegistry.qml").read_text()
        catalog = (
            '    readonly property var catalog: [\n'
            '        {"id": "wifi", "title": "Wi-Fi", "glyph": "WiFi", "page": "WifiPage.qml"},\n'
            '        {"id": "projection", "title": "Phone Projection", "glyph": "AA / CP", "page": "ProjectionPage.qml"},\n'
            '        {"id": "tweaks", "title": "Tweaks", "glyph": "TWK", "page": "TweaksPage.qml"},\n'
            '    ]\n'
        )
        registry_text = registry_text.replace("    readonly property var catalog: [\n    ]", catalog)
        (work / "ScourgeAppsRegistry.qml").write_text(registry_text)
        for name in ("WifiPage.qml", "ProjectionPage.qml"):
            (work / name).write_text('import QtQuick 2.0\nItem { Component.onCompleted: console.error("unexpected creation") }\n')
        (work / "TweaksPage.qml").write_text('import QtQuick 2.0\nNonexistentType { }\n')
        (work / "tst_registry.qml").write_text("""import QtQuick 2.0
import QtTest 1.0
Item {
    ScourgeAppsRegistry { id: registry }
    TestCase {
        name: "ProjectionRegistry"
        when: windowShown
        function test_installedOnly() {
            tryVerify(function() { return registry.apps.length === 2 })
            compare(registry.apps[0].id, "wifi")
            compare(registry.apps[1].id, "projection")
        }
    }
}
""")
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software")
        proc = subprocess.run(["qmltestrunner", "-input", str(work / "tst_registry.qml")],
                              env=env, capture_output=True, text=True, timeout=20)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertNotIn("unexpected creation", proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
