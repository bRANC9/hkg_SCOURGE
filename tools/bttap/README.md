<!-- SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors -->
<!-- SPDX-License-Identifier: AGPL-3.0-only -->

# bttap - looking at the vendor Bluetooth stack on the wire

The head unit has **no kernel HCI device** (no `/sys/class/bluetooth` entry) and
**no BlueZ**: the vendor daemon `vbtd -d /dev/ttyS0 -p /tmp/bt_patchram.hcd`
owns the UART and speaks HCI itself, carrying the phone HFP/A2DP profiles and the
Bluetooth leg of the wireless CarPlay handshake.  That is why BlueZ cannot simply
be installed there: it would have to take `ttyS0` away from `vbtd`
(`docs/22-aa-core.md`, "Why BlueZ is not shipped to the head unit").

The open question for wireless Android Auto is whether that same stack can carry
**one more RFCOMM channel** with the AA UUID.  This directory answers it by
watching the wire instead of guessing.

## What is here

| File | What it does |
|---|---|
| `shim.c` | `LD_PRELOAD` UART tap: records every `read`/`write` on the tty. It is not passive: it requires restarting `vbtd`. The WiFi package builds it against the target glibc 2.25 with `build_target.py`; the self-test uses host `gcc`. |
| `hci_decode.py` | Decodes an H4 stream down to HCI packets, L2CAP channels and RFCOMM frames (dlci, SABM/UA/DM/DISC/UIH, length and credits). |

## Tapping on the unit (one-shot, opt-in)

The WiFi USB payload includes `libbttap.so` under `/rw_data/wifi/bt/`; it is installed dormant. To attach it for one diagnostic run, create an empty `bt_tap_run` file at the USB root before plugging the stick. The WiFi stage consumes this marker before it stops/restarts `vbtd`, so a later install will not re-arm the tap accidentally.

This is not a passive HCI monitor: it replaces the running vendor daemon with the same command line under `LD_PRELOAD`. Bluetooth may be unavailable while `vbtd` is restarting, and the shim remains attached until a normal reboot. Only do this parked, with a recovery path available. A phone must reconnect while the tap is active; otherwise the capture can be empty.

At the end of the WiFi stage, the current `/rw_data/wifi/bt/tap.bin` snapshot is copied to `bt_tap.bin` at the USB root. If you make the phone interaction after that copy, run the WiFi stage once more (the marker was consumed) to publish the later capture, then reboot to restore the stock daemon. Decode it on the host:

    python3 tools/bttap/hci_decode.py bt_tap.bin --full

## What the decode tells you

- If the tap shows **L2CAP cid 0x0041+ carrying RFCOMM frames**, the stack does
  carry a serial profile.  Then the question becomes whether it accepts *our* SDP
  record and a new DLCI: the same tap can be extended to inject frames on that
  link from user space, which is the "export RFCOMM" path.
- If the tap shows **no RFCOMM at all** (only HFP AT/AV/C traffic), the stack is
  closed to us and the bridge board (route B) remains the only wireless-AA path.
- SDP traffic shows up as L2CAP cid 0x0001 (signalling) and PSM 0x0003 service
  records; with `--full` the decoder prints the raw bodies, so a record can be
  matched against the AA UUID used by `packages/aa` (`aa_btboot`).

## The next step: an active plugin, not a wider tap

The tap answered its question the hard way (`docs/22-aa-core.md` §5b): the head
unit has **no kernel Bluetooth stack at all** — no `bluetooth`/`l2cap`/`rfcomm`/
`hci_uart` module in `dmesg`, no `/lib/modules/*/kernel/net/bluetooth` on the
image, and `/sys/class/bluetooth` never appears — because `vbtd` *is* the stack
on `/dev/ttyS0`. There is nothing to load and nothing to attach.

What `vbtd-51` does have is a **server-side API, exported** (`nm -D`: all `T`):

| Export | Use for Android Auto |
|---|---|
| `SDP_CreateRecord` | a record handle for the AA service |
| `SDP_AddServiceClassIdList` | the AA UUID **alone** (no SPP UUID, or the phone answers `invalid length for discovery attribute`) |
| `SDP_AddAttribute` | protocol descriptor list (L2CAP + RFCOMM channel 8), service name, browse group |
| `RFCOMM_CreateConnection` | the listening dlci the phone connects to |

So the shim grows a second job: after `vbtd` initialises, `dlsym(RTLD_DEFAULT,
…)` those four, publish the record, accept the connection, and hand the RFCOMM
byte stream to `aa_btboot` in the musl AA daemon over an `AF_UNIX` socket.

Three rules, because this code runs **inside a vendor daemon**: no protocol code
in the plugin (the five-stage bootstrap stays in the tested musl side), no
allocation or blocking in the vendor callbacks, and the record must be removable
— the whole thing stays opt-in (start `vbtd` without `LD_PRELOAD` to revert).
The tap shim itself is built against the target rootfs `libc-2.25.so` and
`libdl-2.25.so` by `tools/bttap/build_target.py`; it must load into the vendor
`vbtd` process. An active plugin that calls vendor exports and runs vendor
callbacks needs the same **glibc 2.25** ABI (`packages/wifi1b/scripts/build_carplay_native.py`
is the reference for that linker setup).

## What it costs, and how the dump comes home

Attaching the tap is **not** observation-only: the stage stops `vbtd` and starts
it again under `LD_PRELOAD`, so the car has **no Bluetooth for the duration** —
no hands-free telephony, no phone audio, no Bluetooth CarPlay. It starts only
when the stick carries the one-shot `bt_tap_run` marker; the WiFi stage consumes
it before attaching, so later installs do not restart `vbtd` under the tap again.
Do it parked, and note that the tap records only what happens while it is attached:
a *phone has to pair or connect during the capture*, otherwise there is nothing to
decode. Reboot after capture to restore the stock `vbtd` process.

The run publishes the recording back to the stick as `bt_tap.bin` next to
`aa_probe.txt` (`packages/wifi/scripts/run_stuff.sh`, end-of-install report
copy), so decoding is:

    python3 tools/bttap/hci_decode.py bt_tap.bin --full

## Testing the decoder without a car

    python3 tools/bttap/selftest.py

It builds a synthetic H4 stream (command, event, L2CAP signalling, RFCOMM UIH)
and asserts that the decoder reports the RFCOMM frame with its dlci and length.
