#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Structural contracts for BatteryPage.qml (no Qt, no car).

What it protects:
  * balanced braces/parens once strings and comments are skipped - a QML page
    with one missing brace fails to load and takes the whole home screen down;
  * unique ids;
  * the CAN probe button actually posts the passive endpoint, and the page reads
    the daemon's `can_probe` block (so the button cannot silently go dead).

Run:  python3 -m unittest packages.battery.tests.test_qml_contract
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
PAGE = (ROOT / "packages" / "battery" / "artifacts" / "qml" / "AppHomeScreen"
        / "qml_eco3.0" / "HomeScreen" / "BatteryPage.qml")


def strip_strings_and_comments(text):
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '"' or c == "'":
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
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            i += 2
            while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                i += 1
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


class BatteryPageContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = PAGE.read_text()
        cls.code = strip_strings_and_comments(cls.text)

    def test_braces_and_parens_balance(self):
        for opener, closer in (("{", "}"), ("(", ")"), ("[", "]")):
            self.assertEqual(self.code.count(opener), self.code.count(closer),
                             "unbalanced %s%s in BatteryPage.qml" % (opener, closer))

    def test_ids_are_unique(self):
        ids = re.findall(r"\bid:\s*([A-Za-z_][A-Za-z0-9_]*)", self.code)
        duplicates = {i for i in ids if ids.count(i) > 1}
        self.assertEqual(duplicates, set(), "duplicate ids: %s" % sorted(duplicates))

    def test_can_probe_button_posts_the_passive_endpoint(self):
        self.assertIn("/can/probe?seconds=", self.text)
        self.assertIn('canProbe = d.can_probe || "idle"', self.text)
        # The transmitting tool must stay out of the page: only the marker/SSH
        # path is allowed to run can_uds.
        self.assertNotIn("can_uds", self.text)
        self.assertNotIn("/can/uds", self.text)

    def test_existing_controls_survive(self):
        for path in ('/start', '/stop', '/logs/dump', '/chargedoor/'):
            self.assertIn(path, self.text, "lost control: %s" % path)

    def test_no_placeholder_text(self):
        for bad in ("TODO", "FIXME", "XXX"):
            self.assertNotIn(bad, self.text)


if __name__ == "__main__":
    unittest.main()
