#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Host proof for the Android Auto Bluetooth bootstrap adapter.

The adapter (tools/aa/aa_bootstrap.c) is what publishes the AA SDP record and
opens RFCOMM channel 8 inside vbtd.  On the car a wrong call shape takes
Bluetooth down, so this test runs the real adapter against fake_vbtd, which
exports the same symbol names and plays the phone.

What it asserts:
  * the SDP record carries the exact AA UUID,
  * its protocol descriptor list says L2CAP psm 3 + RFCOMM channel 8,
  * RFCOMM_CreateConnection was called as a server on that channel,
  * the adapter sent the WPP start request and answered the info request with
    the AP's SSID, BSSID and key,
  * the key never appears in the adapter's own log.

No radio, no socket, no car.
"""
from __future__ import annotations

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
AA = ROOT / "packages" / "aa" / "src"
TOOLS = ROOT / "tools" / "aa"

AA_UUID = "4de17a0052cb11e6bdf4080020" "0c9a66"
SSID = "SCOURGE-AA"
KEY = "fixture-psk-1234"
BSSID = "28:0F:EB:02:21:8A"
ADDRESS = "10.42.0.1"
PORT = 5288


def run(args, **kwargs):
    result = subprocess.run(args, check=False, text=True, capture_output=True, **kwargs)
    if result.returncode:
        raise SystemExit(
            "command failed: " + " ".join(str(a) for a in args) + "\n"
            + (result.stderr or result.stdout)
        )
    return result.stdout


def build(build_dir: Path):
    cc = os.environ.get("CC", "cc")
    fake = build_dir / "libvbtd_fake.so"
    run([cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
         "-fPIC", "-shared", "-pthread", "-o", str(fake),
         str(TOOLS / "fake_vbtd.c"), str(AA / "aa_btboot.c"), str(AA / "aa_proto.c")])
    adapter = build_dir / "libaa_bootstrap.so"
    run([cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
         "-fPIC", "-shared", "-o", str(adapter),
         str(TOOLS / "aa_bootstrap.c"), str(AA / "aa_btboot.c"), str(AA / "aa_proto.c"),
         str(AA / "aa_ap.c"), "-ldl"])
    driver = build_dir / "bootstrap_driver"
    run([cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-o", str(driver),
         str(TOOLS / "tests" / "bootstrap_driver.c"), "-ldl"])
    return fake, adapter, driver


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="aa-bootstrap-", dir="/tmp") as temp:
        build_dir = Path(temp)
        fake, adapter, driver = build(build_dir)
        endpoint = build_dir / "endpoint.conf"
        endpoint.write_text(
            f"ssid={SSID}\nkey={KEY}\nbssid={BSSID}\naddress={ADDRESS}\nport={PORT}\n"
        )
        endpoint.chmod(0o600)
        log = build_dir / "bootstrap.log"
        fake_log = build_dir / "fake.log"
        env = dict(os.environ)
        env["LD_PRELOAD"] = f"{fake}:{adapter}"
        env["AA_BOOTSTRAP_RUN"] = "1"
        env["AA_BOOTSTRAP_DELAY_MS"] = "0"
        env["AA_BOOTSTRAP_ENDPOINT"] = str(endpoint)
        env["AA_BOOTSTRAP_LOG"] = str(log)
        env["FAKE_VBTD_LOG"] = str(fake_log)
        out = run([str(driver)], env=env)
        fields = {}
        for line in out.splitlines():
            if "=" in line:
                name, value = line.split("=", 1)
                fields[name] = value

        def expect(name, want):
            got = fields.get(name)
            if got != want:
                raise SystemExit(f"FAIL {name}: expected {want!r}, got {got!r}\n{out}")

        expect("scn", "8")
        expect("server", "1")
        expect("service_uuid", "0x1101")
        expect("mtu", "640")
        expect("attr_0x0001", "35111c" + AA_UUID)
        protocol = fields.get("attr_0x0004", "")
        if "0100" not in protocol or "0003" + "08" not in protocol:
            raise SystemExit(f"FAIL protocol list lacks L2CAP 3 / RFCOMM 8: {protocol}")

        adapter_bytes = fields.get("adapter_hex", "")
        if not adapter_bytes:
            raise SystemExit("FAIL the adapter wrote nothing to the phone")
        # WPP start request (id 1) and info response (id 3), both big-endian framed.
        if "0001" not in adapter_bytes:
            raise SystemExit(f"FAIL no WPP start request in {adapter_bytes}")
        if "0003" not in adapter_bytes:
            raise SystemExit(f"FAIL no WPP info response in {adapter_bytes}")
        for label, value in (("ssid", SSID.encode().hex()), ("bssid", BSSID.encode().hex()),
                             ("key", KEY.encode().hex())):
            if value not in adapter_bytes:
                raise SystemExit(f"FAIL info response lacks the {label}: {adapter_bytes}")

        text = log.read_text() if log.exists() else ""
        if KEY in text:
            raise SystemExit("FAIL the AP key appeared in the adapter log")
        if KEY in fake_log.read_text() if fake_log.exists() else "":
            raise SystemExit("FAIL the AP key appeared in the fake's log")
        for needle in ("sdp: protocol list published", "rfcomm: create channel 8", "wpp:"):
            if needle not in text:
                raise SystemExit(f"FAIL adapter log lacks {needle!r}\n{text}")

    print("PASS: AA bootstrap (SDP UUID, channel 8, WPP start+info, credentials, no key log)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
