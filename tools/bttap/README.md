<!-- SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors -->
<!-- SPDX-License-Identifier: AGPL-3.0-only -->

# bttap — inspect the vendor Bluetooth stack

The head unit has no kernel HCI device and no BlueZ: the vendor daemon vbtd on /dev/ttyS0 owns the UART and speaks HCI itself. A laptop cannot passively monitor that phone-to-HU link with its own btmon; this tap observes H4 traffic at the vendor daemon's UART boundary.

The current field evidence gives the AA question a concrete path: the external owner reports vendor ListenSPP with RFCOMM channel 3, followed by WPP/AP setup. That differs from the repository's fixed channel-8 RFCOMM_CreateConnection experiment; the channel-8 field trial is superseded for the car path.

## Files

| File | Purpose |
|---|---|
| shim.c | Opt-in LD_PRELOAD UART tap. Records each tty read/write as a direction byte, a 4-byte little-endian length and the H4 bytes. It is not passive: it requires restarting vbtd. The WiFi package builds it against target glibc 2.25; the self-test uses host gcc. |
| hci_decode.py | Unwraps the shim's direction/length records (or accepts a raw H4 test stream), then summarizes HCI, L2CAP and RFCOMM metadata without printing application payload by default. |

## Capture (one-shot, opt-in)

The WiFi USB payload includes libbttap.so under /rw_data/wifi/bt/, installed dormant. An empty bt_tap_run marker at the USB root arms one capture. The WiFi stage consumes it before stopping/restarting vbtd, so it will not silently re-arm on later runs.

This is not passive: restarting vbtd temporarily drops Bluetooth (hands-free, media, BT CarPlay). Do this only parked, with a recovery path. A phone must reconnect while the tap is active. The run publishes bt_tap.bin to the USB root; decode on the host:

    python3 tools/bttap/hci_decode.py bt_tap.bin

The decoder separates RX (tty read) and TX (tty write) byte streams, joining consecutive syscall records per direction before H4 parsing. It handles H4 command, event, ACL, SCO and ISO packets. The --full option prints raw command/event bytes and should be used only with private captures.

## What the summary can establish

- It prints RFCOMM frame type, DLCI, derived server-channel candidate (SCN = DLCI >> 1), information length and credits where present.
- If a complete WPP record is contained in one RFCOMM UIH information field, it reports only message ID and body length. It never prints application payload or AP credentials by default.
- It does not yet reassemble L2CAP fragments, map dynamic L2CAP CIDs back to PSMs, parse SDP attributes into a verified AA UUID/channel result, or reassemble WPP messages split across RFCOMM UIH frames. It is a diagnostic summary, not proof of a complete phone-to-AA session.

## Vendor ListenSPP finding and remaining gap

Static inspection of the owner-matched EU 260128 vbtd-51 shows BrcmSpp::BrcmSppListenCmd calling BSA_DgListenInit and then BSA_DgListen. It converts the supplied UUID to the vendor tBT_UUID at request offset +0x28, copies the service name at +0x02, and receives the selected channel at +0x26. The external owner reported channel 3. This confirms that the fixed channel-8 listener is not equivalent to the vendor path.

BrcmSppEnableCmd registers BrcmSpp::BrcmSppCallback through BSA_DgEnable. The receive-data/UIPC route from that vendor callback to a local WPP responder is not established yet. Do not create a duplicate listener or replace the vendor callback based on the channel result alone; confirm the data callback ABI/path first.

## Host verification

    python3 tools/bttap/selftest.py

The self-test covers raw H4 and the exact shim record envelope, RX/TX separation, H4 packets split across read records, SCO/ISO continuation, metadata-only RFCOMM/WPP output, and truncated tap rejection. It does not restart vbtd or use a car.
