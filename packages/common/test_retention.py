#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contract test for packages/common/retention.sh (diagnostics retention).

The unit re-runs a left-in stick on every power-on, so diagnostics accumulated
without bound (/rw_data 83%, dozens of exports on the stick).  The policy is
"newest N survive"; this test pins the function's behaviour and the free-space
fallback.
"""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
LIB = HERE / "retention.sh"
FAILURES: list[str] = []


def check(name: str, condition: bool, detail: object = None) -> None:
    if condition:
        print(f"PASS: {name}")
        return
    print(f"FAIL: {name}" + (f" ({detail})" if detail is not None else ""))
    FAILURES.append(name)


def run(body: str) -> str:
    done = subprocess.run(["sh", "-c", f'. "{LIB}"\n{body}\n'], capture_output=True, text=True)
    if done.returncode != 0:
        raise SystemExit(f"shell failure: {done.stderr}")
    return done.stdout.strip()


def test_prune_keeps_newest() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        now = time.time()
        for i in range(8):
            p = d / f"combo_export_{i:03d}.log"
            p.write_text("x")
            os.utime(p, (now - i * 60, now - i * 60))
        out = run(f'retention_prune "{d}" "combo_export_*.log" 3')
        left = sorted(p.name for p in d.glob("combo_export_*.log"))
        check("the newest three survive", left ==
              ["combo_export_000.log", "combo_export_001.log", "combo_export_002.log"], left)
        check("the drop is reported", "dropped 5" in out, out)


def test_prune_is_gentle() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        (d / "keep_me.txt").write_text("x")
        for i in range(2):
            (d / f"wifi_logs_{i}").mkdir()
        run(f'retention_prune "{d}" "wifi_logs_*" 5')
        check("nothing is dropped below the keep limit",
              len(list(d.iterdir())) == 3, sorted(p.name for p in d.iterdir()))
        run(f'retention_prune "{d}" "does_not_exist_*" 1')
        check("a missing pattern is a no-op", len(list(d.iterdir())) == 3)


def test_free_space() -> None:
    free = run("df -k / | tail -n 1 | tr -s ' ' | cut -d' ' -f4")
    lib = run("retention_free_kb /")
    check("free space reads the same with the library", free == lib, (free, lib))
    check("an absurd floor reports low space", run("retention_low_space / 999999999999 && echo ok || echo low") == "low")


def main() -> int:
    for test in (test_prune_keeps_newest, test_prune_is_gentle, test_free_space):
        test()
    if FAILURES:
        print(f"\n{len(FAILURES)} check(s) failed")
        return 1
    print("\nretention: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
