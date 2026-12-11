#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contract test for the vendor vbtd process-name variants in /aa/check.

The vendor init wrapper execs a versioned basename (vbtd-51 on the current
unit, vbtd-63 on older images). BusyBox pidof matches exact comm names, so
checking only "vbtd" says BT is missing while the real stack and SDP/RFCOMM
exports are active.
"""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "src" / "wifi_daemon.c"
WIFI_PAGE = ROOT / "artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/WifiPage.qml"
PROJECTION_PAGE = WIFI_PAGE.with_name("ProjectionPage.qml")


class AaReadiness(unittest.TestCase):
    def test_vbtd_probe_accepts_current_and_older_wrapper_names(self):
        text = SOURCE.read_text()
        self.assertIn('pidof vbtd >/dev/null 2>&1 ||', text)
        self.assertIn('pidof vbtd-51 >/dev/null 2>&1 ||', text)
        self.assertIn('pidof vbtd-63 >/dev/null 2>&1', text)
        self.assertIn('else if (bluezd || (vbtd && sdp_api && rfcomm_api))', text)

    def test_projection_open_does_not_claim_background_launch_is_foreground(self):
        text = SOURCE.read_text()
        marker = 'else if (!strcmp(method, "POST") && !strcmp(path, "/projection/open")) {'
        start = text.index(marker)
        end = text.index('} else if', start + len(marker))
        route = text[start:end]
        self.assertIn('code = 409;', route)
        self.assertIn('use native AppHomeScreen item event', route)
        self.assertNotIn('com.lge.avn.applauncher', route)

    def test_wifi_page_uses_native_phone_projection_item_event(self):
        text = WIFI_PAGE.read_text()
        self.assertIn('label: "Phone Projection"', text)
        self.assertIn('QML_Handler.qmlSendEvtKey(', text)
        self.assertIn('HMIEVENTS.EVT_MAIN_LIST_ITEMCLICKED, 502)', text)
        self.assertNotIn('root.post("/projection/open")', text)
        self.assertIn('"Start AA AP"', text)
        self.assertIn('"Switch to AA AP"', text)
        self.assertNotIn('label: "AA full not wired"', text)

    def test_launcher_projection_actions_and_legacy_wifi_fallback(self):
        page = PROJECTION_PAGE.read_text()
        for source in ("aa", "bt", "usb"):
            self.assertIn(f'id: "{source}"', page)
        self.assertIn('/projection/diagnostics?source=', page)
        self.assertIn('HMIEVENTS.EVT_MAIN_LIST_ITEMCLICKED, 502)', page)
        self.assertIn('/ap/start?method=static&purpose=aa&channel=149', page)
        self.assertIn('/carplay/pair', page)
        self.assertIn('/bt/pair', page)
        self.assertIn('drivingRestriction === false', page)
        wifi = WIFI_PAGE.read_text()
        self.assertIn('property bool launcherManaged: false', wifi)
        # Wi-Fi controls must stay visible in the launcher (test_home.js /
        # test_projection_ui.py pin the same contract from the other side).
        self.assertNotIn('visible: !root.launcherManaged', wifi)


if __name__ == "__main__":
    unittest.main()
