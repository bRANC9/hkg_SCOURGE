# 35 — Wi-Fi and Phone Projection apps (2026-12-04)

**Status: host-tested, on-car retest pending.** This note records the split between
the two launcher apps and the fixes that keep them usable together.

## Two tiles, two jobs

The launcher keeps two entries on purpose:

| App | Owns |
|---|---|
| **Wi-Fi** | WLAN on/off, current radio mode, Client join, AP role selection (CarPlay / Android Auto / plain SSH), SSH state, USB import, WiFi logs |
| **Phone Projection** | CarPlay and Wireless Android Auto tabs, start/stop AP, Bluetooth/CarPlay pairing, factory projection launch, AA/BT/USB diagnostic log |

Both pages drive the same wifi_daemon and the same /rw_data/wifi state; neither owns
a second radio stack. The Wi-Fi page must keep every mode control visible when the
launcher hosts it: the old visible: !root.launcherManaged guard hid the CarPlay and
Android Auto tabs and the AP/pairing controls in the hub.

## Mode visibility and switching

- The Wi-Fi page shows the live mode from status.json: Off, Client, CarPlay AP,
  Android Auto AP, or plain SSH AP.
- Client / CarPlay AP / AA AP / Off are explicit actions; the page disables a second
  client join while one is applying, but an AP/Off request may preempt a stuck join.
- Phone Projection repeats the projection-specific controls and shows the live radio
  mode, AP SSID and station IP above its CarPlay / Wireless AA tabs.
- AA is 5 GHz-only; the status line reports a band mismatch instead of silently
  moving to 2.4 GHz.

## SSH stability

SSH_BOUND stores Dropbear's full -p address:port listen list, not a bare IP. The
watchdog now compares it with the current wlan_listen_specs() result, so a healthy
listener is not restarted every ten seconds (the old comparison saw
-p 10.42.0.1:2222 as an address change on every tick).

## Launcher and Ambient presentation

- Launcher tiles use the shared STheme text token for the app name; a failed PNG
  load falls back to the manifest glyph instead of an empty icon box.
- The Wi-Fi and Phone Projection icons are 198x198 high-contrast blue glyphs.
- The Ambient daemon log uses the same dark panel/card/text tokens as the other
  SCOURGE pages instead of the vendor HomeThemeHelper colours.

## Already-applied gate

A left-in stick is re-run by the loader on every power-on because its md5 gate
lives in /run.  The master now stores the applied payload plus the owner inputs in
/rw_data/combo/applied.  On a later boot with MODE=all, an unchanged signature
makes it write status=ALREADY_APPLIED and exit before the preflight, stages and
completion beeps.

The gate is bypassed by MODE=<package>, restore/clean, the reapply / force /
reinstall / aa_reboot markers at the stick root, SCOURGE_REAPPLY=1, or a changed
wifi.txt, authorized_keys, aa_arm, aa_aasdk_compat or run_stuff.sh.  A failed or
killed run removes the marker before it starts, so the next boot retries.

## Stage order

The derived order now ends with the menu writers and the AA bootstrap:

~~~text
launcher battery wifi tweaks ambient fake-engine cand aa
~~~

cand still runs after every whole-file menu swap; aa is the final install stage.
The launcher card is re-ensured after the stages by combo/launcher/card.sh.

## Validation

Host checks run on 2026-12-04:

- packages/wifi/tests/test_projection_ui.py
- packages/wifi/tests/test_regressions.py (C behaviour + test_home.js)
- packages/wifi/tests/test_client_path.py
- packages/wifi/tests/test_ssh_persistence.sh
- packages/launcher/tests/test_launcher.py
- packages/ambient/tests/test_qml_contract.py
- packages/common/test_components.py
- packages/wifi/tests/test_qt_overlay.py

No car run has validated this exact bundle yet. The previous on-car observation was
mode=carplay, AP SSID SCOURGE-AA, SSH on car@<unit>:2222; the client-mode retest is
still outstanding.

## Files

- packages/wifi/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/WifiPage.qml
- packages/wifi/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/ProjectionPage.qml
- packages/wifi/src/wifi_daemon.c
- packages/wifi/apps/wifi.app, packages/wifi/apps/projection.app
- packages/launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/component/STile.qml
- packages/ambient/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/AmbientPage.qml
