#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Self-test raw H4 and the direction/length envelope emitted by bttap shim.c."""
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent


def acl(body: bytes, handle: int = 0x0041) -> bytes:
    return b"\x02" + struct.pack("<H", handle | 0x2000) + struct.pack("<H", len(body)) + body


def l2cap(cid: int, payload: bytes) -> bytes:
    return struct.pack("<H", len(payload)) + struct.pack("<H", cid) + payload


def tap_record(direction: bytes, payload: bytes) -> bytes:
    assert direction in (b"<", b">")
    return direction + struct.pack("<I", len(payload)) + payload


def run_decode(data: bytes) -> subprocess.CompletedProcess:
    with tempfile.TemporaryDirectory(prefix="bttap-selftest-") as temp:
        path = Path(temp) / "capture.bin"
        path.write_bytes(data)
        return subprocess.run([sys.executable, str(HERE / "hci_decode.py"), str(path)],
                              capture_output=True, text=True, check=False)


def main() -> None:
    command = b"\x01" + struct.pack("<H", 0x0C03) + b"\x00"
    event = b"\x04\x0e\x04\x01\x03\x0c\x00"
    signalling = acl(l2cap(0x0001, b"\x01\x02\x03\x00"))
    wpp = b"\x00\x02\x00\x01\xaa\xbb"
    rfcomm_frame = b"\x1b\xef" + bytes(((len(wpp) << 1) | 1,)) + wpp + b"\x00"
    rfcomm = acl(l2cap(0x0043, rfcomm_frame))
    sco = b"\x03" + struct.pack("<H", 0x0001) + b"\x02\xaa\xbb"
    iso = b"\x05" + struct.pack("<H", 0x0001) + struct.pack("<H", 0x0002) + b"\xcc\xdd"
    raw_h4 = command + event + signalling + rfcomm + sco + iso

    raw = run_decode(raw_h4)
    if raw.returncode:
        raise SystemExit(f"FAIL raw H4: {raw.stderr or raw.stdout}")
    assert "L2CAP signalling" in raw.stdout, repr(raw.stdout)
    assert "RFCOMM" in raw.stdout and "dlci=6 scn=3" in raw.stdout, repr(raw.stdout)
    assert "wpp=0x0001:2" in raw.stdout, repr(raw.stdout)
    assert "'rfcomm': 1" in raw.stdout, repr(raw.stdout)
    assert "'sco': 1" in raw.stdout and "'iso': 1" in raw.stdout, repr(raw.stdout)
    assert "hello-aa" not in raw.stdout, "default summary leaked RFCOMM payload"

    # The shim writes independent read/write syscall records. Split the RX H4
    # stream in the middle of an ACL packet and interleave a TX record; the
    # decoder must reassemble each direction separately.
    rx_h4 = event + signalling + rfcomm
    split = len(event) + 2
    tap = tap_record(b"<", rx_h4[:split]) + tap_record(b">", command)
    tap += tap_record(b"<", rx_h4[split:])
    wrapped = run_decode(tap)
    if wrapped.returncode:
        raise SystemExit(f"FAIL tap envelope: {wrapped.stderr or wrapped.stdout}")
    assert "tap records: RX=2 TX=1" in wrapped.stdout, repr(wrapped.stdout)
    assert "RX L2CAP signalling" in wrapped.stdout, repr(wrapped.stdout)
    assert "RX L2CAP cid=0x0043 RFCOMM dlci=6 scn=3 UIH" in wrapped.stdout, repr(wrapped.stdout)
    assert "wpp=0x0001:2" in wrapped.stdout, repr(wrapped.stdout)
    assert "'cmd': 1" in wrapped.stdout, repr(wrapped.stdout)
    assert "'rfcomm': 1" in wrapped.stdout, repr(wrapped.stdout)
    assert "hello-aa" not in wrapped.stdout, "default tap summary leaked RFCOMM payload"

    malformed = run_decode(b"<" + struct.pack("<I", 8) + b"\x04")
    assert malformed.returncode == 2 and "truncated tap payload" in malformed.stderr, repr(malformed)
    print("PASS: raw H4 and shim-wrapped RX/TX tap records decode without payload disclosure")


if __name__ == "__main__":
    main()
