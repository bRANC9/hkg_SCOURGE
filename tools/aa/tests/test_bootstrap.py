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
  * the Bluetooth request triggered the existing WiFi daemon's AA /ap/start API,
    then the adapter answered InfoRequest from its published endpoint,
  * the key never appears in the adapter's own log.

No radio or car; a loopback fake HTTP server stands in for wifi_daemon.
"""
from __future__ import annotations

import os
from pathlib import Path
import re
import socket
import subprocess
import threading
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
    sessiond = build_dir / "aa_sessiond_stub"
    sessiond.write_text(
        "#!/bin/sh\n"
        "printf 'FAKE_SESSIOND_STARTED\n'\n"
        "printf '%s\n' \"$@\"\n",
        encoding="utf-8",
    )
    sessiond.chmod(0o755)
    cert = build_dir / "headunit.crt"
    key = build_dir / "headunit.key"
    cert.write_text("test certificate\n", encoding="ascii")
    key.write_text("test private key\n", encoding="ascii")
    cert.chmod(0o644)
    key.chmod(0o600)
    sessiond_log = build_dir / "sessiond.log"
    pidfile = build_dir / "sessiond.pid"
    compat_marker = build_dir / "AASDK_COMPAT"
    compat_marker.write_text("enabled\n", encoding="ascii")
    adapter = build_dir / "libaa_bootstrap.so"
    sessiond_defines = [
        f'-DAA_BOOTSTRAP_VBTD_DIR="{build_dir}/"',
        "-DAA_BOOTSTRAP_READY_POLLS=10",
        f'-DAA_SESSIOND_BIN_PATH="{sessiond}"',
        f'-DAA_SESSIOND_CERT_PATH="{cert}"',
        f'-DAA_SESSIOND_KEY_PATH="{key}"',
        f'-DAA_SESSIOND_COMPAT_MARKER="{compat_marker}"',
        f'-DAA_SESSIOND_LOG_PATH="{sessiond_log}"',
        f'-DAA_SESSIOND_PID_PATH="{pidfile}"',
    ]
    run([cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
         "-fPIC", "-shared", *sessiond_defines, "-o", str(adapter),
         str(TOOLS / "aa_bootstrap.c"), str(AA / "aa_btboot.c"), str(AA / "aa_proto.c"),
         str(AA / "aa_ap.c"), str(AA / "aa_hfp_ag.c"), "-ldl", "-pthread"])
    driver = build_dir / "vbtd-51"
    run([cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-o", str(driver),
         str(TOOLS / "tests" / "bootstrap_driver.c"), "-ldl"])
    return fake, adapter, driver, sessiond_log, pidfile


def start_fake_wifi_server(endpoint: Path):
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    listener.settimeout(10)
    port = listener.getsockname()[1]
    seen: list[bytes] = []
    errors: list[str] = []

    def serve() -> None:
        try:
            connection, _ = listener.accept()
            with connection:
                connection.settimeout(5)
                request = bytearray()
                while b"\r\n\r\n" not in request:
                    chunk = connection.recv(1024)
                    if not chunk:
                        break
                    request.extend(chunk)
                seen.append(bytes(request))
                if b"POST /ap/start?method=static&purpose=aa HTTP/1.1" not in request:
                    errors.append("AA AP start request was malformed")
                temporary = endpoint.with_suffix(".tmp")
                temporary.write_text(
                    f"ssid={SSID}\nkey={KEY}\nbssid={BSSID}\naddress={ADDRESS}\nport={PORT}\n"
                )
                temporary.chmod(0o600)
                temporary.replace(endpoint)
                try:
                    connection.sendall(
                        b"HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                    )
                except OSError:
                    pass  # The preload client intentionally closes after sending.
        except Exception as error:  # surfaced in the main test thread
            errors.append(str(error))
        finally:
            listener.close()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()
    return port, thread, seen, errors


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="aa-bootstrap-", dir="/tmp") as temp:
        build_dir = Path(temp)
        fake, adapter, driver, sessiond_log, pidfile = build(build_dir)
        endpoint = build_dir / "endpoint.conf"
        log = build_dir / "bootstrap.log"
        fake_log = build_dir / "fake.log"
        wifi_port, wifi_thread, wifi_seen, wifi_errors = start_fake_wifi_server(endpoint)
        env = dict(os.environ)
        env["LD_PRELOAD"] = f"{fake}:{adapter}"
        env["AA_BOOTSTRAP_RUN"] = "1"
        env["AA_BOOTSTRAP_ENDPOINT"] = str(endpoint)
        env["AA_BOOTSTRAP_WIFI_HTTP_PORT"] = str(wifi_port)
        env["AA_BOOTSTRAP_LOG"] = str(log)
        env["FAKE_VBTD_LOG"] = str(fake_log)
        out = run([str(driver)], env=env)
        wifi_thread.join(timeout=3)
        if wifi_thread.is_alive() or wifi_errors:
            detail = wifi_errors[0] if wifi_errors else "server did not finish"
            raise SystemExit("FAIL fake WiFi API: " + detail)
        if len(wifi_seen) != 1:
            raise SystemExit(f"FAIL expected one AP-start request, got {len(wifi_seen)}")
        if not endpoint.exists():
            raise SystemExit("FAIL WiFi API did not publish the AA endpoint")
        sessiond_output = sessiond_log.read_text(encoding="utf-8") if sessiond_log.exists() else ""
        for needle in ("FAKE_SESSIOND_STARTED", "--aasdk-compat", "--bind", ADDRESS,
                       "--port", str(PORT)):
            if needle not in sessiond_output:
                raise SystemExit(f"FAIL supervised session daemon did not receive {needle!r}:\n{sessiond_output}")
        if pidfile.exists():
            raise SystemExit("FAIL session daemon pidfile survived VBTD shutdown")
        fields = {}
        for line in out.splitlines():
            if "=" in line:
                name, value = line.split("=", 1)
                fields[name] = value

        def expect(name, want):
            got = fields.get(name)
            if got != want:
                raise SystemExit(f"FAIL {name}: expected {want!r}, got {got!r}\n{out}")

        expect("startup_posts", "1")
        expect("early_startup_posts", "0")
        expect("scn", "8")
        expect("server", "1")
        expect("service_uuid", "0x1101")
        expect("mtu", "640")
        expect("local_addr_nonzero", "1")
        expect("port_event_callback", "1")
        expect("port_event_mask", "0x00008201")
        expect("last_mgmt_event", "0")
        if int(fields.get("port_read_calls", "0")) < 1:
            raise SystemExit("FAIL vendor PORT_ReadData callback path was not exercised")
        if int(fields.get("port_write_calls", "0")) < 2:
            raise SystemExit("FAIL status/out-length PORT_WriteData path was not exercised")
        if int(fields.get("last_write_len", "0")) == 0:
            raise SystemExit("FAIL PORT_WriteData did not report bytes written")
        # vbtd wraps each SEQ attribute when serializing it over SDP. Assert the
        # exact bodies, including inner lengths and the RFCOMM UINT8 element tag.
        expect("attr_0x0001_type", "6")
        expect("attr_0x0001", "1c" + AA_UUID)
        # Mirror vbtd's HSP2 record: a Public Browse Root group-list entry
        # makes the AA UUID discoverable through ordinary SDP browse.
        expect("attr_0x0005_type", "6")
        expect("attr_0x0005", "191002")
        expect("attr_0x0004_type", "6")
        expect("attr_0x0004", "3506190100090003" "35051900030808")

        adapter_bytes = fields.get("adapter_hex", "")
        if not adapter_bytes:
            raise SystemExit("FAIL the adapter wrote nothing to the phone")
        # The target writes [body_length_be16][message_id_be16][body].
        # Parse the full write stream so an include-ID length cannot pass by
        # merely containing the message-id byte sequence somewhere in the body.
        frames = []
        raw = bytes.fromhex(adapter_bytes)
        offset = 0
        while offset < len(raw):
            if len(raw) - offset < 4:
                raise SystemExit("FAIL truncated WPP header in adapter stream")
            body_len = int.from_bytes(raw[offset:offset + 2], "big")
            message_id = int.from_bytes(raw[offset + 2:offset + 4], "big")
            end = offset + 4 + body_len
            if end > len(raw):
                raise SystemExit("FAIL WPP header length exceeds adapter stream")
            frames.append((message_id, raw[offset + 4:end]))
            offset = end
        if [message_id for message_id, _ in frames] != [1, 3]:
            raise SystemExit(f"FAIL unexpected WPP frames: {[item[0] for item in frames]}")
        for label, value in (("ssid", SSID.encode().hex()), ("bssid", BSSID.encode().hex()),
                             ("key", KEY.encode().hex())):
            if value not in adapter_bytes:
                raise SystemExit(f"FAIL info response lacks the {label}: {adapter_bytes}")

        text = log.read_text() if log.exists() else ""
        if KEY in text:
            raise SystemExit("FAIL the AP key appeared in the adapter log")
        if KEY in fake_log.read_text() if fake_log.exists() else "":
            raise SystemExit("FAIL the AP key appeared in the fake's log")
        for needle in ("vendor Bluetooth ready; queueing registration",
                       "registering on vendor Bluetooth task", "sdp: protocol list published",
                       # A complete SPP service record: phone stacks that decide from the
                       # profile list / service name need these two (2026-12-03).
                       "sdp: profile descriptor list published (Serial Port 0x1101 v1.2)",
                       "sdp: service name published (Android Auto)",
                       "rfcomm: create service uuid=0x1101 channel 8", "wpp:",
                       "ap: requested AA AP through WiFi daemon"):
            if needle not in text:
                raise SystemExit(f"FAIL adapter log lacks {needle!r}\n{text}")

        # The HFP-AG-only probe must stay isolated from AP, WPP, and sessiond.
        hfp_endpoint = build_dir / "hfp-endpoint.conf"
        hfp_stats = build_dir / "hfp-stats.txt"
        hfp_log = build_dir / "hfp-bootstrap.log"
        hfp_fake_log = build_dir / "hfp-fake.log"
        sessiond_before_hfp = sessiond_log.read_bytes() if sessiond_log.exists() else b""
        hfp_env = dict(env)
        hfp_env.update({
            "AA_BOOTSTRAP_HFP_AG_PROBE": "1",
            "AA_BOOTSTRAP_ENDPOINT": str(hfp_endpoint),
            "AA_BOOTSTRAP_LOG": str(hfp_log),
            "AA_STATS_FILE": str(hfp_stats),
            "FAKE_VBTD_LOG": str(hfp_fake_log),
        })
        hfp_out = run([str(driver)], env=hfp_env)
        hfp_fields = {}
        for line in hfp_out.splitlines():
            if "=" in line:
                key, value = line.split("=", 1)
                hfp_fields[key] = value
        for key, value in (("scn", "8"), ("server", "1"),
                           ("service_uuid", "0x111f"),
                           ("port_event_callback", "1"),
                           ("port_event_mask", "0x00008201")):
            if hfp_fields.get(key) != value:
                raise SystemExit(f"FAIL HFP probe {key}: expected {value!r}, got {hfp_fields.get(key)!r}\n{hfp_out}")
        hfp_adapter = bytes.fromhex(hfp_fields.get("adapter_hex", ""))
        for response in (b"+BRSF: 0", b"+CIND:", b"OK"):
            if response not in hfp_adapter:
                raise SystemExit(f"FAIL HFP probe response missing {response!r}: {hfp_adapter!r}")
        for key, value in (("attr_0x0001_type", "6"),
                           ("attr_0x0001", "19111f"),
                           ("attr_0x0004_type", "6"),
                           ("attr_0x0004", "350319010035051900030808"),
                           ("attr_0x0009_type", "6"),
                           ("attr_0x0009", "350619111e090108")):
            if hfp_fields.get(key) != value:
                raise SystemExit(f"FAIL HFP probe SDP {key}: expected {value!r}, got {hfp_fields.get(key)!r}\n{hfp_out}")
        hfp_text = hfp_log.read_text(encoding="utf-8") if hfp_log.exists() else ""
        if "hfp-ag: SLC_READY" not in hfp_text:
            raise SystemExit(f"FAIL HFP SLC did not reach ready state:\n{hfp_text}")
        if "wpp:" in hfp_text or "ap: requested" in hfp_text:
            raise SystemExit(f"FAIL HFP-only mode entered WPP/AP:\n{hfp_text}")
        if hfp_endpoint.exists():
            raise SystemExit("FAIL HFP-only mode touched the AA endpoint")
        sessiond_after_hfp = sessiond_log.read_bytes() if sessiond_log.exists() else b""
        if sessiond_after_hfp != sessiond_before_hfp:
            raise SystemExit("FAIL HFP-only mode changed the AA session daemon log")

        # Exercise the native HU HFP-AG profile alone. This mode must not touch
        # AP credentials, WPP, or the session daemon.
        hfp_endpoint = build_dir / "hfp-endpoint.conf"
        hfp_stats = build_dir / "hfp-stats.txt"
        hfp_log = build_dir / "hfp-bootstrap.log"
        hfp_fake_log = build_dir / "hfp-fake.log"
        sessiond_before_hfp = sessiond_log.read_bytes() if sessiond_log.exists() else b""
        hfp_env = dict(env)
        hfp_env.update({
            "AA_BOOTSTRAP_HFP_AG_PROBE": "1",
            "AA_BOOTSTRAP_ENDPOINT": str(hfp_endpoint),
            "AA_BOOTSTRAP_LOG": str(hfp_log),
            "AA_STATS_FILE": str(hfp_stats),
            "FAKE_VBTD_LOG": str(hfp_fake_log),
        })
        hfp_out = run([str(driver)], env=hfp_env)
        hfp_fields = {}
        for line in hfp_out.splitlines():
            if "=" in line:
                key, value = line.split("=", 1)
                hfp_fields[key] = value
        for key, value in (("scn", "8"), ("server", "1"),
                           ("service_uuid", "0x111f"),
                           ("port_event_callback", "1"),
                           ("port_event_mask", "0x00008201")):
            if hfp_fields.get(key) != value:
                raise SystemExit(f"FAIL HFP probe {key}: expected {value!r}, got {hfp_fields.get(key)!r}\n{hfp_out}")
        for key, value in (("attr_0x0001_type", "6"),
                           ("attr_0x0001", "19111f"),
                           ("attr_0x0004_type", "6"),
                           ("attr_0x0004", "350319010035051900030808"),
                           ("attr_0x0009_type", "6"),
                           ("attr_0x0009", "350619111e090108")):
            if hfp_fields.get(key) != value:
                raise SystemExit(f"FAIL HFP probe SDP {key}: expected {value!r}, got {hfp_fields.get(key)!r}\n{hfp_out}")
        hfp_adapter = bytes.fromhex(hfp_fields.get("adapter_hex", ""))
        for response in (b"+BRSF: 0", b"+CIND:", b"OK"):
            if response not in hfp_adapter:
                raise SystemExit(f"FAIL HFP probe response missing {response!r}")
        hfp_text = hfp_log.read_text(encoding="utf-8") if hfp_log.exists() else ""
        if "hfp-ag: SLC_READY" not in hfp_text:
            raise SystemExit(f"FAIL HFP SLC did not reach ready state:\n{hfp_text}")
        if "wpp:" in hfp_text or "ap: requested" in hfp_text:
            raise SystemExit(f"FAIL HFP-only mode entered WPP/AP:\n{hfp_text}")
        if hfp_endpoint.exists():
            raise SystemExit("FAIL HFP-only mode touched the AA endpoint")
        sessiond_after_hfp = sessiond_log.read_bytes() if sessiond_log.exists() else b""
        if sessiond_after_hfp != sessiond_before_hfp:
            raise SystemExit("FAIL HFP-only mode changed the AA session daemon log")

        for mode, overrides in (
            ("no dispatcher", {"FAKE_VBTD_NO_DM": "1"}),
            ("dormant", {"AA_BOOTSTRAP_RUN": "0"}),
            ("wrong process", {}),
        ):
            quiet_log = build_dir / (mode.replace(" ", "_") + ".log")
            quiet_env = dict(env, AA_BOOTSTRAP_LOG=str(quiet_log))
            quiet_env.update(overrides)
            binary = driver
            if mode == "wrong process":
                binary = build_dir / "not-vbtd"
                os.link(driver, binary)
            quiet_out = run([str(binary)], env=quiet_env)
            if not {"startup_posts=0", "handle=0"}.issubset(quiet_out.splitlines()):
                raise SystemExit(f"FAIL {mode}: registration must not run\n{quiet_out}")
            if mode == "no dispatcher":
                if "readiness timed out" not in quiet_log.read_text(encoding="utf-8"):
                    raise SystemExit("FAIL missing Bluetooth startup timeout")
            elif quiet_log.exists():
                raise SystemExit(f"FAIL {mode}: shim did not stay dormant")

    print("PASS: AA startup gates, deferred SDP/RFCOMM, BT-triggered AP, WPP, no key log")
    return 0


if __name__ == "__main__":
    sys.exit(main())
