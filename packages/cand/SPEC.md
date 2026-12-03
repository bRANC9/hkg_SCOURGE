# SPEC — cand (CAN bus owner) for Ioniq 5 Gen5W (260128)

## 1. Target

| Item | Value |
|---|---|
| Vehicle | Hyundai Ioniq 5 Gen5W (LG/Velix head unit), EU |
| Firmware | `NE_E.EUR.S5W_L.001.001.260128` |
| Platform | x86-64 Linux (Atom-class, SSE4.2), musl static binary |
| Bus | I-CAN on `can0` **or** `can1` (the reference car used `can1`); never configured from here — no bitrate, no `IFF_UP` unless `--iface-up` |
| Service | `cand.service`, `127.0.0.1:8092`, `--iface auto` |
| Deployment | `initial_root` USB failsafe (`run_stuff.sh` as root) |

## 2. Goals

1. One process owns the I-CAN socket and decodes the whole known map
   (`src/can_decode.c`), so no page re-derives a byte offset.
2. Every value is published with `age_ms`, `stale` and `guess`; a missing
   signal is missing, never `0`.
3. The interface that carries I-CAN is discovered (`--iface auto`), not
   assumed: a wrong `--iface` looks identical to a sleeping bus.
4. Unknown ids are named where we can and reported where we cannot
   (`/can/ids?unknown=1` is the decode backlog).
5. The whole decode + JSON path is testable on the host from a frame dump
   (`--replay`), so a table change is verified before a car run.
6. The raw path is a first-class API: `/can/raw(.txt)?since=` streams every
   frame with a monotonic seq, so another daemon can consume the bus without
   opening its own socket (`battery_daemon --can-source cand`) and can tell
   when it lost frames instead of silently skipping them.
7. Transmit exists but is a gate, not a broker: `--allow-tx` plus a whitelist
   of the four command ids we already send, routed through the micom helper
   when one is configured. `--tx-any` is the deliberate, logged override.
8. The bus is inspectable on the car itself: a read-only **CAN monitor** overlay
   shows signals, frame rates, the live raw trace and the undecoded ids, using the
   shared component set.
9. The installer adds one or more **SCOURGE apps** carousel pages (mode B). The
   central ScourgeAppsRegistry.qml holds tile metadata and each app page path;
   the hub loads pages generically through Loader (page contract: open() +
   goHome()). OEM-size tile grids fill native carousel pages, so one full grid
   adds another AppHomeScreen page. Navigation is the factory horizontal swipe,
   with no nested pager or up/down scroll. The patch is anchors-all-or-nothing,
   verified, balanced, backed up and restored byte-exactly. It migrates earlier
   card versions; a foreign Advanced file reports card=unavailable without
   modifying it, and no_card opts out.

## 3. Non-goals

- **No unlocked TX, no interlocks.** Transmit is off by default and limited to
  the whitelisted command ids. The decision logic (preheat sequence, door
  arming, retries, confirmations) stays in the daemon that owns it; the
  gateway carries frames, it does not decide them.
- No `battery_daemon` behaviour change in this step. Its `--can-source cand`
  mode swaps only the transport (same `handle_frame()`, same state machines)
  and stays opt-in until `cand` is car-validated; the intended end state is
  `cand` as the only socket owner, with battery's interlocks reading the raw
  stream and sending through the gated TX path.
- No separate signed AppLauncher process: the tile registry and Loader live
  inside AppHomeScreen; app pages load in-process rather than starting an
  independent application process.
- No DBC generation, no dbc file format, no dynamic table from disk (yet:
  a `/rw_data/cand/signals.override` file is the obvious next step once the
  static table has survived a car run).
- No firmware, updater, bootloader or partition changes.

## 4. Interface

```
cand [--iface can0[,can1]|auto|none] [--port 8092] [--status-file path]
     [--stale-ms N] [--allow-tx [--tx-any] [--tx-helper /path/CANService]]
     [--verbose]
cand --replay <frames.txt> [--at <ms>] [--mode snapshot|ids|schema|trace]
cand --replay <frames.txt> --serve [--port 8092]     # no-car simulator
```

`--iface none` serves an empty map: it is what the HTTP tests use and what a
unit without a CAN bus looks like (`/health` still answers, `/can` says
`ok:false`).

## 5. Decode table

`can_signal` rows: `id, ext, start (payload bit, LSB0 Intel order), len, sign,
guess, scale, offset, decimals, name, src, unit, labels`. Byte-aligned
symbols are `start = byte*8, len = 8`. `guess = true` marks a layout that is
not validated on the car; it is published (a guess you can see beats a value
you cannot) but tagged.

Frame floor: a frame shorter than the frame's `dlc_min` is dropped instead of
overwriting the last good payload, because the snapshot would otherwise lose
every byte-aligned signal on one truncated frame.

## 6. Acceptance

| Check | Where |
|---|---|
| Known frames decode to physical values | `tests/test_cand.py::test_known_frames_decode_to_physical_values` |
| Absent frame ⇒ absent signal (not 0) | `::test_absent_frame_is_absent_not_zero` |
| Truncated frame keeps the good payload | `::test_truncated_frame_does_not_wipe_the_good_one` |
| Staleness is per signal | `::test_staleness_is_reported_per_signal` |
| Unknown ids named UNKNOWN, known named | `::test_idmap_names_known_frames_and_marks_the_rest_unknown` |
| Schema keys unique, `guess` honest | `::test_schema_is_the_contract_the_pages_read` |
| Deterministic replay | `::test_replay_is_deterministic` |
| No bus ⇒ `/health` ok, `/can` ok:false | `CandHttp::test_health_and_empty_snapshot` |
| Never transmits | `CandHttp::test_never_transmits` |
| Status file for the QML fallback | `CandHttp::test_status_file_exists_for_the_qml_fallback` |
| TX off by default (403) | `CandHttp::test_transmit_is_off_by_default` |
| Raw stream: cursor, ordering, no replay | `CandGateway::test_raw_stream_carries_a_cursor_and_every_frame` |
| Raw stream: id filter | `CandGateway::test_raw_stream_filters_by_id` |
| Raw stream: `lost` on ring overflow | `CandGateway::test_raw_lost_flag_when_the_consumer_fell_behind` |
| Whitelisted TX reaches the micom helper with the exact argv | `CandGateway::test_whitelisted_frame_goes_through_the_micom_helper` |
| Unlisted id refused | `CandGateway::test_unlisted_id_is_refused` |
| battery reads the gateway instead of a socket | `packages/battery/tests/test_can_source.py` (7 tests) |
| Monitor page: overlay hooks, input shield, idempotent injection | `packages/cand/tests/test_qml_monitor.py` |
| Monitor page is read-only and uses the shared components only | `::MonitorPage::test_page_is_read_only`, `::test_page_uses_the_shared_component_base` |
| Monitor page renders with no item outside the page (1280/1920) | `tools/qmlrender/render.py --only cand` |
| Installer injects tile+page into a stand-in Advanced file, is idempotent, and restore returns the file byte-identical | `packages/cand/tests/test_installer.py` (fake rootfs, real stage scripts) |
| A read-only window during injection is retried, a permanent one fails the stage, and the live file is never left half-written | `::RemountRace` in the same file |
| External DBC candidates are visibly marked guess; odometer is raw-only | `CandReplay::test_external_dbc_rows_are_candidate_guesses`, `::test_unvalidated_odometer_stays_raw_not_a_physical_value` |
| A missing/unconfigured bus keeps the daemon serving and reports `iface_error` | `CandCrashLoop::test_missing_interface_keeps_serving_and_reports_why` |
| A second copy exits 0 (no restart loop), and the unit is not `Restart=always/3s` | `CandCrashLoop::test_a_second_copy_exits_zero_instead_of_crashing`, `::test_the_unit_is_not_a_three_second_restart_loop` |
| The page patch adds a carousel page, migrates the previous direct CAN card, is idempotent, refuses a foreign home file, and reverts byte-exactly | `packages/cand/tests/test_card_page.py` |
| The stage reports `card=added` and restore `card=reverted` | `packages/cand/tests/test_installer.py` |

Car validation still owed: interface selection, every `guess` row, the real
frame rate, and whether a page's 1 Hz poll leaves the UI smooth while the bus
is busy.
