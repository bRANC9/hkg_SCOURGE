#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Integration checks for the fetched-only Projection+ package."""
from pathlib import Path
import os
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
PKG = ROOT / "packages" / "projection"
WORK = ROOT / "work" / "projection" / "patched"
PIN = "734dd8b2564decd0df7a07de29c6c7f10fbf3d40"

def run(*args, cwd=None, env=None):
    return subprocess.run(args, cwd=cwd, env=env, capture_output=True, text=True, timeout=120)

def main():
    assert (ROOT / "work" / "projection" / "UPSTREAM_COMMIT").read_text().strip() == PIN
    assert not list(PKG.rglob("*.c")), "upstream C source must stay fetched-only"
    assert not list(PKG.rglob("*.qml")), "upstream/OEM QML must stay fetched-only"
    assert not list(PKG.rglob("*.png")), "upstream/OEM images must stay fetched-only"
    patch = PKG / "patches" / "0001-projection-integration.patch"
    assert patch.is_file()
    daemon = (WORK / "src" / "projection_daemon.c").read_text()
    assert "target_identity" in daemon and "version_firmware" in daemon
    assert '\"version_firmware\":\"260319\"' not in daemon
    env = dict(os.environ)
    env.pop("PROJECTION_BASE", None)
    env.pop("PROJECTION_TARGET_ID", None)
    env.pop("PROJECTION_REFERENCE_BUILD", None)
    p = run(sys.executable, str(WORK / "scripts" / "build_artifacts.py"), cwd=WORK, env=env)
    assert p.returncode == 2 and "PROJECTION_BASE" in p.stderr, p.stderr
    service = (WORK / "artifacts" / "systemd" / "projection-daemon.service").read_text()
    assert "ConditionPathExists=/rw_data/hudnav/target.env" in service
    installer = (WORK / "scripts" / "run_stuff.sh").read_text()
    assert "Projection+ target" in installer and "bin/projection_target.env" in installer
    print("Projection+ integration checks passed")

if __name__ == "__main__":
    main()
