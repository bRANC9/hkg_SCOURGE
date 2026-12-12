#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Render SCOURGE QML pages offscreen and report geometry overflow.

Why: the pages are validated by contract tests and mouse hit-tests, but a
layout regression (a control pushed outside the panel, text clipped by a
neighbour) is only visible in a picture.  This renders the real page files with
mock vendor singletons on host Qt6 (no OEM code, no car) and writes PNGs plus an
"items outside the page" report.

  python3 tools/qmlrender/render.py [--out DIR] [--geom 1280x720,1920x720]
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

PAGES = {
    "battery": {
        "dir": ROOT / "packages/battery/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "BatteryPage.qml",
        "components": ["BatterySwitch.qml"],
    },
    "wifi": {
        "dir": ROOT / "packages/wifi/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "WifiPage.qml",
        "components": ["WifiButton.qml", "WifiSwitch.qml"],
    },
    "ambient": {
        "dir": ROOT / "packages/ambient/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "AmbientPage.qml",
        "components": ["AmbientSlider.qml", "AmbientTile.qml"],
        # The ambient package ships no Qt harness: the render tool brings one.
        "setup": ROOT / "tools/qmlrender/setup_generic.cpp",
    },
    "tweaks": {
        "dir": ROOT / "packages/tweaks/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "TweaksPage.qml",
        "components": ["TweaksButton.qml", "TweaksSwitch.qml", "TweaksZonePicker.qml",
                       "TweaksTile.qml", "RebootTile.qml"],
        "setup": ROOT / "tools/qmlrender/setup_generic.cpp",
    },
    "fake_engine": {
        "dir": ROOT / "packages/fake-engine/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "FakeEnginePage.qml",
        "components": ["FakeEngineTile.qml"],
        "setup": ROOT / "tools/qmlrender/setup_generic.cpp",
    },
    "split": {
        "dir": ROOT / "tools/qmlrender/fixtures/split",
        "page": "GeneralSplitScreen.qml",
        "components": [],
        "setup": ROOT / "packages/wifi/tests/qt/setup.cpp",
    },
    "projection_page": {
        "dir": ROOT / "packages/wifi/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "ProjectionPage.qml",
        "components": [],
        "setup": ROOT / "packages/wifi/tests/qt/setup.cpp",
    },
    "projection_aa": {
        "dir": ROOT / "tools/qmlrender/fixtures/projection",
        "page": "ProjectionAA.qml",
        "components": [],
        "setup": ROOT / "packages/wifi/tests/qt/setup.cpp",
    },
    "projection_cp": {
        "dir": ROOT / "tools/qmlrender/fixtures/projection",
        "page": "ProjectionCP.qml",
        "components": [],
        "setup": ROOT / "packages/wifi/tests/qt/setup.cpp",
    },
    "cand": {
        "dir": ROOT / "packages/cand/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "CanPage.qml",
        # SCanModel fetches /can over HTTP, so run the daemon in simulator mode
        # first:  cand --replay <dump> --serve --port 8092 --stale-ms 3600000
        "components": ["SCanModel.qml", "CanTile.qml"],
    },
    "scourge_apps": {
        "dir": ROOT / "packages/launcher/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "ScourgeAppsPage.qml",
        "components": ["STile.qml"],
        "home": ["ScourgeAppsRegistry.qml"],
        "setup": ROOT / "tools/qmlrender/setup_generic.cpp",
    },
    "launcher": {
        # The hub page as the launcher package ships it: the manifest-driven
        # registry plus the one tile face.  The generated catalogue section lives
        # inside ScourgeAppsRegistry.qml, so this renders the empty-catalogue state
        # (a real install fills it in).
        "dir": ROOT / "packages/launcher/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "ScourgeAppsPage.qml",
        "components": ["STile.qml"],
        # ScourgeAppsRegistry is a HomeScreen type the page does not import, so it
        # travels with the page rather than through component/.

        "home": ["ScourgeAppsRegistry.qml"],
        "setup": ROOT / "tools/qmlrender/setup_generic.cpp",
    },
    "store": {
        "dir": ROOT / "packages/launcher/artifacts/qml/AppHomeScreen/qml_eco3.0",
        "page": "AppStorePage.qml",
        "components": [],
        "setup": ROOT / "tools/qmlrender/setup_generic.cpp",
    },
    "popup_usb": {
        "dir": ROOT / "tools/qmlrender/fixtures/popup",
        "page": "ProjectionUsbPopup.qml",
        "components": [],
        "setup": ROOT / "packages/wifi/tests/qt/setup.cpp",
    },
}

# Prefer a real /status dump from the car: it carries the complete field set the
# page expects, so the render cannot fail on a field the harness forgot.  The
# dumps live in out/ (git-ignored); the built-in dict below is the fallback.
REAL_STATUS = {
    "battery": ROOT / "out/stick-20261130-round3/battery_logs_20261130183124/status.json",
    "wifi": ROOT / "out/stick-20261130-round2/status-1635.json",
}

OVERRIDES = {
    "tweaks": {
        "cluster_fix": True, "infotainment_fix": True, "deep_red": 0,
        "filter_active": True, "warmth_level": 35, "gamma": 90,
        "projection_active": False, "projection_source": "none",
        "cluster_crtc": 0, "main_crtc": 1, "cluster_applied": True,
        "main_applied": True, "night_forced": 1, "disclaimer_auto": 1,
        "disclaimer_timeout_ms": 30000, "auto_dst": 1, "dst_zone": "Europe/Budapest",
        "dst_active": 0, "dst_raw": -1, "dst_expected": -1, "dst_state": "ok",
        "dst_error": "", "tzdata_version": "2026a", "ota_block": 1,
        "ota_state": "blocked", "ota_error": "", "message": "ok", "last_error": "",
    },
    "fake_engine": {},
    "ambient": {
        "power": True, "effect": "wave", "effect_id": 5, "brightness": 70,
        "speed": 50, "intensity": 40, "zones": 4, "backend": "none",
        "capture": "idle", "capture_events": 49, "capture_light_hits": 7,
        "audio": {"enabled": False, "source": "none", "level": 0.0,
                  "error": "no audio source configured; run the Ambient USB audio probe"},
        "presets": ["Relax", "Drive", "Party", "Night"],
    },
    "battery": {"can_probe": "done", "can_probe_seconds": 30, "can_probe_ms": 30000,
                "can_probe_message": "report published on the stick (30000 ms)",
                "can_probe_file": "/rw_data/battery/can_probe.txt"},
    "wifi": {"driver": True, "observations_fresh": True, "applying": False,
             "ap_active": True, "ap_state": 3, "ap_ssid": "SCOURGE-AA",
             "ap_purpose": "aa", "ap_role": "aa", "ap_clients": 1,
             "ap_dhcp_running": True, "ap_dhcp_leases": 1,
             "message": "AP running (static, SSID=SCOURGE-AA, 5745 MHz, DHCP 10.42.0.1 .10-.200)",
             "ap_role_note": "Android Auto AP: app_info=0, no CarPlay IE/iAP2/mDNS, 5 GHz only, no band fallback",
             "ap_fail_reason": "", "ssh_active": True, "ssh_enabled": True,
             "bt_discoverable": False, "bt_pairable": True, "show_keypad": False,
             "mode": "client", "wlan_on": True, "ip": "192.0.2.50",
             "ssid": "HomeNet", "signal": -55, "carplay_ready": False,
             "carplay_iap2": False, "carplay_mdns": False,
             "ssh_active": False, "ssh_enabled": False, "ssh_port": 2222,
             "ssh_port_fallback": False, "vendor_ssh_22": False,
             "secure_console": False, "debug_console": False,
             "imported": False, "imported_from": "", "client_ssid": "",
             "carplay_ssid": "SCOURGE-CP", "carplay_psk": "",
             "carplay_psk_set": False, "carplay_band": 5, "carplay_channel": 149,
             "carplay_btaddr": "", "carplay_id": "", "manual_ssid": "HomeNet", "manual_psk": "Demo1234",
             "networks": [{"ssid": "HomeNet", "security": "WPA2", "band": "5", "channel": 36, "signal": -52}, {"ssid": "CafeNet", "security": "open", "band": "2.4", "channel": 6, "signal": -70}]},
}


def status_for(kind: str) -> dict:
    import time
    data = dict(STATUS.get(kind, {}))
    dump = REAL_STATUS.get(kind)
    if dump and dump.exists():
        try:
            data = json.loads(dump.read_text())
        except ValueError:
            pass
    data.update(OVERRIDES.get(kind, {}))
    data["updated_ms"] = int(time.time() * 1000)   # serviceOk needs a fresh stamp
    return data


STATUS = {
    "scourge_apps": {
        # Render-only registry to exercise native carousel page overflow (the
        # live page starts with CAN and grows as package tiles are added).
        "apps": ([{"id": "can", "title": "CAN monitor",
                   "detail": "Signals · frames · live trace", "glyph": "CAN"}]
                 + [{"id": "demo-%02d" % i, "title": "Example app %02d" % i,
                     "detail": "Scroll test tile", "glyph": "%02d" % i}
                    for i in range(1, 28)]),
    },
    "launcher": {
        # The real installed catalog (manifests, in order) so the light
        # glyph tiles render as on the car.
        "apps": [
            {"id": "can", "title": "CAN monitor", "detail": "Signals · frames · live trace", "glyph": "CAN", "page": "CanPage.qml", "icon": "file:///app/share/AppHomeScreen/cand/can_icon_n.png"},
            {"id": "battery", "title": "Battery", "detail": "EV · preconditioning · charge door", "glyph": "EV", "page": "BatteryPage.qml", "icon": "file:///app/share/AppHomeScreen/battery/battery_icon_n.png"},
            {"id": "wifi", "title": "Wi-Fi", "detail": "Client · AP · CarPlay radio", "glyph": "WiFi", "page": "WifiPage.qml", "icon": "file:///app/share/AppHomeScreen/wifi/wifi_icon_n.png"},
            {"id": "ambient", "title": "Ambient", "detail": "Reactive ambient light", "glyph": "RGB", "page": "AmbientPage.qml", "icon": "file:///app/share/AppHomeScreen/ambient/ambient_icon_n.png"},
            {"id": "fake-engine", "title": "Fake Engine", "detail": "Parked engine sound", "glyph": "SND", "page": "FakeEnginePage.qml", "icon": "file:///app/share/AppHomeScreen/fake-engine/engine_icon_n.png"},
            {"id": "tweaks", "title": "Tweaks", "detail": "Settings & tweaks", "glyph": "TWK", "page": "TweaksPage.qml", "icon": "file:///app/share/AppHomeScreen/tweaks/tweaks_icon_n.png"},
            {"id": "reboot", "title": "Restart", "detail": "Restart head unit", "glyph": "REST", "page": "RebootPage.qml", "icon": "file:///app/share/AppHomeScreen/tweaks/reboot_icon_n.png"},
            {"id": "store", "title": "App Store", "detail": "Install SCOURGE packages", "glyph": "GET", "page": "AppStorePage.qml", "icon": "file:///app/share/AppHomeScreen/launcher/store_icon_n.png"},
        ],
    },
    "store": {
        "index_state": "cached", "detail_id": "wifi",
        "status": {"state": "idle", "package": "", "message": ""},
        "packages": [
            {"id": "wifi", "page": "WifiPage.qml", "icon": "wifi_icon_n.png", "title": "Wi-Fi", "detail": "Client \u00b7 AP \u00b7 CarPlay radio", "version": "2026-12-12", "size": 1234567, "installed": True, "update": False, "installed_version": "2026-12-12", "releases": [{"version": "2026-12-12", "date": "2026-12-12", "size": 1234567, "notes": "Current release: client scan selection and the shared keyboard.", "installed": True}, {"version": "2026-12-01", "date": "2026-12-01", "size": 1111111, "notes": "Previous release before the component-set migration.", "installed": False}]},
            {"id": "ambient", "icon": "ambient_icon_n.png", "title": "Ambient", "detail": "Reactive ambient light", "version": "2026-12-12", "size": 2345678, "installed": False, "update": False, "installed_version": "", "releases": [{"version": "2026-12-12", "date": "2026-12-12", "size": 2345678, "notes": "Initial store release of the luce-based ambient app.", "installed": False}]},
            {"id": "battery", "icon": "battery_icon_n.png", "title": "Battery", "detail": "EV \u00b7 preconditioning \u00b7 charge door", "version": "2026-12-12", "size": 3456789, "installed": False, "update": True},
        ],
    },
    "battery": {
        "state": "idle", "precond_raw": 0, "precond_confirmed": False,
        "batt_min_c": 4, "batt_valid": True, "batt_raw": "00 00 04 00 00 00 00 4C",
        "temp_source": "0x2FC b2", "soc_pct": 38.0, "soc_valid": True,
        "ready": False, "utility": False, "blocked": False, "blocked_reason": "",
        "dash": False, "factory_nav": False, "retries": 0, "eta_s": 0,
        "message": "idle", "park": False, "park_known": False, "gear": -1,
        "cable": False, "cable_known": False, "charging": False,
        "door_state": 1, "door_known": True, "door_source": "command",
        "door_warn": 0, "door_opt": 0, "door_busy": False, "door_message": "open",
        "last_tx": "0C7:0", "ver": "2026-11-30", "send_ok": 998, "send_fail": 0,
        "batt_cond": 2, "batt_cond_known": True, "gear_raw": "00 00 00 11 00 00 00 00",
        "gear_b3": 1, "gear_b4": 0, "smack": "_", "smack_expected": "_", "smack_ok": True,
        "smack_send": "_", "smack_monitor": "_", "micom_name": "CANService",
        "micom_path": "/rw_data/battery/bin/micom-send",
        "dump_state": "idle", "dump_message": "", "dump_dir": "",
        "can_probe": "done", "can_probe_message": "report published on the stick (30000 ms)",
        "can_probe_file": "/rw_data/battery/can_probe.txt", "can_probe_seconds": 30,
        "can_probe_ms": 30000, "home_seq": 1, "home_source": "star", "last_app_key": 0,
        "ev_valid": True, "ev_age_ms": 6000, "ev_soc_permille": 380, "ev_capacity_wh": -1,
        "ev_power_w": -1, "ev_consumption_w": 920, "ev_target_soc": 100,
        "ev_remaining_min": 1160, "ev_minutes": 1160,
        "ev_v2l_target": 20, "ev_v2l_remaining_min": 0,
        "ev_conditioning": True, "ev_conditioning_known": True,
        "ev_winter": False, "ev_winter_known": False, "ev_low_soc": 10,
        "audio_level": 0, "presets": [], "log": "",
    },
    "cand": {
        # The campaign tab is the one the screenshot documents (tab 4);
        # the other tabs are covered by the Qt tests.
        "tab": 4,
        # A canned /can snapshot: the offline harness has no daemon, and the
        # page must still render its tables.  Shape mirrors cand --replay.
        "ok": True, "ts_ms": 460, "stale_ms": 3600000, "iface": "can1",
        "frames_total": 900, "ids": 18,
        "signals": {
            "batt.soc_pct": {"v": 62.5, "raw": 125, "unit": "%", "src": "xEV_SocDis",
                             "frame": "2FC", "age_ms": 90, "stale": False, "guess": False},
            "batt.min_temp_c": {"v": 18, "raw": 18, "unit": "C",
                                "src": "m_nEVMinBattTempVal", "frame": "2FC",
                                "age_ms": 90, "stale": False, "guess": False},
            "batt.conditioning": {"v": 2, "raw": 2, "unit": "",
                                  "src": "EV_BatteryConditioning", "frame": "25D",
                                  "age_ms": 120, "stale": False, "guess": False},
            "chrg.cable_state": {"v": 2, "raw": 2, "unit": "", "text": "connected",
                                 "src": "CHRG_StndChrgSta", "frame": "326",
                                 "age_ms": 140, "stale": False, "guess": False},
            "chrg.charging_state": {"v": 1, "raw": 1, "unit": "", "text": "charging",
                                    "src": "CHRG_ChrgSta", "frame": "326",
                                    "age_ms": 140, "stale": False, "guess": False},
            "vcu.gear_pos": {"v": 2, "raw": 2, "unit": "", "src": "VCU_GearPosSta",
                             "frame": "036", "age_ms": 150, "stale": False, "guess": False},
            "veh.speed_kph": {"v": 0, "raw": 0, "unit": "km/h", "src": "CLU_DisSpdVal",
                              "frame": "1AB", "age_ms": 400, "stale": False, "guess": True},
        },
        "frames": {
            "036": {"name": "VCU_01 - READY / gear (VCU_GearPosSta)", "bus": "i-can",
                    "dlc": 8, "count": 900, "period_ms": 100, "age_ms": 150,
                    "stale": False, "data": "00 00 00 00 02 00 00 00"},
            "25D": {"name": "BMS_04 - battery conditioning (EV_BatteryConditioning)",
                    "bus": "i-can", "dlc": 8, "count": 300, "period_ms": 300,
                    "age_ms": 120, "stale": False, "data": "00 00 00 00 00 80 00 00"},
            "2FC": {"name": "BMS_10 - display SoC + minimum cell temperature",
                    "bus": "i-can", "dlc": 8, "count": 900, "period_ms": 100,
                    "age_ms": 90, "stale": False, "data": "00 00 12 00 00 00 00 7d"},
            "326": {"name": "OBC/EVSE - charge connector + charging state",
                    "bus": "i-can", "dlc": 8, "count": 200, "period_ms": 500,
                    "age_ms": 140, "stale": False, "data": "00 00 00 08 01 00 00 00"},
            "3AA": {"name": "CDM - charge door state", "bus": "m-can", "dlc": 8,
                    "count": 150, "period_ms": 500, "age_ms": 210, "stale": False,
                    "data": "00 00 00 00 0a 00 00 00"},
            "7E4": {"name": "UNKNOWN", "bus": "", "dlc": 3, "count": 12,
                    "period_ms": 1000, "age_ms": 640, "stale": False,
                    "data": "02 10 03"},
        },
    },
    "split": {},
    "projection_aa": {},
    "projection_cp": {},
    "popup_usb": {},
    "wifi": {
        "ok": True, "mode": "carplay", "wlan_on": True, "applying": False,
        "ssid": "", "ip": "", "radio_owner": "wifi_daemon", "signal": -42,
        "message": "AP running (static, SSID=SCOURGE-AA, 5745 MHz, DHCP 10.42.0.1 .10-.200)",
        "ap_active": True, "ap_state": 3, "ap_ssid": "SCOURGE-AA", "ap_clients": 1,
        "ap_method": "static", "ap_purpose": "aa", "ap_role": "aa",
        "ap_role_note": "Android Auto AP: app_info=0, no CarPlay IE/iAP2/mDNS, 5 GHz only, no band fallback",
        "ap_fail_reason": "", "ap_bssid": "28:0F:EB:02:21:8A",
        "ap_dhcp_pool": "10.42.0.1 .10-.200", "ap_dhcp_leases": 1, "ap_dhcp_running": True,
        "carplay_ready": False, "carplay_ssid": "SCOURGE-AA", "carplay_band": 2,
        "carplay_channel": 149, "carplay_iap2": True, "carplay_ie": False,
        "carplay_mdns": True, "bt_discoverable": False, "bt_pairable": False,
        "pair_message": "", "ssh_active": True, "ssh_enabled": True, "ssh_port": 2222,
        "client_networks": "SCOURGE-HUB", "client_net_count": 1, "nets": [],
        "build_id": "a0e89d836055ff21", "secure_console": 1, "vbt_needs_reboot": False,
    },
}



def _lz4_block_decompress(src: bytes, expected: int) -> bytes:
    out = bytearray()
    i = 0
    while i < len(src):
        token = src[i]
        i += 1
        lit = token >> 4
        if lit == 15:
            while True:
                v = src[i]
                i += 1
                lit += v
                if v != 255:
                    break
        out += src[i:i + lit]
        i += lit
        if i >= len(src):
            break
        off = src[i] | (src[i + 1] << 8)
        i += 2
        ml = (token & 15) + 4
        if (token & 15) == 15:
            while True:
                v = src[i]
                i += 1
                ml += v
                if v != 255:
                    break
        if off == 0 or off > len(out):
            raise ValueError("bad offset")
        for _ in range(ml):
            out.append(out[-off])
        if len(out) > expected:
            raise ValueError("overflow")
    if len(out) != expected:
        raise ValueError("length mismatch")
    return bytes(out)


def _prepare_icons(status) -> Path | None:
    """Decode the factory 99x99 icons the status references into PNG cache.

    The unit ships them as split ASTC textures (16-byte header + raw LZ4
    blockstream after a 23-byte vendor preamble in the .lz4 half). Reassemble
    and decode with astcenc when available (ASTCENC env, PATH, /tmp/astcenc);
    the render harness provider falls back to placeholders without them.
    Decoded PNGs are OEM artwork: they stay in gitignored work/, never tracked.
    """
    import re
    names = sorted(set(re.findall(r"([A-Za-z0-9_]+\.png)", json.dumps(status))))
    if not names:
        return None
    src_dir = ROOT / "work/rootfs/app/share/images/genesis/home/99x99"
    astcenc = os.environ.get("ASTCENC") or shutil.which("astcenc") or "/tmp/astcenc"
    if not (astcenc and Path(astcenc).is_file()):
        astcenc = None
    cache = ROOT / "work/qmlrender-icons"
    cache.mkdir(parents=True, exist_ok=True)
    for name in names:
        png = cache / name
        if png.is_file():
            continue
        plains = list(ROOT.glob("packages/*/artifacts/**/" + name))
        if plains:
            shutil.copyfile(plains[0], png)
            continue
        if not astcenc or not src_dir.is_dir():
            continue
        stem = name[:-4] if name.endswith(".png") else name
        header = src_dir / (stem + ".png.astc.header")
        blocks = src_dir / (stem + ".png.astc.lz4")
        if not header.is_file() or not blocks.is_file():
            continue
        hdr = header.read_bytes()
        if len(hdr) != 16 or hdr[:4] != b"\x13\xab\xa1\\":
            continue
        bx, by, bz = hdr[4], hdr[5], hdr[6]
        dim = [int.from_bytes(hdr[7 + 3 * k:10 + 3 * k], "little") for k in range(3)]
        expected = (((dim[0] + bx - 1) // bx) * ((dim[1] + by - 1) // by)
                    * ((dim[2] + bz - 1) // bz) * 16)
        raw = blocks.read_bytes()
        plain = None
        for off in range(0, 65):
            try:
                plain = _lz4_block_decompress(raw[off:], expected)
                break
            except (ValueError, IndexError):
                continue
        if plain is None:
            continue
        with tempfile.TemporaryDirectory(prefix="astc-icon-") as td:
            astc_path = Path(td) / (stem + ".astc")
            astc_path.write_bytes(hdr + plain)
            r = subprocess.run([astcenc, "-dl", str(astc_path), str(png)],
                               capture_output=True, text=True, timeout=60)
            if r.returncode != 0 and png.exists():
                png.unlink()
    return cache if any(cache.glob("*.png")) else None


def build_tree(kind: str, work: Path) -> Path:
    spec = PAGES[kind]
    (work / "HomeScreen").mkdir(parents=True)
    (work / "component/common").mkdir(parents=True)
    shutil.copyfile(spec["dir"] / "HomeScreen" / spec["page"], work / "HomeScreen" / spec["page"])
    for name in spec["components"]:
        shutil.copyfile(spec["dir"] / "component" / name, work / "component" / name)
    for name in spec.get("home", []):
        shutil.copyfile(spec["dir"] / "HomeScreen" / name, work / "HomeScreen" / name)
    (work / "component/common/QText.qml").write_text(
        "import QtQuick 2.0\nText { property bool textBold: false }\n")
    (work / "component/common/Q_ThemeImage.qml").write_text(
        "import QtQuick 2.0\nItem { property string themeSource: \"\" }\n")
    # Shared component set: the pages build their buttons from it.
    for shared in (ROOT / "packages" / "common" / "qml" / "component").glob("*.qml"):
        shutil.copyfile(shared, work / "component" / shared.name)
    for module in ("HMIEVENTS", "AppHome_Enum"):
        target = work / "imports" / module
        target.mkdir(parents=True, exist_ok=True)
        (target / "qmldir").write_text("module %s\nDummy 1.0 Dummy.qml\n" % module)
        (target / "Dummy.qml").write_text("import QtQml 2.0\nQtObject {}\n")
    setup_src = spec.get("setup") or spec["dir"].parents[3] / "tests" / "qt" / "setup.cpp"
    for name in ("setup.cpp",):
        shutil.copyfile(setup_src, work / name)
    (work / "test.pro").write_text(
        "QT += qmltest quick qml testlib\nCONFIG += testcase c++17\n"
        "SOURCES += setup.cpp\nTARGET = %s-render\n" % kind)
    return work


TST = """// generated by tools/qmlrender/render.py
import QtQuick 2.0
import QtTest 1.0
import "HomeScreen"

Item {
    id: scene
    width: 1920
    height: 720
    // JSON is a valid JS object literal: no escaping pass, no JSON.parse in QML.
    property var status: __STATUS__
    property string outDir: "__OUT__"
    property var geoms: __GEOM__

    Loader { id: loader; source: "HomeScreen/__PAGE__" }

    TestCase {
        name: "render"
        when: windowShown && loader.status === Loader.Ready

        function test_render() {
            var page = loader.item
            for (var i = 0; i < scene.geoms.length; i++) {
                page.width = scene.geoms[i][0]
                page.height = scene.geoms[i][1]
                // The page owns its visibility (open()/close(), never .visible):
                // without this the grab is an empty frame and every child is
                // skipped as invisible.
                page.visible = true
                if (page.open)
                    page.open()
                // Not every page has the wifi-style "requested" flag.
                if (page.requested !== undefined)
                    page.requested = true
                if (page.applyStatus)
                    page.applyStatus(scene.status)
                // Tabbed pages: the status may name the tab to show.
                if (scene.status.tab !== undefined && page.tab !== undefined)
                    page.tab = scene.status.tab
                // The app hub accepts a package registry; render harness
                // supplies demo entries to exercise its horizontal page snapping.
                if (page.apps !== undefined && scene.status.apps) {
                    page.apps = scene.status.apps
                      page.pageIndex = 0
                }
                wait(120)
                var seen = []
                var stats = { visited: 0, right: 0, bottom: 0 }
                collect(page, page, seen, stats, false)
                console.log("VISITED " + stats.visited + " items, max right=" + Math.round(stats.right) +
                            " bottom=" + Math.round(stats.bottom) + " page=" + page.width + "x" + page.height)
                var path = scene.outDir + "/__PAGEBASE__-" + page.width + "x" + page.height + ".png"
                var ok = false
                page.grabToImage(function(result) { result.saveToFile(path); ok = true })
                wait(250)
                console.log("RENDER " + path + " grabbed=" + ok)
                console.log("OVERFLOW " + page.width + "x" + page.height + " count=" + seen.length)
                for (var j = 0; j < seen.length && j < 8; j++)
                    console.log("  outside: " + seen[j])
            }
        }

        function collect(root, item, seen, stats, clippedAncestor) {
            clippedAncestor = clippedAncestor || false
            for (var k = 0; k < item.children.length; k++) {
                var c = item.children[k]
                // Only visual items: a QtObject/Timer/ListModel child has no width.
                // (Guarding on `visibility` skipped EVERY item: QQuickItem has
                // `visible`, not `visibility`, so the walker visited 0 children
                // and the report always said "count=0".)
                if (c.width === undefined)
                    continue
                // Descend into invisible subtrees too: the page gates whole
                // panels on state, and their geometry still has to be checked.
                if (!c.visible) {
                    collect(root, c, seen, stats, clippedAncestor)
                    continue
                }
                stats.visited++
                // Children that extend past a clipped Flickable are intentional:
                // they are scroll content, not visible page overflow. Keep
                // checking the Flickable itself and everything outside it.
                var clipped = clippedAncestor || c.clip === true
                if (!clipped) {
                    if (c.x + c.width > stats.right) stats.right = c.x + c.width
                    if (c.y + c.height > stats.bottom) stats.bottom = c.y + c.height
                }
                var name = c.toString().split("(")[0]
                if (!clipped && c.width > 0 && (c.x < -2 || c.y < -2 ||
                    c.x + c.width > root.width + 2 || c.y + c.height > root.height + 2)) {
                    seen.push(name + "@" + Math.round(c.x) + "," +
                              Math.round(c.y) + " " + Math.round(c.width) + "x" + Math.round(c.height))
                }
                // Content wider/taller than the box that holds it: a Row whose
                // implicit width exceeds its clip, or text pushed out of a card.
                // Scroll content is exempt above; a clipped widget itself stays
                // within its viewport and cannot be visually overdrawn.
                if (!clipped && c.childrenRect && c.width > 0 && c.childrenRect.width > c.width + 2)
                    seen.push("WIDE " + name + " content=" + Math.round(c.childrenRect.width) +
                              " box=" + Math.round(c.width))
                if (!clipped && c.childrenRect && c.height > 0 && c.childrenRect.height > c.height + 2)
                    seen.push("TALL " + name + " content=" + Math.round(c.childrenRect.height) +
                              " box=" + Math.round(c.height))
                collect(root, c, seen, stats, clipped)
            }
        }
    }
}
"""


def render(kind: str, geom, out_dir: Path) -> int:
    spec = PAGES[kind]
    with tempfile.TemporaryDirectory(prefix="qmlrender-%s-" % kind) as directory:
        work = Path(directory)
        build_tree(kind, work)
        text = TST
        status = status_for(kind)
        icons = _prepare_icons(status)
        if icons is not None:
            holders = list(status.get("apps", [])) + list(status.get("store", {}).get("packages", []))
            for entry in holders:
                url = entry.get("icon", "")
                base = url.rsplit("/", 1)[-1] if url else ""
                candidate = icons / base if base else None
                if candidate is not None and candidate.is_file():
                    entry["icon"] = candidate.as_uri()
        text = text.replace("__STATUS__", json.dumps(status))
        text = text.replace("__OUT__", str(out_dir))
        text = text.replace("__GEOM__", json.dumps([[w, h] for w, h in geom]))
        text = text.replace("__PAGEBASE__", spec["page"].replace(".qml", ""))
        text = text.replace("__PAGE__", spec["page"])
        if os.environ.get("QMLRENDER_DEBUG"):
            print(text[:1200])
        (work / "tst_render.qml").write_text(text)
        for command in (["qmake6", "test.pro"], ["make", "-s", "-j2"]):
            r = subprocess.run(command, cwd=work, capture_output=True, text=True)
            if r.returncode:
                raise SystemExit(r.stdout + r.stderr)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QSG_RHI_BACKEND="software",
                   QML2_IMPORT_PATH=str(work / "imports"))
        try:
              r = subprocess.run([str(work / ("%s-render" % kind)), "-input", str(work)],
                                 cwd=work, env=env, capture_output=True, text=True, timeout=120)
        except subprocess.TimeoutExpired as exc:
            def as_text(value):
                return value.decode(errors="replace") if isinstance(value, bytes) else (value or "")
            print("QMLRENDER TIMEOUT after 120s\n" + as_text(exc.stdout) + as_text(exc.stderr))
            raise
        text = r.stdout + r.stderr
        if os.environ.get("QMLRENDER_DEBUG") or r.returncode != 0:
            print(text)
        for line in text.splitlines():
            if "RENDER " in line or "OVERFLOW " in line or "outside:" in line:
                print(line)
        return r.returncode


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT / "out/preview"))
    ap.add_argument("--geom", default="1280x720,1920x720")
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    out_dir = Path(a.out)
    out_dir.mkdir(parents=True, exist_ok=True)
    geom = []
    for part in a.geom.split(","):
        w, h = part.lower().split("x")
        geom.append((int(w), int(h)))
    kinds = [a.only] if a.only else ["battery", "wifi", "ambient", "tweaks", "fake_engine", "cand"]
    rc = 0
    for kind in kinds:
        print("== %s" % kind)
        rc |= render(kind, geom, out_dir)
    return rc


if __name__ == "__main__":
    raise SystemExit(main())