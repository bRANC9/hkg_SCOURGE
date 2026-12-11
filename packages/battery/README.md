# Battery app — Ioniq 5 Gen5W (260128)

A **Battery** tile on the page-2 home-screen app grid, a full-screen Battery
overlay, and a small daemon that starts/stops battery preconditioning and opens
or closes the charge door.

It follows the verified `sideload_app_poc` harness: a QML-only UI change
deployed from an `initial_root` USB stick, with backup and restore. The daemon
is a static x86-64 binary in `/rw_data/battery/`; nothing is flashed and the
updater, bootloader and partitions are untouched.

## What it shows

- Minimum battery cell temperature from I-CAN `0x2FC`
- Exterior temperature
- State of charge
- EV data publication for the AA bridge: SoC/power/target/charging/V2L/conditioning/winter/low-SOC
  are POSTed to the daemon `/ev` endpoint from the factory `AppPHEVModel` while the page is loaded; `/status` exposes the validated snapshot + age.  Pack capacity is **not** published: `AppPHEVModel.batCapacity` is a 0–20 charge-level glyph step, not kWh, so `ev_capacity_wh` stays `-1` until a real pack-capacity source exists.
- Battery heater state (Off / Preparing / Active / Requested) and battery-care
  instantaneous power (kW)
- An **Engage battery preheater** toggle
- A **Show battery preheat on dash** toggle, enabled while preheating
- An **Open/Close charge door** toggle, enabled whenever no charging cable is
  observed.  Gear/Park is advisory only for now (`0x036` is unreliable).
- Advisory notes for SoC < 20%, utility mode, vehicle-not-ready, start
  timeout, and vehicle-initiated stop
- Preheat is blocked when the minimum battery temperature is above 21 °C

## Bus split

The head unit's `can0` is **I-CAN**, not M-CAN:

| Data | Bus | Path |
|---|---|---|
| Battery temp, SoC, charge cable | I-CAN | daemon reads `0x2FC`, `0x326` |
| Gear / Park | M-CAN | QML `AppNModeModel.gearPosRightTxtImg` |
| READY, utility | M-CAN | QML `AppPHEVModel` |
| Battery-care instant power (`pwrInstantHeat` + `pwrInstantBattery`, W) | M-CAN | QML `AppPHEVModel` |
| EV SoC/target/V2L/conditioning for AA | M-CAN/QML | `AppPHEVModel` → `POST /ev` → `/status`; pack capacity source missing |
| Preheat, dash, charge-door commands | M-CAN | micom D-Bus `SetCANMicomRecv` |

`battery_daemon --sniff [seconds]` prints the IDs visible on `can0` so the bus
can be confirmed on a new vehicle.

### Optional: read the bus through `cand` instead of owning a socket

The `cand` package (`packages/cand`) is the repository's CAN gateway: it owns
the interface, decodes the whole known map and streams raw frames. This daemon
can consume that stream instead of opening its own `AF_CAN` socket:

```sh
/rw_data/battery/battery_daemon --can-source cand \
    --cand-url http://127.0.0.1:8092 --port 8088 --iface can0
```

Only the transport changes: `cand_drain()` pulls `/can/raw.txt?since=<cursor>`
(ids `2FC,326,25D,036,038,2AE,2AD,3AA,4E8`) and feeds the same `handle_frame()`
the socket path uses, so the decode, the preheat interlock and the charge-door
state machine are untouched. Default is still its own socket until the gateway
is car-validated. `/status` reports `can_source` (`socket`/`cand`),
`cand_seq`, `cand_frames`, `cand_lost` (the gateway's ring dropped frames
between two reads) and `cand_status` (`ok`/`unreachable`). A dead gateway
degrades to "no data" — the daemon keeps serving and nothing is invented.
One-shot operations (`--start`, `--status`, `--sniff`) stay on the socket.

### `can_sniff` — passive ID map (one-shot stick marker)

`payload/bin/can_sniff` is the standalone aggregator: it **listens only** (it
never transmits), keeps per-ID count / DLC / gap min-avg-max / changed-byte mask
/ last payload, and writes the report where it is told to. Drop a file named
`can_probe` at the stick root (optionally `can_probe_s` with a duration, default
30 s, max 600) and the installer runs it against `can0` and publishes
`can_probe.txt` back to the stick; the marker is consumed only on success, like
`aa_probe`. It also runs straight over SSH:

```sh
/rw_data/battery/bin/can_sniff can0 30 /tmp/can.txt && cat /tmp/can.txt
```

**From the UI**: the live-log panel has a "CAN probe 30 s" button. It posts
`POST /can/probe?seconds=30`; the daemon spawns `can_sniff` as a child (a 60 s
capture never blocks the HTTP/apply loop), copies the report to the stick as
`can_probe.txt` when one is mounted, and `/status` reports
`can_probe` (`idle|running|done|failed`), `can_probe_seconds`, `can_probe_ms`,
`can_probe_file` and `can_probe_message`. The page shows the state in the "Live
log" header. Only the **passive** tool has a button; `can_uds` transmits, so it
stays on the marker/SSH path on purpose.

The report marks every ID with the name we already decode and `UNKNOWN` for the
rest — that list is the input for new decoders.

### Identifying an unknown id: baseline → one action → diff

```sh
/rw_data/battery/bin/can_sniff can0 30 /rw_data/battery/base.txt     # parked, idle
#   ... do exactly ONE thing in the car (close a door, AC on, P -> D)  ...
/rw_data/battery/bin/can_sniff can0 30 /rw_data/battery/after.txt
/rw_data/battery/bin/can_sniff --diff /rw_data/battery/base.txt /rw_data/battery/after.txt
```

Only the ids that reacted print, e.g.

```
0x092  period 187->101 ms (-45%)  bytes 0 1 4 5  25 00 00 00 50 02 00 00 -> 31 30 00 00 40 03 00 00
NEW   0x3AA  1 frames  last: 00 00 00 00 52 00 00 00
GONE  0x41C  was 34 frames in the baseline
no change: same ids, same payloads, same periods
changed_ids=2
```

`NEW`/`GONE` catch an event frame that only exists during the action; `bytes N` names
the byte that moved; `period` catches an id that changed rate without changing
payload.  A null result (`changed_ids=0`) is a real answer too: that action does
not touch this bus. Measured on 2026-11-30 with the vehicle in READY (raw reports kept out of the
repository, `out/can-probe-20261130/` locally):

| id | period | note |
|---|---|---|
| `0x092` | ~5 Hz (187 ms avg) | payload bytes 0/1/4/5 move — unknown |
| `0x257` | exactly ~5 Hz (208 ms) | byte 3 constant in the window — unknown |
| `0x091` | ~5.2 s | byte 3 counted up 0xD3 → 0xF4 over 30 s — unknown |
| `0x258`, `0x41C` | sparse | seen in the first window only |

None of the nine IDs the daemon filters were present in those windows, while the
bus carried ~10 frames/s — so on this state "battery status" reports the last
known SoC with an honest `batt_age_ms` (it reached 17 min) instead of fresh data.

### `can_uds` — userspace ISO-TP and a guarded UDS probe

The kernel cannot help: this firmware is 4.1.27-abl and `CAN_ISOTP` only exists
from 4.10 (the extracted tree carries no `net/can` modules at all, so there is
no `isotp.ko`). `payload/bin/can_uds` therefore frames ISO-TP itself
(Single/First/Consecutive/FlowControl, 8-byte classic CAN):

```sh
/rw_data/battery/bin/can_uds --check "3E 00"          # allow-list gate, no TX
/rw_data/battery/bin/can_uds --encode "22 F1 90"      # the frames it would send
/rw_data/battery/bin/can_uds send  can0 0x7E0 0x7E8 "3E 00"
/rw_data/battery/bin/can_uds probe can0 0x7A0 0x7AF 50 "3E 00"   # who answers
```

The tool refuses every service that is not read-only — `0x27` SecurityAccess,
`0x2E` WriteDataByIdentifier, `0x31` RoutineControl, `0x2F` IOControl and
`0x11` ECUReset are rejected before a frame is built. The allow list is
`0x10`, `0x19`, `0x21`, `0x22`, `0x3E`.

Stick marker `uds_probe` (one-shot, like `can_probe`) runs the allow-list
self-check, then probes `0x7A0..0x7AF` and `0x7E0..0x7E7` with
`3E 00`/`TesterPresent` only (the safest request there is), response id
assumed to be `req+8`, 50 ms gap, and publishes `uds_probe.txt`. It needs a
**parked vehicle in P** — this is the first thing this project transmits on the
vehicle bus, so it stays opt-in and bounded.

The first run answers the open question: whether a diagnostic responder exists
on `can0` at all, and on which id pair. Only after that do the DIDs (cell
voltages/temps, SoH, capacity) make sense to look for.

## Layout

```
src/battery_daemon.c        I-CAN daemon + micom commands + HTTP/JSON API
src/Makefile                static build
artifacts/qml/...           BatteryPage.qml, BatteryTile.qml,
                            BatterySwitch.qml, QHMI_HomeScreenMain_Advanced.qml
artifacts/assets/battery/   battery_icon_n.png, battery_icon_d.png
artifacts/systemd/          battery-daemon.service
backup/...                  original 260128 Advanced QML (hash reference)
scripts/run_stuff.sh        installer
scripts/run_stuff_restore.sh
scripts/run_stuff_diag.sh
scripts/build_payload.sh
scripts/patch_advanced.py   regenerates both Advanced variants
scripts/make_icons.py
tests/test_daemon.py        vcan bench test
tests/test_installer.sh     offline install/restore/Hello-coexistence test
```

## UI placement

The Battery app is **not** a swipe page. `patch_advanced.py` adds:

1. `BatteryTile` to the app grid. It uses the shared global allocator
   (`firstEmptySlot`) and takes the next custom-tile slot after Hello, WiFi
   and/or Tweaks. The tile can therefore land on page 2 or page 3 when page
   1 is full; it is not hard-coded to page 2.
2. `BatteryPage` as a full-screen overlay at `z: 2000`, opened with
   `open()`/`close()` and gated on `AppHomeModel.isAtOtherApp` so it never
   shows while another app owns the foreground. Input is disabled while a
   system popup is showing (`sysPopupShowing`).

The overlay starts at `y: 90` and is 630 px high, so it does not draw under
the clock/status bar. Tile coordinates stay relative to `menuPageN`, which is
already below the top menu bar. See `../wifi_app/docs/UI-TILES.md` for the
general rule.

## Build

```sh
make -C src
python3 scripts/make_icons.py
# The four Advanced variants are OEM derivatives: never committed (docs/12).
# Generate them into BATTERY_VARIANT_DIR (default: the legacy
# artifacts/qml/.../HomeScreen path a checkout may still carry).
V=${BATTERY_VARIANT_DIR:-artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen}
python3 scripts/patch_advanced.py \
    base/stock/HomeScreen/QHMI_HomeScreenMain_Advanced.qml \
    "$V/QHMI_HomeScreenMain_Advanced.qml"
python3 scripts/patch_advanced.py \
    base/hello/HomeScreen/QHMI_HomeScreenMain_Advanced.qml \
    "$V/QHMI_HomeScreenMain_Advanced.hello.qml"
# .wifi / .hello_wifi are the same command over the WiFi-patched bases from
# packages/wifi (its own capture); the installer picks whichever matches the car.
sh scripts/build_payload.sh /tmp/battery_usb
```

The restore snapshot the stick carries is built from the same capture:
`BATTERY_STOCK_QML`, defaulting to the legacy `backup/AppHomeScreen/` copy and
then to `base/stock/`.

## Install

Copy `run_stuff.sh`, `payload/`, `backup/`, `backup_current/`, `manifest.md5`
and `README.txt` to the root of a FAT/exFAT stick and plug it into the head
unit. The failsafe runs the script as root within ~8 s.

The installer:

1. Verifies `manifest.md5`.
2. Detects the stock QML, Hello, WiFi, Hello+WiFi, or a previous Battery
   install, and picks the matching Advanced variant. This lets Battery be
   installed before or after WiFi without deleting the other app's tile.
3. Backs up the current Advanced QML to `/rw_data/battery/backup/<stamp>/`
   and to the USB `backup_current/`.
4. Installs the QML, icons, daemon and systemd unit. On a reinstall, a failed
   QML copy is retried after unlinking the destination (and remounting `/`
   rw if it went ro); the original `cp` error is kept in the install log.
   The daemon and the `CANService`/`dbus-monitor` helpers are stamped with
   the installer's own SMACK label (`_` in the normal USB flow). The install
   fails if the `SMACK64EXEC` readback does not match, and reports the live
   daemon label as `daemon_smack` in `run_stuff_result.txt`.  `CANService` is
   the micom sender; the vendor service only accepts CAN sends from that
   process name.  See `docs/MICOM_WHITELIST.md`.
5. Starts and enables `battery-daemon.service`.
6. Restarts `AppHomeScreen` through AppLauncher app ID 11.

Restore: copy `run_stuff_restore.sh` over `run_stuff.sh` and plug the stick in.
It restores the pre-install QML (including a Hello-patched file) and removes the
daemon, tile and service.

## Daemon API

Bound to `127.0.0.1:8088` only.

| Method | Path | Meaning |
|---|---|---|
| GET | `/status` | full JSON state |
| GET | `/health` | liveness |
| GET | `/logs?source=daemon\|install\|restore` | last 16 KB of the selected log |
| POST | `/logs/dump` | queue a log bundle to the USB stick |
| POST | `/start` | start preconditioning (micom `0x0C7`) |
| POST | `/stop` | stop preconditioning (micom `0x0C7`) |
| POST | `/dash/on` | enable synthetic `0x4ED` (micom) |
| POST | `/dash/off` | disable synthetic `0x4ED` |
| POST | `/chargedoor/open` | open the charge door (micom `0x4A2`) |
| POST | `/chargedoor/close` | close the charge door (micom `0x4A2`) |
| POST | `/chargedoor/toggle` | toggle the charge door |

The charge-door endpoints still accept a legacy `?park=1` query but ignore it.
Gear/Park is not a gate at the moment because `0x036` is unreliable; only an
observed charging cable vetoes the command.

The daemon also writes `/rw_data/battery/status.json` once per second; the QML
page falls back to that file if HTTP is unavailable. `serviceOk` (preheat
switch, door control, Save logs) means "a valid status arrived in the last 8 s",
not "the last read succeeded", so an unreadable `file://` mirror does not disable
the controls and a dead daemon does not leave them enabled. `/status` includes
`smack`, `smack_expected`, `smack_ok`, `smack_send`, `smack_monitor`,
`micom_name`, `micom_path`, `batt_b2`, `batt_b4`, `batt_age_ms` and
`temp_byte` so the privileged daemon, its helpers and the temperature source
can be verified without a shell.

### Live console and USB log dumps

On wide (1920) layouts the Battery overlay gets a **Live log** console on the
right with **Daemon** and **Install** tabs, a 2 s refresh, and a **Dump**
button.  On 1280 layouts the console is hidden; a **Save logs** button next to
Home is always available.

`battery_daemon --dump-logs [--usb DIR] [--reason TEXT]` writes
`battery_logs_<UTC>/` to the stick with the daemon/install/restore logs, the
last status, `smack_expected`, and a `state.txt` snapshot (mounts, process and
SMACK state, CAN interface, QML hashes, journal, dmesg, and a 2 s CAN sniff).
The daemon does the same in a forked child for `POST /logs/dump`.
Only the newest 5 bundles are kept.  The stick is found via `/proc/mounts`
under `/media/*` or `/run/media/*` with no filesystem-type whitelist (the car
uses Tuxera `texfat`), and is remounted rw first.

Error dumps are automatic on micom/preheat/charge-door send failures, at most
**once per 10 minutes** (the timestamp persists across daemon restarts).
Manual dumps are unlimited.  `/status` reports `dump_state`, `dump_message`
and `dump_dir`.

## Commands

All M-CAN commands go through the factory micom service:

```
dbus-send --system --type=method_call --dest=com.lge.car.micom /Can \
  com.lge.car.micom.can.SetCANMicomRecv \
  array:byte:0x00,0xc7,0x08,0x00,0x00,0x00,0x40,0x03,0x00,0x00,0x00
```

- Preheat start: `0x0C7` `00 00 00 40 03 00 00 00` ×3, then `E0 07` ×3.
- Preheat stop: `0x0C7` all zero ×3, then `E0 07` ×3.
- Dash: `0x4ED` `00 00 00 00 00 10 A0 00` at 5 Hz.
- Charge door, factory frames: open = `0x4A2` all-FF then `0x4A2` with `DF`
  in data[3]; close = `0x4A2` all-FF then `0x4A2` with `EF` in data[3]
  (from the decompiled TmsRemoteApp `EVRemoteChargeDoorOpen/Close`).
  `0x4C5` is not a door command; it belongs to the target-SoC path.
  An unknown cable state (no `0x326` on the bus) is advisory and no longer
  blocks the door.
- All micom frames are sent through `/rw_data/battery/bin/micom-send`, a
  wrapper around a copy of the vendor `dbus-send` installed as
  `/rw_data/battery/bin/CANService`.  The vendor micom only accepts CAN sends
  from a short list of process names; `dbus-send` is not on it.  See
  `docs/MICOM_WHITELIST.md`.  The wrapper also has a
  `fixed <idhi> <idlo> <start> <size> <data>` mode for
  `SetCANFixedMicomRecv`, used by Tweaks for the cluster blue-light 0x063F
  signals; the raw `micom-send <array>` interface is unchanged.
- Full WiCAN sequence mimicry: the `0x0C7` burst at 40 ms pacing plus the
  `0x4E8`/`0x4CC` cluster countdown during start and stop; without BMS
  status the start is reported as unconfirmed after the 70 s timeout (never
  assumed active); exhausted start retries end with a cleanup stop burst.
- A refused `/start`/`/stop` is shown in the UI ("Blocked: <reason>") instead
  of failing silently.
- `0x2AD` `0x00` counts as "off": a stop completes in under a second instead
  of grinding through ~50 s of retries.
- The daemon reports its build version (`ver` in `/status`, shown in the
  footer) and micom send health (`send_ok`/`send_fail`); the installer
  verifies the *running* daemon matches the payload binary and force-restarts
  a stale one (`daemon_fresh` in the result).

## Safety

- The BMS / factory setting is the authority for READY, SoC and utility mode;
  those are advisory notes, not false start blocks.
- Preheating is refused when the minimum battery temperature is above 21 °C.
- Start and stop bursts retry at most four times, then stop.
- The daemon never starts preconditioning on its own at boot.
- The charge door is refused only when a charging cable is observed; an
  unknown/stale cable state is advisory.  Gear/Park no longer blocks it while
  the `0x036` decode is unsettled.
- The charge door command is skipped when the door is already in the requested
  state, and a 500 ms cooldown prevents double taps.
- The charge-door state falls back to the commanded state when `0x3AA` is not
  visible on the bus (`door_source = "command"`).

## Test evidence

- `python3 tests/test_daemon.py` on `vcan0`: `0x2FC` b2/b4 temperature with
  transient-zero hold, micom
  `0x0C7`/`0x4ED`/`0x4A2` arrays, the charge-door cable gate (gear gate
  disabled), optimistic feedback, the send-failed path, the session-bus
  Home/Star monitor, the WiCAN sequence tests (unconfirmed timeout, cleanup stop,
  cluster display), the `/logs` tail, the manual USB dump, the error dump
  with its 10-minute rate limit, and the bus sniffer all pass.
- `sh tests/test_logdump.sh`: bundle contents/reason, pruning to five, and
  the no-USB failure all pass.
- `sh tests/test_installer.sh /tmp/battery_usb`: first install, reinstall,
  restore, Hello coexistence, and restore-after-Hello all pass.
- QML files pass the vendor Qt 5.4 `qmllint` inside the 260128 VM.
- The daemon runs on the vendor 4.1.27 kernel (`--help` verified in the VM).
- A `dbus-monitor` capture confirms the micom call carries
  `04 a2 08 ff ff ff df ff ff ff ff`.
- The `CANService`/`micom-send` helper pair is installed by `run_stuff.sh`
  from the vendor `dbus-send`; the VM validates its D-Bus message.  The micom
  whitelist itself is documented in `docs/MICOM_WHITELIST.md` and verified
  on-car with `battery_daemon --micom-check` / `--micom-test`.

## Known limitations

- `0x3AA` charge-door state is M-CAN and may be invisible on `can0`; the daemon
  then reports the commanded state.
- `0x326` byte3 bit 2 is the AC connector status. DC fast charging also sets
  the charging bit, which the daemon treats as cable present.
- The gear fallback to `0x036` only works if that frame is visible; otherwise
  the QML relies on `AppNModeModel`. The model clears its gear text after a
  gear change, so the page caches the last non-empty value.
- `0x2FC` byte 3 is not used; the factory CANService only decodes byte 2 as the
  minimum. The page shows the minimum alone.
- The page is a QML overlay inside `AppHomeScreen`, not a separate process/app
- UI standards (`docs/ui/styleguide.md`): themed background image and text
  colors (`HomeThemeHelper`, `ConstantModel`), `ConstantModel.FONT_SIZE_*`
  fonts, beep-on-release and slide-off-cancel on every control. Documented
  deviations: English-only strings (no 26-language ts infrastructure) and
  the custom switch graphic.
- The steering-wheel Home/Star key is a session-bus event, not a QML key
  event: the daemon tails `dbus-monitor` on `/tmp/session_appmgr` for
  `NotifyRequestHomeScreen` / `custom_key_value` and bumps `home_seq`, which
  closes the overlay
  ID.
- The daemon assumes `can0` is I-CAN; other interfaces can be selected with
  `--iface`.
