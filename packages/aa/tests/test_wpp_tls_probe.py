#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Fake phone test for WPP bootstrap followed by direct WPP TLS over TCP."""
from __future__ import annotations

import os
from pathlib import Path
import select
import shutil
import socket
import ssl
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
DAEMON = ROOT / "aa_wpp_tls_probe"
OPENSSL = shutil.which("openssl")


def run(*args: str) -> None:
    result = subprocess.run(args, check=False, text=True, capture_output=True)
    if result.returncode:
        raise AssertionError(result.stderr or result.stdout)


def read_exact(fd: int, count: int, timeout: float = 10.0) -> bytes:
    data = bytearray()
    while len(data) < count:
        readable, _, _ = select.select([fd], [], [], timeout)
        if not readable:
            raise AssertionError("timed out waiting for WPP FIFO bytes")
        try:
            chunk = os.read(fd, count - len(data))
        except BlockingIOError:
            continue
        if not chunk:
            raise AssertionError("WPP FIFO closed before full packet")
        data.extend(chunk)
    return bytes(data)


def read_wpp(fd: int) -> tuple[int, bytes]:
    header = read_exact(fd, 4)
    body_len = int.from_bytes(header[:2], "big")
    message_id = int.from_bytes(header[2:4], "big")
    return message_id, read_exact(fd, body_len) if body_len else b""


def write_wpp(fd: int, message_id: int, body: bytes) -> None:
    packet = len(body).to_bytes(2, "big") + message_id.to_bytes(2, "big") + body
    if os.write(fd, packet) != len(packet):
        raise AssertionError("short write to WPP RX FIFO")


def encode_varint(value: int) -> bytes:
    out = bytearray()
    while value >= 0x80:
        out.append((value & 0x7F) | 0x80)
        value >>= 7
    out.append(value)
    return bytes(out)


def make_certificate(directory: Path) -> tuple[Path, Path]:
    cert = directory / "phone-cert.pem"
    key = directory / "phone-key.pem"
    config = directory / "openssl.cnf"
    config.write_text(
        "[req]\n"
        "prompt = no\n"
        "distinguished_name = dn\n"
        "x509_extensions = ext\n"
        "default_md = sha256\n"
        "[dn]\n"
        "CN = aa-phone\n"
        "[ext]\n"
        "basicConstraints = critical,CA:TRUE\n"
        "keyUsage = critical,digitalSignature,keyEncipherment,keyCertSign\n"
        "extendedKeyUsage = serverAuth,clientAuth\n"
        "subjectAltName = DNS:aa-phone\n",
        encoding="utf-8",
    )
    run(OPENSSL, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
        "-config", str(config), "-keyout", str(key), "-out", str(cert))
    return cert, key


class WppTlsProbeTest(unittest.TestCase):
    def test_owner_reported_wpp_sequence_then_direct_tls(self) -> None:
        if OPENSSL is None:
            self.skipTest("openssl CLI is unavailable")
        build = subprocess.run(["make", "-C", str(ROOT), "aa_wpp_tls_probe"],
                               check=False, text=True, capture_output=True, timeout=180)
        self.assertEqual(build.returncode, 0, build.stderr or build.stdout)
        with tempfile.TemporaryDirectory(prefix="aa-wpp-tls-probe-") as temp_name:
            temp = Path(temp_name)
            cert, key = make_certificate(temp)
            config = temp / "ap.conf"
            config.write_text(
                "ssid=TEST-ONLY\n"
                "key=testpass123\n"
                "bssid=02:00:00:00:00:01\n"
                "address=127.0.0.1\n"
                "security_mode=8\n"
                "ap_type=0\n",
                encoding="utf-8",
            )
            rx = temp / "rx.fifo"
            tx = temp / "tx.fifo"
            os.mkfifo(rx, 0o600)
            os.mkfifo(tx, 0o600)
            phone_tx = os.open(tx, os.O_RDONLY | os.O_NONBLOCK)
            process = subprocess.Popen(
                [str(DAEMON), "--rx-fifo", str(rx), "--tx-fifo", str(tx),
                 "--ap-config", str(config), "--cert", str(cert), "--key", str(key),
                 "--ca", str(cert), "--peer-name", "aa-phone", "--bind", "127.0.0.1",
                 "--port", "0", "--timeout-ms", "10000"],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, bufsize=1,
            )
            phone_rx = -1
            try:
                self.assertIsNotNone(process.stdout)
                readable, _, _ = select.select([process.stdout], [], [], 10.0)
                self.assertTrue(readable, "probe did not report its TCP port")
                port_line = process.stdout.readline().strip()
                self.assertTrue(port_line.startswith("tcp_port="), port_line)
                port = int(port_line.split("=", 1)[1])
                phone_rx = os.open(rx, os.O_WRONLY | os.O_NONBLOCK)

                start_id, start_body = read_wpp(phone_tx)
                self.assertEqual(start_id, 1)
                expected_start = b"\x0a\x09" + b"127.0.0.1" + b"\x10" + encode_varint(port)
                self.assertEqual(start_body, expected_start)

                # Synthetic owner-reported WPP sequence; no captured values.
                write_wpp(phone_rx, 7, b"\x18\x00")  # status field 3 = 0
                write_wpp(phone_rx, 2, b"")
                info_id, info_body = read_wpp(phone_tx)
                self.assertEqual(info_id, 3)
                self.assertIn(b"TEST-ONLY", info_body)
                self.assertIn(b"testpass123", info_body)
                write_wpp(phone_rx, 6, b"\x08\x00")  # status field 1 = 0

                context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                context.load_cert_chain(str(cert), str(key))
                context.load_verify_locations(cafile=str(cert))
                context.verify_mode = ssl.CERT_REQUIRED
                with socket.create_connection(("127.0.0.1", port), timeout=10.0) as raw:
                    with context.wrap_socket(raw, server_side=True) as phone_tls:
                        phone_tls.sendall(b"synthetic-aa-tls-payload")

                stdout, stderr = process.communicate(timeout=15.0)
                self.assertEqual(process.returncode, 0, stderr or stdout)
                self.assertIn("wpp_rx_id=7", stdout)
                self.assertIn("wpp_rx_id=2", stdout)
                self.assertIn("wpp_tx_id=3", stdout)
                self.assertIn("wpp_rx_id=6", stdout)
                self.assertIn("tls=established", stdout)
                self.assertIn("tls_payload_bytes=24", stdout)
                self.assertNotIn("testpass123", stdout + stderr)
                self.assertNotIn("synthetic-aa-tls-payload", stdout + stderr)
            finally:
                if phone_rx >= 0:
                    os.close(phone_rx)
                os.close(phone_tx)
                if process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=3.0)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait(timeout=3.0)


if __name__ == "__main__":
    unittest.main()
