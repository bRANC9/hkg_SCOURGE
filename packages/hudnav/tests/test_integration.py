#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Integration checks for the fetched-only HUD Nav package."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
PKG = ROOT / "packages" / "hudnav"
WORK = ROOT / "work" / "hudnav" / "patched"
PIN = "734dd8b2564decd0df7a07de29c6c7f10fbf3d40"

def run(*args, cwd=None):
    return subprocess.run(args, cwd=cwd, capture_output=True, text=True, timeout=120)

def main():
    assert (ROOT / "work" / "hudnav" / "UPSTREAM_COMMIT").read_text().strip() == PIN
    assert not list(PKG.rglob("*.c")), "upstream C source must stay fetched-only"
    assert (PKG / "patches" / "0001-hudnav-safety.patch").is_file()
    assert (PKG / "patches" / "0002-hudnav-region-profiles.patch").is_file()
    assert (PKG / "patches" / "0003-hudnav-scourge-cluster.patch").is_file()
    corpus = "\n".join(p.read_text() for p in (
        WORK / "src" / "cp_hook.c", WORK / "src" / "cp_rg.c",
        WORK / "src" / "daemon.c", WORK / "src" / "output_cluster.c",
        WORK / "tests" / "test_handoff.py", WORK / "scripts" / "build.sh",
        WORK / "scripts" / "hudnav-run.sh"))
    for marker in (
        "CP_HOOK_TEST_MAX_WRITE",
        "cprg_restore5",
        "Native navigation takes ownership",
        "profile_env.py",
        "HUDNAV_REFERENCE_BUILD",
        "hn_output_cluster",
        "--cluster",
        "output_cluster.c",
    ):
        assert marker in corpus, marker
    p = run(str(WORK / "out" / "test_cp_rg_restore"), cwd=WORK)
    assert p.returncode == 0, p.stdout + p.stderr
    p = run(sys.executable, str(WORK / "tests" / "test_profile_env.py"), cwd=WORK)
    assert p.returncode == 0, p.stdout + p.stderr
    kit = WORK / "out" / "reference-kit"
    assert (kit / "target.env").is_file() and (kit / "firmware.sha256").is_file()
    assert "HUDNAV_REFERENCE_BUILD='1'" in (kit / "target.env").read_text()
    assert len((kit / "firmware.sha256").read_text().splitlines()) == 6
    p = run("sh", "-c", "sha256sum -c SHA256SUMS >/dev/null", cwd=kit)
    assert p.returncode == 0, p.stdout + p.stderr
    capture = PKG / "scripts" / "capture-cluster-bus.sh"
    assert capture.is_file(), "cluster bus capture probe missing"
    body = capture.read_text()
    for marker in ("com.lge.car.micom.can", "com.lge.car.micom.ihu",
                   "com.lge.car.micom.cem", "com.lge.car.micom.audio",
                   "com.lge.hkmc.avn.appprojection", "/proc/$pid/environ"):
        assert marker in body, marker
    p = run("sh", "-n", str(capture))
    assert p.returncode == 0, p.stdout + p.stderr
    assert p.returncode == 0, p.stdout + p.stderr
    print("HUD Nav integration checks passed")

if __name__ == "__main__":
    main()
