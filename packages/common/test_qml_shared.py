#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contract tests for the shared QML component set.

The set exists because the pages used to hand-roll the same button/card/label and
the copies drifted: two packages shipped DIFFERENT BatteryTile.qml into the same
installed path, so whichever stage installed last decided the tile's behaviour
(2026-11-30).  These tests keep that from happening again:

  * the shared components parse and carry the licence header;
  * every package that ships a page copies the shared set BEFORE it generates its
    manifest, so the copy is covered by the per-package digest;
  * no component filename appears with different content in two packages'
    artifact trees (the collision that started this).

Run:  python3 -m unittest packages.common.test_qml_shared
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHARED = ROOT / "packages" / "common" / "qml" / "component"
HELPER = ROOT / "packages" / "common" / "qml_shared.sh"
PAGE_PACKAGES = ["battery", "wifi", "tweaks", "ambient", "fake-engine", "wifi1b"]


def strip_strings_and_comments(text):
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c in ('"', "'"):
            quote = c
            i += 1
            while i < n:
                if text[i] == "\\":
                    i += 2
                    continue
                if text[i] == quote:
                    i += 1
                    break
                i += 1
            out.append('""')
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


class SharedComponents(unittest.TestCase):
    def test_the_set_exists_with_headers(self):
        files = sorted(SHARED.glob("*.qml"))
        self.assertGreaterEqual(len(files), 4, "shared component set is missing files")
        for f in files:
            text = f.read_text()
            self.assertIn("SPDX-License-Identifier: AGPL-3.0-only", text, f.name)

    def test_components_parse(self):
        for f in sorted(SHARED.glob("*.qml")):
            code = strip_strings_and_comments(f.read_text())
            for opener, closer in (("{", "}"), ("(", ")"), ("[", "]")):
                self.assertEqual(code.count(opener), code.count(closer),
                                 "unbalanced %s%s in %s" % (opener, closer, f.name))

    def test_sbutton_exposes_the_api_the_pages_use(self):
        text = (SHARED / "SButton.qml").read_text()
        for prop in ("property string label", "property bool selected",
                     "property bool buttonEnabled", "signal clicked()",
                     "property int radius", "property int fontSize"):
            self.assertIn(prop, text, "SButton lost %r" % prop)

    def test_every_page_package_stages_the_shared_set_before_its_manifest(self):
        self.assertTrue(HELPER.exists(), "packages/common/qml_shared.sh is missing")
        for pkg in PAGE_PACKAGES:
            script = ROOT / "packages" / pkg / "scripts" / "build_payload.sh"
            if not script.exists():
                continue
            text = script.read_text()
            self.assertIn("qml_shared.sh", text, "%s does not stage the shared set" % pkg)
            shared_at = text.index("qml_shared.sh")
            manifest_at = text.index("manifest.md5")
            self.assertLess(shared_at, manifest_at,
                            "%s stages the shared set AFTER generating the manifest" % pkg)

    def test_no_component_name_ships_two_different_files(self):
        # Menu/home-screen BASES are excluded on purpose: each bundle's copy
        # carries that bundle's tile set (QCustomizedMenuListAllowEmpty.wifi
        # differs between wifi and tweaks because tweaks adds its own tile), and
        # the stages deliberately keep the existing menus on a subset run.  What
        # must never differ is a component the pages import by name.
        BASES = ("QCustomizedMenuListAllowEmpty", "QHMI_HomeScreenMain", "Screen_HomeScreen")
        seen = {}
        for pkg in PAGE_PACKAGES:
            component_dir = (ROOT / "packages" / pkg / "artifacts" / "qml" / "AppHomeScreen"
                             / "qml_eco3.0" / "component")
            if not component_dir.is_dir():
                continue
            for f in sorted(component_dir.glob("*.qml")):
                if f.name.startswith(BASES):
                    continue
                digest = f.read_bytes()
                if f.name in seen and seen[f.name][1] != digest:
                    self.fail("%s differs between %s and %s" % (f.name, seen[f.name][0], pkg))
                seen.setdefault(f.name, (pkg, digest))

    def test_button_wrappers_delegate_to_sbutton(self):
        # The old per-package buttons must stay thin presets, not copies again.
        for pkg, name in (("wifi", "WifiButton.qml"), ("tweaks", "TweaksButton.qml"),
                          ("wifi1b", "Wifi1bButton.qml")):
            f = (ROOT / "packages" / pkg / "artifacts" / "qml" / "AppHomeScreen"
                 / "qml_eco3.0" / "component" / name)
            if not f.exists():
                continue
            text = f.read_text()
            self.assertIn("SButton {", text, "%s no longer delegates to SButton" % name)
            self.assertNotIn("MouseArea", text, "%s re-implements the button body" % name)


class ComponentUsageRatchet(unittest.TestCase):
    """Non-regression counters for the migration itself.

    The migration is incremental, so the useful check is not "no page uses hex"
    but "no page got WORSE": shared-component usage may not drop, inline colour
    literals may not grow.  Improving a page means updating BASELINE here, which
    is a deliberate act and shows up in the diff.
    """

    PAGES = {
        "battery": "BatteryPage.qml",
        "wifi": "WifiPage.qml",
        "ambient": "AmbientPage.qml",
        "tweaks": "TweaksPage.qml",
        "fake-engine": "FakeEnginePage.qml",
    }

    BASELINE = {
        "BatteryPage.qml":   {"SButton": 4, "SLabel": 8, "SStatusLine": 1, "SCard": 1, "hex": 76},
        # The keypad moved into the shared SKeyboard component (its buttons
        # and field labels now count there), and the panels are SCards with
        # STheme tokens instead of inline hex.
        "WifiPage.qml":      {"SButton": 0, "SLabel": 10, "SStatusLine": 2, "SCard": 18, "hex": 8},
        # AmbientPage is now the luce app (GPL upstream QML with its own
        # palette and widgets): it no longer draws SCOURGE buttons.
        "AmbientPage.qml":   {"SButton": 0, "SLabel": 0, "SStatusLine": 0, "SCard": 0, "hex": 53},
        "TweaksPage.qml":    {"SButton": 0, "SLabel": 0, "SStatusLine": 0, "SCard": 0, "hex": 60},
        "FakeEnginePage.qml": {"SButton": 0, "SLabel": 0, "SStatusLine": 0, "SCard": 0, "hex": 13},
    }

    def page_path(self, pkg, name):
        return (ROOT / "packages" / pkg / "artifacts" / "qml" / "AppHomeScreen"
                / "qml_eco3.0" / "HomeScreen" / name)

    def counts(self, text):
        return {
            "SButton": len(re.findall(r"\bSButton \{", text)),
            "SLabel": len(re.findall(r"\bSLabel \{", text)),
            "SStatusLine": len(re.findall(r"\bSStatusLine \{", text)),
            "SCard": len(re.findall(r"\bSCard \{", text)),
            "hex": len(re.findall(r"\"#[0-9A-Fa-f]{6}\"", text)),
        }

    def test_usage_does_not_regress(self):
        for pkg, name in self.PAGES.items():
            path = self.page_path(pkg, name)
            if not path.exists():
                continue
            got = self.counts(path.read_text())
            want = self.BASELINE[name]
            for key in ("SButton", "SLabel", "SStatusLine", "SCard"):
                self.assertGreaterEqual(got[key], want[key],
                                        "%s: %s went from %d to %d" % (name, key, want[key], got[key]))
            self.assertLessEqual(got["hex"], want["hex"],
                                 "%s: inline colour literals grew %d -> %d; use STheme tokens"
                                 % (name, want["hex"], got["hex"]))

    def test_every_component_is_used_somewhere(self):
        # A component nobody uses is dead weight in every payload (SCard was in
        # exactly that state until the charge-door card adopted it).
        all_pages = ""
        for pkg, name in self.PAGES.items():
            path = self.page_path(pkg, name)
            if path.exists():
                all_pages += path.read_text()
        for comp in ("SButton", "SLabel", "SStatusLine", "SCard", "STheme", "SKeyboard"):
            self.assertIn(comp, all_pages, "%s is shipped but unused" % comp)


class ComponentApi(unittest.TestCase):
    """The public surface of each component is a contract: a page sets these."""

    REQUIRED = {
        "SButton.qml": ["label", "selected", "buttonEnabled", "radius", "fontSize",
                        "bg", "bgSelected", "bgPressed", "borderColor",
                        "borderSelected", "borderWidth", "textColor",
                        "disabledOpacity", "elideText", "labelInset",
                        "beepOnClick", "pressActive"],
        "SCard.qml": ["radius", "bg", "borderColor", "borderWidth", "padding"],
        "SLabel.qml": ["fontSize", "textColor", "elideText"],
    }

    def test_public_properties_exist(self):
        for name, props in self.REQUIRED.items():
            text = (SHARED / name).read_text()
            for prop in props:
                self.assertRegex(text, r"property\s+\w+\s+%s\b" % re.escape(prop),
                                 "%s lost the %r property" % (name, prop))

    def test_selectable_components_signal_clicked(self):
        # The button emits clicked() from onReleased, not onClicked: the
        # styleguide interaction cancels a slide-off press, so the MouseArea has
        # to own the release (and the optional OEM beep) itself.
        text = (SHARED / "SButton.qml").read_text()
        self.assertIn("signal clicked()", text)
        self.assertIn("onReleased", text)
        released = text.split("onReleased", 1)[1]
        self.assertIn("root.clicked()", released)
        self.assertIn("root.pressActive = false", released)

    def test_theme_tokens_are_used_not_renamed(self):
        theme = (SHARED / "STheme.qml").read_text()
        for token in ("oemPanel", "oemFocus", "stateOn", "stateOnText",
                      "selection", "selectionBorder", "radiusCard", "radiusPill",
                      "fontSizeButton", "fontSizeStatus"):
            self.assertIn(token, theme, "STheme lost the %r token" % token)


if __name__ == "__main__":
    unittest.main()
