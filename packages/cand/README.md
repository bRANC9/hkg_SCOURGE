# cand — the CAN bus owner for Ioniq 5 Gen5W (260128)

One daemon owns the I-CAN interface, decodes everything we know by name, and
serves it to every QML page on `127.0.0.1:8092` (the daemon ports are a shared
contract: 8088 Battery, 8090 WiFi, 8091 Tweaks, 8092 cand, 8093 Wifi1b, 8094
Ambience, 8095 fake-engine — `tests/test_cand.py` refuses a duplicate). It is the gateway between the
car and everything we run: the readable path (named signals), the raw path
(every frame with a sequence number, so another daemon can drop its own socket)
and one gated transmit path (whitelisted ids, off by default).

Status: **offline-validated** (host replay + HTTP tests, static musl build,
AVM/AVX check, offscreen page render); **car-pending**.

## Why one daemon

Before this, the bus was read where it was needed, not where it lives:

| Reader | Opens | Decodes |
|---|---|---|
| `battery_daemon` | its own `can0` socket, 9 filters | `0x2FC`, `0x326`, `0x25D`, `0x036`, `0x038`, `0x2AE`, `0x3AA` |
| `ambient_daemon` / pages | the vendor QML models | nothing off the bus |
| `can_sniff` | one-shot capture | nothing, it only names ids |
| anything else | nothing | nothing else can see the bus at all |

That is three problems at once: each new page re-derives a byte offset from a
doc, a wrong offset is invisible until a car run, and a value that no daemon
reads is unreachable from QML. `cand` makes the bus one thing that exists:
one socket, one decode table, one snapshot, one place to fix an offset.

## What it is not

- **Not an open command broker.** Transmit is off unless `--allow-tx`, and
  then only the four command ids we already send are accepted (`0x0C7`
  preheat, `0x4E8`/`0x4CC` cluster, `0x4A2` charge door); `--tx-any` lifts
  the whitelist and says so in the log every time it is used. With
  `--tx-helper /rw_data/battery/bin/CANService` the frame goes out through the
  micom - the transport those commands were validated on, and the only one the
  micom accepts a new process name for
  (`packages/battery/docs/MICOM_WHITELIST.md`). A raw AF_CAN write is a
  different thing and is only what happens when no helper is configured.
  The preheat/charge-door *interlocks and retry state machines* still live in
  `battery_daemon`; the gateway carries frames, it does not decide them.
- **Not a DBC and not a promise.** Over half of the byte layouts in the table
  are still unvalidated. Every signal carries `guess` and every value carries
  `age_ms` + `stale`; nothing here may be trusted for a safety decision
  without a car run.
- **Not a dependency of the UI.** A page shows "unknown" when `cand` is dead
  or stale; boot order does not matter.

## Interface

The reference car enumerated I-CAN as **can1** while `packages/battery/SPEC.md`
says `can0`, and a daemon on the wrong interface looks exactly like a sleeping
bus. So the unit starts with `--iface auto`: probe `can0`, then `can1`, lock
onto the one that publishes frames, and re-probe if it goes quiet for a minute.

The daemon does **not** configure the bus. A CAN device with no bit-timing
refuses `IFF_UP` and the kernel logs `can0: bit-timing not yet defined`, so
bringing the interface up (which `can_sniff` does, being a one-shot probe) is
off by default here: `cand` waits for the vehicle stack and reports the reason
in `/status` (`iface_open`, `iface_error`). `--iface-up` is the explicit opt-in
for a bench/vcan setup, and a bitrate is never set from here.

### A missing bus is not a crash

`cand` never exits because CAN is absent, unconfigured or asleep: it serves an
empty map (`ok:false`), keeps re-probing, and every value is tagged `stale`.
So `cand.service` runs with `Restart=on-failure` + `RestartSec=10`, never a
3-second `always` loop — a restart loop could only come from a real fault
(a port it cannot bind, a missing binary), and hammering the unit three times a
second while the UI is loading is worse than the fault. A second copy that finds
`127.0.0.1:8092` already served exits **0** on purpose ("nothing to do"), and a
permanent bind error says which errno it was (`EACCES` → check the process's
SMACK label against a daemon that binds fine, e.g. `battery_daemon`).

## Endpoints (GET only)

| Path | Answer |
|---|---|
| `/health` | liveness + uptime |
| `/status` | pid, port, frames_total, unknown_frames, ids, ifaces, `rx_only:true` |
| `/can` | the snapshot (below) — what pages read |
| `/can/schema` | the decode table itself: offsets, scales, units, `guess` |
| `/can/ids[?unknown=1]` | every id on the bus, named or `UNKNOWN` |
| `/can/trace[?ms=N]` | recent frames, newest last |
| `/can/raw[?since=&limit=&ids=]` | frames after sequence `since` as JSON, `lost` set when the ring dropped some |
| `/can/raw.txt[?since=&limit=&ids=]` | the same as lines (below) — the C-consumer path |
| `POST /can/tx?id=&data=` | gated transmit: 403 unless `--allow-tx`, whitelisted ids only |

`/can` shape (one signal per known value, one entry per frame seen):

```json
{
  "ok": true, "ts_ms": 460, "stale_ms": 2000, "iface": "can1",
  "frames_total": 7, "ids": 6,
  "signals": {
    "batt.soc_pct": {"v": 62.5, "raw": 125, "unit": "%", "src": "xEV_SocDis",
                     "frame": "2FC", "age_ms": 60, "stale": false, "guess": false},
    "chrg.charging_state": {"v": 1, "raw": 1, "unit": "", "text": "charging",
                            "src": "CHRG_ChrgSta", "frame": "326",
                            "age_ms": 260, "stale": false, "guess": false}
  },
  "frames": {
    "2FC": {"name": "BMS_10 - display SoC + minimum cell temperature",
            "bus": "i-can", "dlc": 8, "count": 2, "period_ms": 300,
            "age_ms": 60, "stale": false, "data": "00 00 f7 00 00 00 00 7d",
            "signals": ["batt.soc_pct", "batt.min_temp_c", "batt.min_temp_c_gen2"]}
  }
}
```

Rules the contract guarantees:

1. A signal appears **only** when its frame was seen and long enough for its
   bits. Missing means unknown — never `0`.
2. A truncated frame does not overwrite the last good payload (one 3-byte
   `0x2FC` must not blank the 8-byte decode); staleness ages it out instead.
3. `stale` is `age_ms > --stale-ms` (default 2000). `ok` is false when no
   frame has ever arrived.
4. The output is deterministic: the same dump decodes to the same bytes, which
   is what makes the replay tests possible.

## Signals

Validated on the car (the battery daemon already acts on these):

| Signal | Frame | Layout | Vendor name |
|---|---|---|---|
| `batt.soc_pct` | `0x2FC` | byte 7 × 0.5 | `xEV_SocDis` |
| `batt.min_temp_c` | `0x2FC` | byte 2, signed °C | `m_nEVMinBattTempVal` |
| `batt.conditioning` | `0x25D` | (byte 5 >> 6) & 3 | `EV_BatteryConditioning` |
| `chrg.cable_state` | `0x326` | (byte 3 >> 2) & 3 | `CHRG_StndChrgSta` |
| `chrg.charging_state` | `0x326` | byte 4 & 3 | `CHRG_ChrgSta` |
| `vcu.gear_pos` | `0x036` | byte 4 & 0xF | `VCU_GearPosSta` |
| `vcu.ready_byte` | `0x038` | byte 0 & 0xF (0x04 = ready) | `VCU_RdySta` |
| `vcu.utility_byte` | `0x2AE` | byte 4 (0x06 = utility) | `VCU_UtilModeUsmSta` |
| `batt.precond_state` | `0x2AD` | byte 1 & 0x1F | `CF_Bms_PreCondSta` |
| `door.charge_state` | `0x3AA` | (byte 4 >> 1) & 3, 1 = open, 2 = closed | `CDM_HS_OpnClsState` |
| `door.charge_warn`, `door.charge_opt` | `0x3AA` | (byte 4 >> 4) & 3, (byte 4 >> 6) & 3 | `CDM_HS_WarnSta` |

`guess: true` (published, not to be trusted yet):

| Signal | Frame | Why it is a guess |
|---|---|---|
| `batt.min_temp_c_gen2` | `0x2FC` byte 4 | the factory `CANService` has a Gen2 variant; one car run settles which byte this pack uses |
| `vcu.gear_pos_alt` | `0x036` byte 3 & 3 | AppHomeScreen and TmsRemoteApp disagree on the gear byte |
| `veh.speed_kph` | `0x1AB` 16-bit × 0.1 | SCOURGE catalogue candidate, no validated layout |

External DBC candidates (from [Sterlingarcher2525/ioniq5-can](https://github.com/Sterlingarcher2525/ioniq5-can/blob/main/dbc/I5_with_torque_pids.dbc)) are imported as `guess:true`, never as validated vehicle facts. We only transcribed classic-CAN, little-endian signals that fit an 8-byte frame and that the current decoder can represent:

| Candidate signal | DBC frame | Candidate layout |
|---|---:|---|
| `candidate.front_motor_clutch` | `0x037` | bit 24, 1 bit |
| `candidate.brake_pedal_raw` | `0x065` | bits 40–55 |
| `candidate.throttle_raw` | `0x2B5` | byte 6 |
| `candidate.steering_wheel_heat_raw` | `0x418` | byte 2 |
| `candidate.speed_kph_435` | `0x435` | byte 7, km/h |
| seat-heat state candidates | `0x438`, `0x453`, `0x475`, `0x496` | byte 0 |

The DBC repository declares no license, so the DBC file itself is not vendored. Its Dashboard odometer is **not** our `0x226`: it claims `0x7CE`, and its Odometer start bits (87/111) are outside the declared 8-byte frame. We keep both odometer frames raw until an on-car capture confirms the correct ID/layout.
| `0x226` | CLU_02 odometer/DTE frame name only | raw payload is shown; the numeric layout is disabled until a paired capture validates it |

Frames we can name but not decode yet: `0x237`, `0x594`, `0x336`, `0x50C`,
`0x22C`, `0x041`, `0x046`, `0x42`, `0x43`, `0x169`, `0x549`, `0x168`,
`0x315`, `0x318`, `0x1A0`, `0x323`, `0x107`, `0x411`, `0x3A1`, `0x333`,
`0x334`, `0x30B`, `0x30C`, `0x30E`, `0x57F`, `0x200`, the EV-gateway
mirrors `0x55D`/`0x56D`/`0x57D`/`0x5D8` and the 29-bit GDS SOH frame
`0x1405502`. Naming them is the point: `can_sniff` can now say "BCM_01 doors"
instead of `UNKNOWN`, and `/can/ids?unknown=1` is the list of what to decode
next.

The catalogue behind all of this is `docs/05-sensors.md`; the ID names came
from the vendor map and the factory QML models, the layouts from whatever
already works (or does not) on the car.

## The raw path (what `battery_daemon` uses)

Every frame gets a monotonic `seq`. A consumer keeps a cursor and asks for
"everything after N", so it never has to hold the socket itself:

```sh
curl -s 'http://127.0.0.1:8092/can/raw.txt?since=0&ids=2FC,326&limit=200'
```

```
@seq 812          # next cursor: send this back as since=
@lost 0           # 1 means the ring overflowed between your reads
806 2FC 8 00 00 12 00 00 00 00 7d
801 326 8 00 00 00 08 01 00 00 00
```

`battery_daemon` is wired to it as an option: `--can-source cand --cand-url
http://127.0.0.1:8092` drains that stream and feeds the *same*
`handle_frame()` its socket path uses, so the decode, the preheat interlock and
the charge-door state machine are unchanged; only the transport moves. Default
is still its own socket until the gateway is car-validated. `/status` reports
`can_source`, `cand_seq`, `cand_frames`, `cand_lost` and `cand_status`
(`ok`/`unreachable`), and an unreachable gateway degrades to "no data"
instead of killing the daemon.

## Transmit (gated)

```sh
cand --allow-tx --tx-helper /rw_data/battery/bin/CANService        # micom path
curl -s -X POST 'http://127.0.0.1:8092/can/tx?id=0C7&data=00,00,00,40,03,00,00,00'
# {"ok":true,"tx":{"id":"0C7","dlc":8,"data":"00 00 00 40 03 00 00 00",
#                  "backend":"micom","why":"battery preheat burst (WiCAN sequence)","count":1}}
```

Without `--tx-helper` the frame is written to the AF_CAN socket instead, which
is **not** the same thing: the micom path (`SetCANMicomRecv`) is what the
existing commands were validated on, and a raw write skips it. Startup and
every send say which backend was used.

## Simulator: develop a page without a car

```sh
cand --replay packages/cand/tests/fixtures/parked_cable.txt --serve --port 8092
```

Serves a captured dump on the normal endpoints with the timestamps rebased onto
"now", so `age_ms`/`stale` behave like the real thing. That is how the QML
client and any new page can be built and checked on a desk, and how the raw and
TX paths are tested end to end.

## The monitor page and the SCOURGE app hub

A **CAN monitor** tile appears in the OEM home grid when there is a free cell;
it opens the full-screen monitor overlay with four views over the same daemon.
Independently, the installer adds a **SCOURGE apps** page at the end of the
AppHomeScreen carousel. It uses OEM-style tiles and the native horizontal
carousel gesture. The CAN tile opens the same monitor overlay, so it remains
reachable even when all three OEM grid pages are full. When the registry exceeds
the visible grid capacity, the installer adds another native carousel page
(page 5, then 6, etc.) with the next tile group; there is no nested pager, arrow
stepper or vertical scroll.

| Tab | Shows |
|---|---|
| **Signals** | every decoded value: name, value + unit, enum label, age, and a `guess` badge where the layout is unvalidated |
| **Frames** | every known id: rate, period, frame count and the last payload in hex |
| **Trace** | the raw stream, newest last, 500 ms polling from `/can/raw.txt?since=`; decoded ids blue, unknown amber |
| **Unknown** | `/can/ids?unknown=1` — the decode backlog, with count/period/last payload |

The **SCOURGE apps** launcher occupies carousel page 4 and may extend to pages
5/6 as the installed app registry needs. Its CAN tile opens this monitor as an
overlay. The registry also lists installed Battery, Wi-Fi, Phone Projection,
Tweaks, Ambient, Fake Engine, Reboot and Wi-Fi 1B pages. It checks component
availability without starting the app or requiring a running CAN daemon.

It is **read-only**: the page never touches the transmit path, so a wrong click
cannot move the car. Open a tab, do exactly one thing in the car, and watch
which id moves — that is the workflow this page exists for.

The page is built from the shared component set (`packages/common/qml`):
`STheme` for colours and sizes, `SCard` for the table panels, `SLabel` /
`SStatusLine` for text, `SButton` for the tabs and Home. No inline hex colours,
no hand-rolled buttons — `tests/test_qml_monitor.py` fails the build if either
creeps back in.

Offscreen check (no car, no daemon — the page accepts a canned snapshot through
`applyStatus(doc)`, the same seam `BatteryPage` uses):

```sh
python3 tools/qmlrender/render.py --only cand --out "$PWD/out/cand-render"
python3 tools/qmlrender/render.py --only scourge_apps --out "$PWD/out/scourge-apps-render"
# RENDER .../CanPage-1280x720.png grabbed=true
# RENDER .../ScourgeAppsPage-1280x720.png grabbed=true
# OVERFLOW 1280x720 count=0
```

### Capacity: the installer adds the page it needs

The Advanced home has **exactly three grid pages** (`AllMenuPage1..3Display`;
`totalPagesNormalMode` is C++-owned and no fourth page is created by itself).
The shared allocator is `firstEmptySlot(N)` = "the N-th **free** cell across
those pages", and when the free cells run out it returns `null`, at which point
every custom tile hides itself (`docs/ui/ux-patterns.md` §3). A tile therefore
cannot be guaranteed.

So the installer does not rely on a free cell: it adds a **SCOURGE apps** hub
carousel page (mode B in `docs/ui/deployment-modes.md`) and places package tiles
in its OEM-shaped grid. Add a registry object to
`ScourgeAppsRegistry.qml`: `{id,title,detail,glyph,signalIcon,page}`. The page
path is loaded generically and must expose `open()` plus `goHome()`; installers
copy the page QML next to the registry. Each carousel page uses OEM 306×249
tiles; when a page's grid fills, the model adds another real AppHomeScreen page.
Users swipe the factory carousel to reach pages 4, 5, 6, etc.

The page-count patch uses `totalPageCount = totalPagesNormalMode + 1 + scourgeHubPageCount`, appends one hub `Component` per tile page to every `getModelList()` branch, and drives `homepage.model`, the indicator width/`Repeater`, `displayMargin*` and the two `goHistorypage()` clamps from that count.
`totalPagesNormalMode`/`numberPage` are never touched; the precedent is
on-car (the swipe-era Battery build ran five pages).

`scripts/card_page.sh` (pure shell + sed: no awk, no python on the unit) makes
that change with the same safety rails as the injection — **all-or-nothing
anchors** (each expected line must appear exactly once, or nothing is written),
verification, brace-balance check, sibling temp + rename, and a backup that
`restore.sh` reverts byte-exactly. On a firmware whose home file does not match
the anchors it reports `card=unavailable` and leaves the file alone; the tile
remains the entry point. Opt out entirely with a `no_card` file at the stick
root (`card=skipped`).

`cand_result.txt` reports both facts: `ord=<N>` (the free cell the tile claims,
i.e. `tile=needs N+1 free grid cell(s)`) and `card=added|already|unavailable|skipped`.

### Install / restore of the UI

`scripts/run_stuff.sh` (the USB stage):

1. verifies the manifest, copies the daemon to `/rw_data/cand/cand`;
2. copies `CanPage.qml`, `ScourgeAppsPage.qml`, `CanTile.qml`,
   `SCanModel.qml` and the shared component set into
   `/app/share/AppHomeScreen/qml_eco3.0` through `install_io.sh`
   (remount rw → copy → verify → restore ro);
3. takes a restore point (`/rw_data/cand/backup/<stamp>`) **before** touching
   the live Advanced file;
4. injects one CAN tile block per OEM grid page (shared `firstEmptySlot`)
   and patches the Advanced carousel so page 4 hosts `ScourgeAppsPage` instead
   of the direct-monitor card; the hub uses horizontally snapped OEM-style tile
   pages, and the CAN tile opens `CanPage` as an overlay;
5. skips all of that when `CAND_PAGE_260128` is already in the file, clears the
   QML caches, and restarts the service.

A failed page append fails the stage (`FAIL qml_page_injection_failed`) instead
of reporting OK with a tile pointing at nothing. The card patcher also migrates
an older `CAND_CARD_260128` direct-monitor page to the horizontally paged hub in place.
Before the live file is
touched the stage verifies that the whole file set it is about to reference is
actually installed (`CanPage`, `CanTile`, `SCanModel` and the shared
`STheme…SStatusLine` set): a missing component would otherwise produce a tile
that AppHomeScreen cannot resolve — invisible, with nothing on screen and
nothing in the log to explain it (`FAIL qml_files_missing:…`). The result line says
`ui=restart-required`: no package here restarts `AppHomeScreen`, so the tile
shows after the next UI restart or reboot.

`scripts/run_stuff_restore.sh` stops and removes the service and the four
cand-only QML files (CanPage, ScourgeAppsPage, CanTile, SCanModel), and **takes
the injected blocks back out by marker** (looping, because one
tile block exists per grid page) before the files go — removing the files alone
would leave a dangling `CanPage` reference and the home screen would not load.
A whole-file `--revert` is deliberately not used: it would also drop the
battery/wifi/tweaks injections.

Both scripts are exercised end to end on the host against a fake rootfs
(`INSTALL_IO_ROOT`/`INSTALL_IO_MOUNTS`, the seam
`packages/common/test_install_io.py` uses) by `tests/test_installer.py`:
install → idempotent re-install → restore → the Advanced file is byte-identical
to the original.

## Using it from QML

```qml
import QtQuick 2.0
import "component"

SCanModel { id: can }          // polls /can at 1 Hz, falls back to can.json

Text {
    // value() returns the fallback when the signal is absent or stale
    text: can.isFresh("batt.min_temp_c")
          ? can.value("batt.min_temp_c", 0).toFixed(0) + " C"
          : "n/a"
}
```

`SCanModel.qml` is installed next to the other shared components
(`component/SCanModel.qml`) and ships with this package.

## Host testing (no car, no CAN device)

```sh
cd packages/cand/src && make            # static musl, x86-64 baseline
python3 -m unittest packages/cand/tests/test_cand.py

# decode a captured dump through the real path
cand --replay tests/fixtures/parked_cable.txt --at 460
cand --replay /tmp/dump.txt --mode ids      # what is on the bus, named
cand --replay /tmp/dump.txt --mode schema   # the table, as JSON
```

A dump line is `@<ms> <id> <b0..b7>` (id > 0x7FF means extended, `#` starts a
comment). Missing timestamps advance 10 ms per frame, so a dump without timing
still produces a deterministic snapshot.

## Install

```sh
sh packages/cand/scripts/build_payload.sh packages/cand/out/usb
```

…then either select `cand` in `packages/compose.sh` (it is registered in
`AVAILABLE` and in the build/stage lists), or run `run_stuff.sh` from the
stick. It installs `/rw_data/cand/cand`, `cand.service`, the monitor page +
tile and the QML client, and `restore.sh` removes exactly those again.

## Open questions

- Which interface is I-CAN on a given unit: `auto` guesses by watching for
  frames. Worth pinning once a car reports `/status`.
- Should the pages read HTTP or the `can.json` file first? Today HTTP, file as
  fallback (the WiFi lesson: one source makes a dead daemon look like a dead
  page).
- Message rates: a real bus is ~1000 frames/s, which this event loop handles,
  but the per-frame trace (512 entries) and the 1 Hz snapshot are sized for
  dashboards, not for a black box recorder.
- The next decode targets, in order of usefulness: `0x168`/`0x315` (doors,
  for the charge-door gate), `0x1AB` (speed, for a sleep heuristic),
  `0x3A1` (TPMS), `0x30B`/`0x57F` (charge state during AC/DC).
