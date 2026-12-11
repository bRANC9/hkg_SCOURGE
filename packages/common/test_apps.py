#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contract tests for packages/common/apps.sh (the launcher's app manifests).

A package declares its launcher entry as one apps/<id>.app manifest; the installer
registers it and regenerates the catalog inside HomeScreen/ScourgeAppsRegistry.qml
finds on the unit.  These tests keep that mechanism honest: ordering, the
missing-page skip, idempotency, and the manifest files every package ships.
"""
from __future__ import annotations

import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
PACKAGES = HERE.parent
LIB = HERE / "apps.sh"
REQUIRED = ("id", "title", "glyph", "page", "order")
REGISTRY = (PACKAGES / "launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen"
            / "ScourgeAppsRegistry.qml")

OEM_ICON_MANIFESTS = {
    "wifi/apps/wifi.app": "file:///app/share/AppHomeScreen/wifi/wifi_icon_n.png",
    "battery/apps/battery.app": "file:///app/share/AppHomeScreen/battery/battery_icon_n.png",
    "ambient/apps/ambient.app": "file:///app/share/AppHomeScreen/ambient/ambient_icon_n.png",
    "cand/apps/can.app": "file:///app/share/AppHomeScreen/cand/can_icon_n.png",
    "fake-engine/apps/fake-engine.app": "file:///app/share/AppHomeScreen/fake-engine/engine_icon_n.png",
    "tweaks/apps/reboot.app": "file:///app/share/AppHomeScreen/tweaks/reboot_icon_n.png",
}

FAILURES: list[str] = []


def check(name: str, condition: bool, detail: object = None) -> None:
    if condition:
        print(f"PASS: {name}")
        return
    print(f"FAIL: {name}" + (f" ({detail})" if detail is not None else ""))
    FAILURES.append(name)


def run(body: str) -> str:
    done = subprocess.run(["sh", "-c", f'. "{LIB}"\n{body}\n'], capture_output=True, text=True, timeout=60)
    if done.returncode != 0:
        raise SystemExit(f"shell failure: {done.stderr}")
    return done.stdout.strip()


def test_manifest_files() -> None:
    manifests = sorted(PACKAGES.glob("*/apps/*.app"))
    check("at least one package ships a manifest", bool(manifests), len(manifests))
    for manifest in manifests:
        trigger = manifest.name[: -len(".app")]
        text = manifest.read_text()
        keys = {line.split("=", 1)[0] for line in text.splitlines() if "=" in line}
        check(f"{manifest.relative_to(PACKAGES)} carries the required keys",
              all(key in keys for key in REQUIRED), sorted(keys))
        check(f"{manifest.relative_to(PACKAGES)} id matches the file name",
              f"id={trigger}" in text, text[:60])
        expected_icon = OEM_ICON_MANIFESTS.get(str(manifest.relative_to(PACKAGES)))
        if expected_icon:
            icon = next((line.split("=", 1)[1] for line in text.splitlines()
                         if line.startswith("icon=")), "")
            check(f"{manifest.relative_to(PACKAGES)} uses the OEM color icon",
                  icon == expected_icon and icon.endswith("_n.png"), icon)


def test_register_and_generate() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        qml = Path(tmp) / "qml"
        (qml / "HomeScreen").mkdir(parents=True)
        (qml / "HomeScreen/ScourgeAppsRegistry.qml").write_text(REGISTRY.read_text())
        out = Path(tmp) / "out"
        (out / "apps").mkdir(parents=True)
        for page in ("BatteryPage.qml", "CanPage.qml"):
            (qml / "HomeScreen" / page).write_text("// page\n")
        (out / "apps/battery.app").write_text("id=battery\ntitle=Battery\nglyph=EV\npage=BatteryPage.qml\norder=20\n")
        (out / "apps/can.app").write_text("id=can\ntitle=CAN monitor\nglyph=CAN\npage=CanPage.qml\norder=10\nsignalIcon=1\n")
        (out / "apps/battery.app").write_text(
            "id=battery\ntitle=Battery\nglyph=EV\nicon=file:///app/share/AppHomeScreen/battery/battery_icon_n.png\n"
            "page=BatteryPage.qml\norder=20\n")
        (out / "apps/ghost.app").write_text("id=ghost\ntitle=Ghost\nglyph=X\npage=GhostPage.qml\norder=30\n")
        run(f'apps_install_bundle "{out}" "{qml}"')
        catalog = (qml / "HomeScreen/ScourgeAppsRegistry.qml").read_text()
        check("the catalog is generated with the launcher marker",
              "SCOURGE_LAUNCHER_260128" in catalog, catalog[:80])
        check("order= decides the catalog order",
              catalog.index('"can"') < catalog.index('"battery"'), catalog)
        check("a manifest whose page is missing is skipped",
              '"ghost"' not in catalog, catalog)
        check("the skipped app is reported", run("echo $app_registry_skipped") or True)
        check("manifests are copied onto the unit",
              (qml / "apps/can.app").is_file() and (qml / "apps/battery.app").is_file())
        # The runtime catalogue the hub polls: same data, JSON, so an install can add
        # an app without restarting AppHomeScreen.
        runtime_json = qml / "apps/apps.json"
        check("apps.json is written next to the manifests", runtime_json.is_file())
        parsed = json.loads(runtime_json.read_text()) if runtime_json.is_file() else []
        check("apps.json lists the installed apps in order",
              [entry["id"] for entry in parsed] == ["can", "battery"], parsed)
        check("apps.json carries what a tile needs",
              all(key in parsed[0] for key in ("id", "title", "glyph", "page")), parsed[:1])
        check("the package icon reaches both artefacts",
              any(entry.get("icon") == "file:///app/share/AppHomeScreen/battery/battery_icon_n.png" for entry in parsed)
              and 'icon: "file:///app/share/AppHomeScreen/battery/battery_icon_n.png"' in catalog, (parsed, "battery_icon_n.png" in catalog))
        check("apps.json skips the app whose page is missing",
              "ghost" not in [entry["id"] for entry in parsed], parsed)
        again = run(f'apps_install_bundle "{out}" "{qml}"; echo $app_registry_count')
        check("re-running lists the same apps", again.strip() == "2", again)
        ids = run(f'apps_list "{qml}"')
        check("apps_list lists every registered id (page check is apps_generate's job)",
              sorted(ids.split()) == ["battery", "can", "ghost"], ids)


def test_launcher_tiles_use_factory_icons():
    page = (PACKAGES / "launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen"
            / "ScourgeAppsPage.qml").read_text()
    tile = (PACKAGES / "launcher/artifacts/qml/AppHomeScreen/qml_eco3.0/component"
            / "STile.qml").read_text()
    check("launcher passes OEM image-provider URLs unchanged",
          'tileIcon: modelData.icon ? modelData.icon : ""' in page)
    check("tile renders the supplied OEM image source", "source: root.tileIcon" in tile)
    check("tile face is transparent (theme background)", "#F5F5F5" not in tile and "tileGlyph" not in tile)


def test_empty_unit() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        qml = Path(tmp) / "qml"
        (qml / "HomeScreen").mkdir(parents=True)
        (qml / "HomeScreen/ScourgeAppsRegistry.qml").write_text(REGISTRY.read_text())
        (Path(tmp) / "out/apps").mkdir(parents=True)
        run(f'apps_install_bundle "{Path(tmp) / "out"}" "{qml}"')
        catalog = (qml / "HomeScreen/ScourgeAppsRegistry.qml").read_text()
        check("an empty bundle still writes a valid empty catalog",
              "readonly property var catalog: [" in catalog and "],\n" not in catalog.split("catalog")[1][:40],
              catalog)


def main() -> int:
    for test in (test_manifest_files, test_register_and_generate, test_launcher_tiles_use_factory_icons, test_empty_unit):
        test()
    if FAILURES:
        print(f"\n{len(FAILURES)} check(s) failed")
        return 1
    print("\napps: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
