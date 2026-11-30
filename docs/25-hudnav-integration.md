# 25 — HUD Nav integration

## Decision

Integrate PR #7 as a **fetched-only reference plus first-party patch series**.
Do not copy upstream C/shell/QML source into tracked paths. The pin lives in
`config/third_party.lock`; `scripts/00_fetch_third_party.sh --only hudnav`
verifies it; `packages/hudnav/scripts/prepare.sh` creates the ignored work tree
and applies `packages/hudnav/patches/*.patch`.

There is **no region fork**. The AU 260319 package is reference data, not a
different hardware family. Commands and normalization stay shared; firmware
identity, hashes, signatures and symbols come from the target profile.

## Cluster protocol reconciliation

The upstream PR carries an AU CAN backend using 0x4CC/0x63E/0x4E8. This repo
already has a measured Gen5W cluster codec for the same AppProjection build:
MICOM 0x115 turn, 0x123 bar and 0x1E7 destination, with TP 0x49B text
(`packages/aa/src/aa_cluster.c`, docs/22). A deployable HUD Nav build therefore
uses `hn_output_cluster` (` --cluster`), which compiles the repo codec and emits
only 0x115/0x123 through the CANService helper. The upstream 0x4CC backend stays
compiled only as an explicit reference path (`--can`).

Unsupported normalized maneuvers, destination ETA and street text fail closed
rather than borrowing an unmeasured frame. Guidance on/off is state-only because
no measured guidance frame exists in the repo codec.

## Landed in this checkpoint

- Pinned upstream `734dd8b2564decd0df7a07de29c6c7f10fbf3d40`; HUD Nav package
  archive sha256 `0fc47ec068a6b29453407ee90777fcb7ed91f8b5a23d9a851f57c31ac570a575`.
- Safety patch: complete CarPlay patched-frame writes, verified runtime rollback,
  native-owner/monitor-loss clear, complete persistent uninstall/recovery.
- Profile patch: explicit `PROFILE` for deployable builds, generated
  `target.env`/`firmware.sha256`, no AU pin fallback, baseline `-march=x86-64`.
- Cluster patch: normalized maneuver carried through `hn_native`, repo 0x115/0x123
  adapter, fixed-vector tests, CANService-only transport.
- `make -C packages/hudnav test` and integration/package-shape checks.

## Projection+ checkpoint

- Projection+ is also fetched-only and patched in `packages/projection/`.
- Its build requires an explicit captured car QML base and target identity; the
  installer compares that identity with HUD Nav `target.env` before writing.
- Static baseline-x86-64 daemon, API tests, fake-root installer/restore tests and
  target-mismatch tests pass offline.
- No region fork: the page and settings contract are shared; only the car base
  and firmware identity differ.

## Deliberately not landed

- `packages/compose.sh` registration/order-independence.
- EU `260128` or `260820` HUD Nav profiles.
- Destination/ETA, street text, roundabout/exits/on-ramp cluster vectors.
- Any on-car activation, CAN transmit or USB write.

## Next gates

1. Extract the target stock `AppProjection`, `iAP2Service-2.0`,
   `liblinux-head-unit.so`, `libreceiver-lib.so`, `AppLauncher.sh` and
   `carplay_iAP2.service`; derive and review a profile with `port_check.py`.
2. Build with that profile and verify every runtime pin against the target.
3. VM loader/binding proof on the vendor kernel, with stock controls.
4. Parked read-only capture, then `diag`, then `dry`; confirm real AA and
   CarPlay events, ownership changes and cluster frames.
5. Only after owner sign-off: parked TX, short drive, soak and recovery proof.
6. Integrate Projection+ and the combo installer after the backend is proven.

## Checked here

- `make -C packages/hudnav test`: pass; stock-file and root-only tests skipped
  explicitly where prerequisites were absent.
- `make -C packages/projection test`: pass; real-car artifact test skips without
  `PROJECTION_BASE`.
- Scoped `leaks`/`spdx` on changed integration files: clean.
- Full `spdx`, `oem`, `refs`, `ignore`, `git diff --check`: clean.
- Full-tree `leaks` remains blocked by pre-existing WiFi findings outside this
  change; they were not edited or suppressed.
