#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contract test for src/micom_tap (the read-only micom UART sniffer, docs/34).

The tool is what turns a drive into the field layout of the cluster/HUD guidance
frames: it must decode the two wire forms exactly, reject a bad checksum, resync on
garbage and never need a real port (it reads a byte dump with --input).
"""
from __future__ import annotations

import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src/micom_tap.c"
FAILURES: list[str] = []


def check(name: str, condition: bool, detail: object = None) -> None:
    if condition:
        print(f"PASS: {name}")
        return
    print(f"FAIL: {name}" + (f" ({detail})" if detail is not None else ""))
    FAILURES.append(name)


def xor(data: bytes) -> int:
    value = 0
    for byte in data:
        value ^= byte
    return value


def can_frame(cid: int, payload: bytes) -> bytes:
    body = bytes([0xAA, 0x04, 0x00, 0x0B, cid >> 8, cid & 0xFF, 0x08]) + payload
    return body + bytes([xor(body)])


def text_frame(cid: int, msg: bytes) -> bytes:
    body = bytes([cid >> 8, cid & 0xFF, len(msg)]) + msg + b"\x00"
    head = bytes([0xAA, 0x04, 0x03, len(body)]) + body
    return head + bytes([xor(head)])


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="micom-tap-") as tmp:
        work = Path(tmp)
        binary = work / "micom_tap"
        build = subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                                "-o", str(binary), str(SRC)], capture_output=True, text=True)
        if build.returncode != 0:
            raise SystemExit(f"build failed: {build.stderr}")
        check("builds clean", True)

        good_nav = can_frame(0x4CC, bytes.fromhex("09ffffff00fffff0"))
        bad_xor = bytearray(can_frame(0x640, bytes.fromhex("00121024840360 00".replace(" ", ""))))
        bad_xor[-1] ^= 0xFF
        lane = text_frame(0x680, b"lane1")
        dump = work / "dump.bin"
        dump.write_bytes(b"\x55\x00garbage" + good_nav + bytes(bad_xor) + lane + can_frame(0x4ED, bytes(8)))

        out = work / "tap.log"
        done = subprocess.run([str(binary), "--input", str(dump), "--log", str(out)],
                              capture_output=True, text=True, timeout=30)
        check("exits 0 on a dump", done.returncode == 0, done.stderr)
        log = out.read_text()
        check("decodes the maneuver frame with its name",
              "CAN  id=0x4CC maneuver" in log, log)
        check("resyncs after garbage",
              "CAN  id=0x4CC" in log and "TEXT id=0x680" in log, log)
        check("flags a broken checksum instead of decoding it",
              "BAD-XOR id=0x640" in log, log)
        check("decodes the text/lane form", "TEXT id=0x680 lane-680" in log, log)
        check("names the route-metadata frame", "id=0x4ED route-metadata" in log, log)
        check("reports the frame count and elapsed time",
              "micom_tap done frames=" in log, log.splitlines()[-1:])

        limited = work / "limited.log"
        subprocess.run([str(binary), "--input", str(dump), "--log", str(limited), "--limit", "1"],
                       capture_output=True, text=True, timeout=30)
        check("--limit stops after N frames",
              limited.read_text().count("\n") <= 3, limited.read_text())

        # The tool must never open the port for writing: the source has no O_WRONLY.
        text = SRC.read_text()
        check("opens the port read-only", "O_WRONLY" not in text and "O_RDONLY" in text)

    if FAILURES:
        print(f"\n{len(FAILURES)} check(s) failed")
        return 1
    print("\nmicom_tap: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
