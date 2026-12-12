#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Installer/restore test for the SCOURGE launcher (docs/33 phase 2).

The launcher owns tile management: an app package ships a page and one manifest
(apps/<id>.app), the launcher regenerates the catalog inside
HomeScreen/ScourgeAppsRegistry.qml from
the manifests it finds on the unit, and the hub gets ONE carousel card.  This test
drives the real shell installer against a fake root - no vehicle, no root.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

PKG = Path(__file__).resolve().parents[1]
FIXTURE = PKG / "tests" / "fixtures" / "advanced_min.qml"
FAILURES: list[str] = []


def check(name: str, condition: bool, detail: object = None) -> None:
    if condition:
        print(f"PASS: {name}")
        return
    print(f"FAIL: {name}" + (f" ({detail})" if detail is not None else ""))
    FAILURES.append(name)


MANIFESTS = {
    "can": "id=can\ntitle=CAN monitor\ndetail=Signals · frames · live trace\nglyph=CAN\n"
           "page=CanPage.qml\ncomponent=cand\norder=10\nsignalIcon=1\n",
    "battery": "id=battery\ntitle=Battery\ndetail=EV · preconditioning\nglyph=EV\n"
               "page=BatteryPage.qml\ncomponent=battery\norder=20\n",
    "ambient": "id=ambient\ntitle=Ambient\nglyph=RGB\npage=AmbientPage.qml\n"
               "component=ambient\norder=60\n",
}


class Fixture:
    def __init__(self, directory: str) -> None:
        self.path = Path(directory)
        self.usb = self.path / "usb"
        self.root = self.path / "root"
        self.qml = self.root / "app/share/AppHomeScreen/qml_eco3.0"
        self.rw = self.root / "rw_data/launcher"
        self.bin = self.path / "bin"
        self.bin.mkdir()
        for name in ("sleep", "sync", "mount", "chown", "systemctl", "chsmack"):
            stub = self.bin / name
            stub.write_text("#!/bin/sh\nexit 0\n")
            stub.chmod(0o755)
        for name in ("getfattr", "setfattr"):
            stub = self.bin / name
            stub.write_text("#!/bin/sh\nexit 1\n")
            stub.chmod(0o755)
        (self.root / "proc").mkdir(parents=True)
        (self.root / "proc/mounts").write_text(f"device {self.root} ext4 rw 0 0\n")
        (self.root / "tmp").mkdir(parents=True)
        (self.root / "etc").mkdir(parents=True)
        (self.qml / "HomeScreen").mkdir(parents=True)
        (self.qml / "component").mkdir(parents=True)
        self.advanced = self.qml / "HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
        self.advanced.write_text(FIXTURE.read_text())
        self.original = self.advanced.read_bytes()
        subprocess.run(["sh", str(PKG / "scripts/build_payload.sh"), str(self.usb)],
                       check=True, capture_output=True, text=True)
        # Pages and manifests the other packages already installed on this unit.
        for app in ("CanPage.qml", "BatteryPage.qml"):
            (self.qml / "HomeScreen" / app).write_text(f"// fixture {app}\n")
        (self.qml / "apps").mkdir()
        for app_id in ("can", "battery"):
            (self.qml / f"apps/{app_id}.app").write_text(MANIFESTS[app_id])
        self.env = dict(os.environ, USB_DIR=str(self.usb), LAUNCHER_RW_DIR=str(self.rw),
                        LAUNCHER_QML_ROOT=str(self.qml.parent),
                        LAUNCHER_PATH=str(self.bin) + ":/usr/bin:/bin",
                        INSTALL_IO_ROOT=str(self.root),
                        INSTALL_IO_MOUNTS=str(self.root / "proc/mounts"))

    def run(self, restore: bool = False, card_only: bool = False) -> tuple[int, str]:
        script = self.path / ("run_stuff_restore.sh" if restore else "run_stuff.sh")
        env = dict(self.env)
        if card_only:
            env["LAUNCHER_MODE"] = "card"
        done = subprocess.run(["sh", str(self.usb / script.name)], env=env,
                              capture_output=True, text=True, timeout=90)
        report = (self.usb / "run_stuff_result.txt").read_text()
        return done.returncode, report

    def catalog(self) -> str:
        return (self.qml / "HomeScreen/ScourgeAppsRegistry.qml").read_text()


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="launcher-test-") as directory:
        fixture = Fixture(directory)
        rc, report = fixture.run()
        check("install exits 0 with status=OK", rc == 0 and "status=OK" in report, report)
        # The hub polls apps/apps.json, so a new app shows up without a UI restart.
        runtime_json = fixture.qml / "apps/apps.json"
        check("apps.json exists on the unit", runtime_json.is_file())
        listed = json.loads(runtime_json.read_text()) if runtime_json.is_file() else []
        check("apps.json carries the registered apps",
              [entry["id"] for entry in listed] == ["can", "battery", "store"], listed)
        hub = (fixture.qml / "HomeScreen/ScourgeAppsPage.qml").read_text()
        check("the hub polls the runtime catalogue",
              "refreshFromJson" in hub and "../apps/apps.json" in hub)
        check("the card page is added", "card=added" in report, report)
        check("three apps are registered", "apps=3" in report, report)
        text = fixture.advanced.read_text()
        check("the card marker landed exactly once",
              text.count("SCOURGE_LAUNCHER_CARD_260128") == 1, text.count("SCOURGE_LAUNCHER_CARD_260128"))
        check("the OEM menu content survives the patch",
              "QMenuPageNoDrag" in text or len(text) > len(FIXTURE.read_text()), len(text))
        catalog = fixture.catalog()
        check("the catalog carries the launcher marker", "SCOURGE_LAUNCHER_260128" in catalog, catalog)
        check("the catalog is ordered by the manifest order=",
              catalog.index('"can"') < catalog.index('"battery"'), catalog)
        check("the catalog carries title and glyph",
              'title: "CAN monitor"' in catalog and 'glyph: "EV"' in catalog, catalog)
        check("signalIcon is carried through", "signalIcon: true" in catalog, catalog)
        hub = fixture.qml / "HomeScreen/ScourgeAppsPage.qml"
        check("the hub page and its tile are installed",
              hub.is_file() and (fixture.qml / "component/STile.qml").is_file())
        check("the shared components are loaded", (fixture.qml / "component/STheme.qml").is_file())

        # an app whose page is missing must not appear as a dead tile
        (fixture.qml / "apps/ambient.app").write_text(MANIFESTS["ambient"])
        rc, report = fixture.run()
        check("a manifest without its page is skipped",
              "apps_skipped=ambient" in report and '"ambient"' not in fixture.catalog(), report)
        check("re-running is idempotent (card=already)", "card=already" in report, report)
        check("re-running does not duplicate the card",
              fixture.advanced.read_text().count("SCOURGE_LAUNCHER_CARD_260128") == 1)

        # A whole-file menu variant swap (wifi/tweaks) legitimately replaces the
        # home screen on a first install; the combo master re-ensures the card with
        # card.sh afterwards.  Card mode must touch nothing else.
        before_card = fixture.catalog()
        (fixture.qml / "HomeScreen/QHMI_HomeScreenMain_Advanced.qml").write_bytes(fixture.original)
        rc, report = fixture.run(card_only=True)
        check("card mode puts the card back", rc == 0 and "card=added" in report, report)
        check("card mode re-adds the marker once",
              fixture.advanced.read_text().count("SCOURGE_LAUNCHER_CARD_260128") == 1)
        check("card mode does not touch the app catalog",
              fixture.catalog() == before_card)
        card_sh = fixture.usb / "card.sh"
        check("the payload ships the card step the master calls", card_sh.is_file())

        # A unit installed with the cand-era block carries the old marker INSIDE the
        # block that has to be replaced; the count check used to reject every such
        # migration ("unexpected old marker count", 2026-12-03 in the car).
        legacy = (fixture.advanced.read_text()
                  .replace("SCOURGE_LAUNCHER_CARD_260128", "SCOURGE_APPS_CAROUSEL_260128"))
        legacy = legacy.replace("SCOURGE_APPS_CAROUSEL_260128",
                                "CAND_CARD_260128 SCOURGE_APPS_CAROUSEL_260128", 1)
        (fixture.qml / "HomeScreen/QHMI_HomeScreenMain_Advanced.qml").write_text(legacy)
        rc, report = fixture.run(card_only=True)
        migrated = (fixture.qml / "HomeScreen/QHMI_HomeScreenMain_Advanced.qml").read_text()
        check("a predecessor block migrates instead of failing",
              rc == 0 and "card=added" in report, report)
        check("the migration leaves exactly one hub block",
              migrated.count("ScourgeAppsPage") == migrated.count("ScourgeAppsPage")
              and migrated.count("SCOURGE_LAUNCHER_CARD_260128") == 1, migrated.count("SCOURGE_LAUNCHER_CARD_260128"))
        check("the migration keeps the braces balanced",
              migrated.count("{") == migrated.count("}"))

        rc, report = fixture.run(restore=True)
        check("restore exits 0 with status=OK", rc == 0 and "status=OK" in report, report)
        check("restore reverts the card", fixture.advanced.read_bytes() == fixture.original,
              "home file differs from the pre-install bytes")
        check("restore removes the hub files",
              not (fixture.qml / "HomeScreen/ScourgeAppsPage.qml").exists()
              and not (fixture.qml / "component/STile.qml").exists())
        check("restore keeps the app manifests", (fixture.qml / "apps/can.app").is_file())

    if FAILURES:
        print(f"\n{len(FAILURES)} check(s) failed")
        return 1
    print("\nlauncher: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
