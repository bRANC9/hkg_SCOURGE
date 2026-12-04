#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contracts for Wi-Fi mode controls and the Phone Projection tabs."""
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[1]
WIFI = ROOT / "artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/WifiPage.qml"
PROJECTION = ROOT / "artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ProjectionPage.qml"
TILE = REPO / "packages/launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/component/STile.qml"
AMBIENT = REPO / "packages/ambient/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/AmbientPage.qml"
DAEMON = ROOT / "src/wifi_daemon.c"

wifi = WIFI.read_text(encoding="utf-8")
projection = PROJECTION.read_text(encoding="utf-8")
tile = TILE.read_text(encoding="utf-8")
ambient = AMBIENT.read_text(encoding="utf-8")
daemon = DAEMON.read_text(encoding="utf-8")

# The launcher-hosted Wi-Fi page must retain direct mode controls.
for mode, role in (("carplay", "carplay"), ("aa", "aa")):
    marker = f'selected: root.apSelected("{role}")'
    assert marker in wifi, f"missing {role} mode state"
    button = wifi[wifi.rfind("WifiButton {", 0, wifi.index(marker)):wifi.index(marker)]
    assert "visible: !root.launcherManaged" not in button, f"{role} mode is hidden in launcher"
assert 'onClicked: root.post("/mode?value=client")' in wifi
assert 'text: root.modeText()' in wifi
assert 'visible: !root.launcherManaged' not in wifi, "Wi-Fi controls are hidden in the launcher"

# Projection-specific controls live under separate, status-aware tabs.
assert 'projectionTab === "carplay"' in projection
assert 'projectionTab === "aa"' in projection
assert 'request("GET", "/status"' in projection
assert 'root.radioModeText()' in projection
assert '"/ap/start?method=static&purpose=carplay' in projection
assert '"/carplay/pair"' in projection and 'purpose=aa' in projection
for icon in ("wifi_icon_n.png", "projection_icon_n.png"):
    image = Image.open(ROOT / "artifacts/assets/wifi" / icon).convert("RGBA")
    pixels = image.load()
    visible = [pixels[x, y] for y in range(image.height) for x in range(image.width)
               if pixels[x, y][3] > 0]
    average = tuple(sum(pixel[channel] for pixel in visible) // len(visible) for channel in range(3))
    assert image.width >= 160 and image.height >= 160, f"{icon}: low-resolution artwork"
    assert average[2] > average[0] + 80 and average[2] > average[1] + 40, f"{icon}: not high-contrast blue"

# A missing PNG falls back to the visible glyph; app names have high contrast.
assert 'status === Image.Ready' in tile
assert 'appIcon.status === Image.Error' in tile
assert 'textColor: theme.textPrimary' in tile

# SSH_BOUND contains -p addr:port specifications, so compare against the expected list.
watchdog = daemon[daemon.index('static void watchdog'):daemon.index('/* -----', daemon.index('static void watchdog'))]
assert 'wlan_listen_specs("wlan0", port, g_observed.ip, want' in watchdog
assert 'strcmp(b, want)' in watchdog and 'strcmp(b, g_observed.ip)' not in watchdog

# Ambient's live log uses the same palette as other SCOURGE app panels.
log_panel = ambient[ambient.index('// ---- daemon live log'):]
for token in ("theme.panelBg", "theme.panelBorder", "theme.cardBg", "theme.textPrimary", "theme.textDim"):
    assert token in log_panel, f"Ambient log is missing shared theme token {token}"

print("PASS: Wi-Fi mode controls, projection tabs/status, launcher fallback and themed Ambient logs")
