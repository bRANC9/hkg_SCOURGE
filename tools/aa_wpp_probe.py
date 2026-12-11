#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Fake-phone RFCOMM/WPP probe for the SCOURGE wireless-AA bootstrap.

The head unit sends id 1 (WifiStartRequest), the phone answers id 7
(WifiStartResponse), asks id 2 (WifiInfoRequest) and reads id 3
(WifiInfoResponse).  This only exercises the Bluetooth bootstrap; a full
Android Auto session still needs a real AA phone role.
"""
from __future__ import annotations

import argparse
import socket
import sys

AA_CHANNEL = 8


def frame(message_id: int, body: bytes = b"") -> bytes:
    # The bootstrap defaults to length-includes-message-id (2 + body).
    return (len(body) + 2).to_bytes(2, "big") + message_id.to_bytes(2, "big") + body


def read_exact(sock: socket.socket, count: int) -> bytes:
    data = b""
    while len(data) < count:
        chunk = sock.recv(count - len(data))
        if not chunk:
            raise EOFError("RFCOMM closed")
        data += chunk
    return data


def read_frame(sock: socket.socket) -> tuple[int, bytes]:
    header = read_exact(sock, 4)
    length = int.from_bytes(header[:2], "big")
    message_id = int.from_bytes(header[2:], "big")
    body_len = length - 2
    if body_len < 0 or body_len > 1024:
        raise ValueError(f"bad WPP length {length}")
    return message_id, read_exact(sock, body_len)


def read_varint(body: bytes, at: int = 0) -> tuple[int, int]:
    value = 0
    shift = 0
    while at < len(body):
        byte = body[at]
        at += 1
        value |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return value, at
        shift += 7
        if shift > 63:
            break
    raise ValueError("truncated varint")


def fields(body: bytes) -> dict[int, object]:
    result: dict[int, object] = {}
    at = 0
    while at < len(body):
        key, at = read_varint(body, at)
        number, wire = key >> 3, key & 7
        if wire == 0:
            value, at = read_varint(body, at)
        elif wire == 2:
            size, at = read_varint(body, at)
            value = body[at:at + size]
            at += size
        else:
            raise ValueError(f"unsupported protobuf wire type {wire}")
        result[number] = value
    return result


def text(value: object) -> str:
    return value.decode("utf-8", "replace") if isinstance(value, bytes) else str(value)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mac", help="head-unit Bluetooth address, e.g. 28:0F:EB:02:21:8A")
    parser.add_argument("--channel", type=int, default=AA_CHANNEL)
    parser.add_argument("--timeout", type=float, default=15.0)
    args = parser.parse_args()

    sock = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
    sock.settimeout(args.timeout)
    print(f"connecting {args.mac} RFCOMM channel {args.channel} ...")
    sock.connect((args.mac, args.channel))
    print("connected; waiting for WifiStartRequest (id 1)")

    message_id, body = read_frame(sock)
    print(f"<- id={message_id} body={body.hex()}")
    if message_id != 1:
        print("not a WifiStartRequest; stopping", file=sys.stderr)
        return 2
    start = fields(body)
    print(f"   endpoint {text(start.get(1, '?'))}:{start.get(2, '?')}")

    sock.sendall(frame(7, b"\x08\x00"))  # WifiStartResponse: status 0
    sock.sendall(frame(2))                # WifiInfoRequest: empty
    print("-> id=7 status=0; id=2 info request")

    message_id, body = read_frame(sock)
    print(f"<- id={message_id} body={body.hex()}")
    if message_id != 3:
        print("expected WifiInfoResponse (id 3); stopping", file=sys.stderr)
        return 3
    info = fields(body)
    print("   SSID:", text(info.get(1, "?")))
    print("   KEY :", text(info.get(2, "?")))
    print("   BSSID:", text(info.get(3, "?")))
    print("   security:", info.get(4, "?"), "ap_type:", info.get(5, "?"))
    print("bootstrap complete; join the SSID above and continue with the AA TLS client")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
