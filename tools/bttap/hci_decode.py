#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Decode a tapped HCI stream (H4 framing) down to L2CAP and RFCOMM.

Why: the head unit has no BlueZ and no kernel HCI device - the vendor daemon
(vbtd) owns /dev/ttyS0 and speaks HCI itself.  To learn whether its stack can
carry an Android Auto RFCOMM channel, we have to look at the wire.  This decoder
turns a tap of that wire (see README.md) into a readable list: HCI events, ACL
frames, L2CAP channels (signalling 0x0001, SDP 0x0003, RFCOMM 0x0003 PSM 0x0003)
and RFCOMM frames (SABM/UA/DM/DISC/UIH with DLCI and credits).

usage: hci_decode.py <tap.bin> [--full]
"""
import sys

H4 = {1: "CMD", 2: "ACL", 3: "SCO", 4: "EVT", 5: "ISO"}
RFCOMM_PSM = 0x0003


def rfcomm_summary(payload: bytes):
    if len(payload) < 4:
        return None
    addr, ctrl = payload[0], payload[1]
    dlci = addr >> 2
    base_ctrl = ctrl & ~0x10  # ignore the poll/final bit
    kinds = {0x2F: "SABM", 0x63: "UA", 0x0F: "DM", 0x43: "DISC", 0xEF: "UIH"}
    kind = kinds.get(base_ctrl)
    if kind is None:
        return None
    out = f"RFCOMM dlci={dlci} scn={dlci >> 1} {kind}"
    if kind != "UIH":
        return out

    length_field = payload[2]
    if length_field & 1:
        info_len = length_field >> 1
        header_len = 3
    else:
        if len(payload) < 5:
            return out + " truncated-length"
        info_len = (length_field >> 1) | (payload[3] << 7)
        header_len = 4
    credits = None
    if ctrl & 0x10 and dlci != 0:
        if len(payload) <= header_len:
            return out + " truncated-credit"
        credits = payload[header_len]
        header_len += 1
    if len(payload) < header_len + info_len:
        return out + f" truncated-info need={info_len}"
    info = payload[header_len:header_len + info_len]
    out += f" len={info_len}"
    if credits is not None:
        out += f" credits={credits}"

    # WPP records are [body length BE16][message ID BE16][body]. Report only
    # complete record IDs and lengths; never print application bytes.
    offset = 0
    records = []
    while len(info) - offset >= 4:
        body_len = int.from_bytes(info[offset:offset + 2], "big")
        message_id = int.from_bytes(info[offset + 2:offset + 4], "big")
        end = offset + 4 + body_len
        if end > len(info):
            break
        records.append(f"0x{message_id:04x}:{body_len}")
        offset = end
    if records:
        out += " wpp=" + ",".join(records)
    if offset < len(info) and len(info) - offset < 4:
        out += f" wpp_partial={len(info) - offset}B"
    return out


def l2cap_summary(acl: bytes) -> str:
    if len(acl) < 4:
        return "l2cap: short"
    dlen = int.from_bytes(acl[0:2], "little")
    cid = int.from_bytes(acl[2:4], "little")
    body = acl[4:4 + dlen]
    if cid == 0x0001:
        return "L2CAP signalling (SDP/RFCOMM setup happens here)"
    if cid >= 0x0040:
        rfcomm = rfcomm_summary(body)
        if rfcomm is not None:
            return f"L2CAP cid=0x{cid:04x} " + rfcomm
    return f"L2CAP cid=0x{cid:04x} len={dlen}"


def parse_tap_records(data: bytes):
    """Return direction-separated H4 byte streams for the shim's record format.

    Each syscall record is: '<' (tty read) or '>' (tty write), uint32 LE
    payload length, then the H4 bytes.  Separating directions is important:
    UART reads and writes are independent byte streams and may split packets.
    """
    if not data or data[:1] not in (b"<", b">"):
        return None
    streams = {b"<": bytearray(), b">": bytearray()}
    counts = {b"<": 0, b">": 0}
    offset = 0
    while offset < len(data):
        if len(data) - offset < 5:
            raise ValueError(f"truncated tap header at byte {offset}")
        direction = data[offset:offset + 1]
        if direction not in streams:
            raise ValueError(f"invalid tap direction 0x{direction[0]:02x} at byte {offset}")
        size = int.from_bytes(data[offset + 1:offset + 5], "little")
        offset += 5
        if size == 0:
            raise ValueError(f"empty tap record at byte {offset - 5}")
        if size > len(data) - offset:
            raise ValueError(f"truncated tap payload at byte {offset}: need {size}, have {len(data) - offset}")
        streams[direction].extend(data[offset:offset + size])
        counts[direction] += 1
        offset += size
    return streams, counts


def decode_h4(data: bytes, full: bool, direction: str = ""):
    counts = {}
    at, n = 0, 0
    prefix = f"{direction} " if direction else ""
    while at + 1 < len(data):
        kind = data[at]
        name = H4.get(kind, f"0x{kind:02x}")
        at += 1
        if kind == 1:      # command: opcode(2) len(1) body
            if at + 3 > len(data):
                break
            op = int.from_bytes(data[at:at + 2], "little")
            ln = data[at + 2]
            body = data[at + 3:at + 3 + ln]
            if len(body) != ln:
                break
            at += 3 + ln
            counts["cmd"] = counts.get("cmd", 0) + 1
            if full:
                print(f"  {prefix}CMD  opcode=0x{op:04x} len={ln} {body.hex()}")
        elif kind == 2:    # ACL: handle+flags(2) len(2) body
            if at + 4 > len(data):
                break
            handle = int.from_bytes(data[at:at + 2], "little")
            ln = int.from_bytes(data[at + 2:at + 4], "little")
            body = data[at + 4:at + 4 + ln]
            if len(body) != ln:
                break
            at += 4 + ln
            counts["acl"] = counts.get("acl", 0) + 1
            if full:
                print(f"  {prefix}ACL  handle=0x{handle & 0x0fff:03x} pb={(handle >> 12) & 3} "
                      f"len={ln} :: {l2cap_summary(body)}")
            else:
                summary = l2cap_summary(body)
                if "signalling" in summary:
                    counts["l2cap_signalling"] = counts.get("l2cap_signalling", 0) + 1
                    print(f"  {prefix}{summary}")
                elif summary.startswith("L2CAP cid") and "RFCOMM" in summary:
                    counts["rfcomm"] = counts.get("rfcomm", 0) + 1
                    print(f"  {prefix}{summary}")
        elif kind == 3:    # SCO: handle+flags(2) len(1) body
            if at + 3 > len(data):
                break
            handle = int.from_bytes(data[at:at + 2], "little")
            ln = data[at + 2]
            if at + 3 + ln > len(data):
                break
            at += 3 + ln
            counts["sco"] = counts.get("sco", 0) + 1
            if full:
                print(f"  {prefix}SCO handle=0x{handle & 0x0fff:03x} len={ln}")
        elif kind == 4:    # event: code(1) len(1) body
            if at + 2 > len(data):
                break
            code = data[at]
            ln = data[at + 1]
            body = data[at + 2:at + 2 + ln]
            if len(body) != ln:
                break
            at += 2 + ln
            counts["evt"] = counts.get("evt", 0) + 1
            if code == 0x3E and body:
                counts["le_meta"] = counts.get("le_meta", 0) + 1
            if full:
                print(f"  {prefix}EVT  0x{code:02x} len={ln} {body.hex()}")
        elif kind == 5:    # ISO: handle+flags(2) length(2) body
            if at + 4 > len(data):
                break
            handle = int.from_bytes(data[at:at + 2], "little")
            ln = int.from_bytes(data[at + 2:at + 4], "little") & 0x3fff
            if at + 4 + ln > len(data):
                break
            at += 4 + ln
            counts["iso"] = counts.get("iso", 0) + 1
            if full:
                print(f"  {prefix}ISO handle=0x{handle & 0x0fff:03x} len={ln}")
        else:
            break
        n += 1
    if at != len(data):
        print(f"  {prefix}incomplete H4 tail: {len(data) - at} byte(s)")
    return n, counts


def decode(path: str, full: bool) -> int:
    try:
        data = open(path, "rb").read()
    except OSError as error:
        print(f"cannot read {path}: {error}", file=sys.stderr)
        return 2
    if not data:
        print(f"{path} is empty: the tap was attached but nothing crossed it", file=sys.stderr)
        return 2
    try:
        tap = parse_tap_records(data)
    except ValueError as error:
        print(f"invalid tap stream: {error}", file=sys.stderr)
        return 2
    if tap is None:
        streams = [("", data)]
    else:
        tap_streams, record_counts = tap
        streams = [("RX", bytes(tap_streams[b"<"])), ("TX", bytes(tap_streams[b">"]))]
        print(f"tap records: RX={record_counts[b'<']} TX={record_counts[b'>']}")
    total, combined = 0, {}
    for direction, stream in streams:
        if not stream:
            continue
        count, counts = decode_h4(stream, full, direction)
        total += count
        for key, value in counts.items():
            combined[key] = combined.get(key, 0) + value
    print(f"decoded {total} H4 packets: {combined}")
    if combined.get("acl") and not combined.get("rfcomm"):
        print("no RFCOMM seen: the stack is not carrying a serial profile in this tap")
    return 0


if __name__ == "__main__":
    if len(sys.argv) < 2 or sys.argv[1] in ("-h", "--help"):
        print(__doc__)
        sys.exit(0 if len(sys.argv) > 1 else 2)
    sys.exit(decode(sys.argv[1], "--full" in sys.argv))
