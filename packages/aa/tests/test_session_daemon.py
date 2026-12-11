#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Exercise the opt-in AA session daemon with a real TLS MemoryBIO phone."""
from __future__ import annotations

import select
import shutil
import signal
import socket
import ssl
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def recv_exact(sock: socket.socket, size: int) -> bytes:
    data = bytearray()
    while len(data) < size:
        part = sock.recv(size - len(data))
        if not part:
            raise AssertionError("daemon closed the TCP stream early")
        data.extend(part)
    return bytes(data)


def read_frame(sock: socket.socket) -> tuple[int, int, bytes]:
    header = recv_exact(sock, 4)
    channel, flags = header[0], header[1]
    size = int.from_bytes(header[2:4], "big")
    body = recv_exact(sock, size)
    return channel, flags, body


def frame(channel: int, payload: bytes, encrypted: bool = False) -> bytes:
    if len(payload) > 0xFFFF:
        raise ValueError("test frame too large")
    flags = 0x0B if encrypted else 0x03
    return bytes((channel, flags)) + len(payload).to_bytes(2, "big") + payload


def read_varint(data: bytes, offset: int) -> tuple[int, int]:
    value = 0
    shift = 0
    while offset < len(data) and shift < 70:
        byte = data[offset]
        offset += 1
        value |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return value, offset
        shift += 7
    raise AssertionError("invalid protobuf varint")


def protobuf_fields(data: bytes) -> list[tuple[int, int, int | bytes]]:
    fields: list[tuple[int, int, int | bytes]] = []
    offset = 0
    while offset < len(data):
        tag, offset = read_varint(data, offset)
        number, wire = tag >> 3, tag & 7
        if wire == 0:
            value, offset = read_varint(data, offset)
        elif wire == 1:
            if offset + 8 > len(data):
                raise AssertionError("truncated fixed64")
            value = data[offset:offset + 8]
            offset += 8
        elif wire == 2:
            length, offset = read_varint(data, offset)
            if offset + length > len(data):
                raise AssertionError("truncated length-delimited field")
            value = data[offset:offset + length]
            offset += length
        elif wire == 5:
            if offset + 4 > len(data):
                raise AssertionError("truncated fixed32")
            value = data[offset:offset + 4]
            offset += 4
        else:
            raise AssertionError(f"unsupported protobuf wire type {wire}")
        fields.append((number, wire, value))
    return fields


def ev_energy_values(payload: bytes) -> tuple[int, int]:
    assert payload[:2] == b"\x80\x03", payload.hex()
    model = next(value for number, wire, value in protobuf_fields(payload[2:])
                 if number == 23 and wire == 2)
    battery = next(value for number, wire, value in protobuf_fields(model)
                   if number == 1 and wire == 2)
    remaining_msg = next(value for number, wire, value in protobuf_fields(battery)
                         if number == 3 and wire == 2)
    capacity_msg = next(value for number, wire, value in protobuf_fields(battery)
                        if number == 4 and wire == 2)
    remaining = next(value for number, wire, value in protobuf_fields(remaining_msg)
                     if number == 1 and wire == 0)
    capacity = next(value for number, wire, value in protobuf_fields(capacity_msg)
                    if number == 1 and wire == 0)
    return int(remaining), int(capacity)


def tls_write(tls: ssl.SSLObject, outgoing: ssl.MemoryBIO, payload: bytes) -> bytes:
    written = tls.write(payload)
    if written != len(payload):
        raise AssertionError(f"short TLS write: {written}/{len(payload)}")
    result = outgoing.read()
    if not result:
        raise AssertionError("TLS write produced no ciphertext")
    return result


def tls_read(tls: ssl.SSLObject, incoming: ssl.MemoryBIO, ciphertext: bytes) -> bytes:
    incoming.write(ciphertext)
    try:
        return tls.read(65536)
    except ssl.SSLWantReadError as exc:
        raise AssertionError("complete fake-phone TLS record yielded no plaintext") from exc


def build_certificates(openssl: str, temp: Path) -> tuple[Path, Path]:
    cert = temp / "phone-test-cert.pem"
    key = temp / "phone-test-key.pem"
    config = temp / "openssl-test.cnf"
    config.write_text(
        "[req]\n"
        "prompt = no\n"
        "distinguished_name = dn\n"
        "x509_extensions = v3_req\n"
        "default_md = sha256\n"
        "[dn]\n"
        "CN = aa-phone\n"
        "[v3_req]\n"
        "basicConstraints = critical,CA:TRUE\n"
        "keyUsage = critical,digitalSignature,keyEncipherment,keyCertSign\n"
        "extendedKeyUsage = serverAuth,clientAuth\n"
        "subjectAltName = DNS:aa-phone\n"
    )
    subprocess.run(
        [openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
         "-config", str(config), "-keyout", str(key), "-out", str(cert)],
        check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=30,
    )
    return cert, key


def read_line(process: subprocess.Popen[str], timeout: float = 15.0) -> str:
    if process.stdout is None:
        raise AssertionError("daemon stdout is unavailable")
    readable, _, _ = select.select([process.stdout], [], [], timeout)
    if not readable:
        raise AssertionError("timed out waiting for daemon status")
    return process.stdout.readline().strip()


def verify_aasdk_compat_cli(binary: Path, cert: Path, key: Path) -> None:
    process = subprocess.Popen(
        [str(binary), "--aasdk-compat", "--bind", "127.0.0.1", "--port", "0",
         "--cert", str(cert), "--key", str(key)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
    )
    try:
        line = read_line(process)
        if not line.startswith("port="):
            raise AssertionError(f"AASDK compatibility options rejected: {line!r}")
    finally:
        if process.poll() is None:
            process.send_signal(signal.SIGTERM)
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
    if process.returncode != 0:
        error = process.stderr.read() if process.stderr is not None else ""
        raise AssertionError(f"AASDK compatibility daemon exited {process.returncode}: {error}")


def main() -> int:
    openssl = shutil.which("openssl")
    make = shutil.which("make")
    if openssl is None or make is None:
        print("aa_sessiond: SKIP (openssl CLI or make unavailable)")
        return 0

    subprocess.run([make, "-C", str(ROOT), "aa_sessiond"], check=True, timeout=300)
    binary = ROOT / "aa_sessiond"
    with tempfile.TemporaryDirectory(prefix="aa-session-daemon-") as temp_name:
        temp = Path(temp_name)
        cert, key = build_certificates(openssl, temp)
        verify_aasdk_compat_cli(binary, cert, key)
        battery_status = temp / "battery-status.json"
        battery_status.write_text(
            '{"ev_valid":true,"ev_soc_permille":500,"ev_capacity_wh":80000}'
        )
        process = subprocess.Popen(
            [str(binary), "--bind", "127.0.0.1", "--port", "0", "--ca", str(cert),
             "--cert", str(cert), "--key", str(key), "--peer-name", "aa-phone",
             "--vehicle-status", str(battery_status), "--vehicle-profile",
             "ioniq5-2021-lr-rwd", "--profile-verified"],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        try:
            line = read_line(process)
            if not line.startswith("port="):
                raise AssertionError(f"daemon failed before listening: {line!r}")
            port = int(line.split("=", 1)[1])

            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.minimum_version = ssl.TLSVersion.TLSv1_2
            context.maximum_version = ssl.TLSVersion.TLSv1_2
            context.load_cert_chain(str(cert), str(key))
            context.load_verify_locations(cafile=str(cert))
            context.verify_mode = ssl.CERT_REQUIRED
            incoming = ssl.MemoryBIO()
            outgoing = ssl.MemoryBIO()
            tls = context.wrap_bio(incoming, outgoing, server_side=True)

            with socket.create_connection(("127.0.0.1", port), timeout=10) as phone:
                phone.settimeout(10)
                channel, flags, payload = read_frame(phone)
                assert channel == 0 and not flags & 0x08, (channel, flags)
                assert payload == bytes.fromhex("000100010000"), payload.hex()

                phone.sendall(frame(0, bytes.fromhex("0002000100000000")))
                tls_ready = False
                for _ in range(8):
                    channel, flags, payload = read_frame(phone)
                    assert channel == 0 and not flags & 0x08, (channel, flags)
                    assert payload[:2] == b"\x00\x03", payload[:8].hex()
                    incoming.write(payload[2:])
                    try:
                        tls.do_handshake()
                        tls_ready = True
                    except (ssl.SSLWantReadError, ssl.SSLWantWriteError):
                        pass
                    server_flight = outgoing.read()
                    if server_flight:
                        phone.sendall(frame(0, b"\x00\x03" + server_flight))
                    if tls_ready:
                        break
                assert tls_ready and tls.version() == "TLSv1.2", tls.version()

                channel, flags, payload = read_frame(phone)
                assert channel == 0 and not flags & 0x08, (channel, flags)
                assert payload[:2] == b"\x00\x04", payload.hex()

                request = bytes.fromhex("0005220550686f6e65")
                phone.sendall(frame(0, tls_write(tls, outgoing, request), encrypted=True))
                channel, flags, ciphertext = read_frame(phone)
                assert channel == 0 and flags & 0x08, (channel, flags)
                discovery = tls_read(tls, incoming, ciphertext)
                assert discovery[:2] == b"\x00\x06", discovery.hex()

                phone.sendall(frame(2, tls_write(tls, outgoing,
                                                 bytes.fromhex("000708001002")), encrypted=True))
                channel, flags, ciphertext = read_frame(phone)
                assert channel == 2 and flags & 0x08, (channel, flags)
                opened = tls_read(tls, incoming, ciphertext)
                assert opened == bytes.fromhex("00080800"), opened.hex()

                phone.sendall(frame(2, tls_write(tls, outgoing,
                                                 bytes.fromhex("8001081710e807")), encrypted=True))
                channel, flags, ciphertext = read_frame(phone)
                assert channel == 2 and flags & 0x08, (channel, flags)
                started = tls_read(tls, incoming, ciphertext)
                assert started == bytes.fromhex("80020800"), started.hex()

                channel, flags, ciphertext = read_frame(phone)
                assert channel == 2 and flags & 0x08, (channel, flags)
                initial_ev = tls_read(tls, incoming, ciphertext)
                assert ev_energy_values(initial_ev) == (40000, 80000), initial_ev.hex()

                battery_status.write_text(
                    '{"ev_valid":true,"ev_soc_permille":600,"ev_capacity_wh":80000}'
                )
                channel, flags, ciphertext = read_frame(phone)
                assert channel == 2 and flags & 0x08, (channel, flags)
                refreshed_ev = tls_read(tls, incoming, ciphertext)
                assert ev_energy_values(refreshed_ev) == (48000, 80000), refreshed_ev.hex()

                battery_status.write_text(
                    '{"ev_valid":false,"ev_soc_permille":600,"ev_capacity_wh":80000}'
                )
                phone.settimeout(1.6)
                try:
                    read_frame(phone)
                    raise AssertionError("stale Battery status was published to the phone")
                except socket.timeout:
                    pass
                phone.settimeout(10)

            result = read_line(process)
            assert "session=peer_closed" in result and "state=ready" in result, result
            print("aa_sessiond: real TLS + AA startup checks passed")
        finally:
            if process.poll() is None:
                process.send_signal(signal.SIGTERM)
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
