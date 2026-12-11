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
- EU `260820` HUD Nav profile. (EU `260128` landed 2026-12-11, see below.)
- Destination/ETA, street text, roundabout/exits/on-ramp cluster vectors.
- Any on-car activation, CAN transmit or USB write.

## EU 260128 profile (2026-12-11)

- Derived with the fetched `port_check.py` against the owner's extracted EU
  `260128` rootfs (`packages/hudnav/scripts/derive-eu-profile.sh`): 36 OK /
  1 MISSING (receiver build tag) / 4 reference-DIFF (the EU stock hashes
themselves, cross-checked against the repo pins) / 1 EXPECTED-ABSENT.
All required CarPlay signatures and AA symbols unique-match; the AA
symbol offsets are identical to AU. The EU receiver-lib is the same
  projectionprotocol 0.6.9-r3 / receiver-lib 1.5 generation; its build tag
is `260121101627` (17 hits, like AU's tag on AU) instead of AU's
`260312102711` (0 hits on EU) — accepted in the derivation script.
- Car kit built with the profile (`work/hudnav-eu260128/car-kit`, ignored):
static `hudnavd`/`hudnavd-diag`, `aa_shim.so`/`cp_hook.so` at
GLIBC_2.14 or below, `target.env` pins = the EU stock hashes.
Verdict stays **needs-review** until the parked-car gates below. Host smoke
with the EU-profile `aa_shim.so`: the upstream self-gate suite
(`tests/test_aa_gate.py`, 10 checks) and the AA nav probe (15 checks)
pass against the EU shim.
- VM loader proof (2026-12-11): in a disposable vendor-kernel QEMU guest
(`tools/vm/probes/hudnav-vm-loader.sh`, run `1797009519387487170`) the EU
`aa_shim.so`, preloaded via AppLauncher's environment, mapped into the
stock AppProjection which stayed alive — `HUDNAV_VM_LOADER_OK`. Loader/
binding only; no AA session or cluster TX validated.
- External cross-check (2026-12-11): `LocalPaperAI/addioCable-HyundaiCarplay`
(IONIQ 6/Inster, same 260128) reports working CarPlay cluster+HUD TbT via
its LIVI-based `iap2bt` replaying cluster frames; its patched `vbtd-51`
hashes to the same `7be16555…` as our tap (same lineage). Protocol facts
worth reusing: AppProjection's cluster path is `E_CLUSTER_OP_STATE` /
`sendClusterDataProgress` / `LgDBus_CANTPSendMsg` fed by its own iAP2,
and the capture surface is D-Bus `com.lge.car.micom.can` (+ ihu/cem/audio)
and `com.lge.hkmc.avn.appprojection` — the parked-car `diag` gate should
capture exactly those while wired CarPlay/AA plays (their
`scripts/capture-cluster.sh` pattern). Facts only; no code copied
(GPL/LIVI boundary, see the publishing rule). Our own capture probe:
`packages/hudnav/scripts/capture-cluster-bus.sh`.
- Spot test (prepared 2026-12-11, needs the parked car):
  `packages/hudnav/scripts/cluster-spot-test.sh --yes-tx` sends the four
  2D candidates (turn right/straight, bar, destination) one at a time via
  the battery package's whitelisted `micom-send`; the owner watches the
  cluster/HUD and reports which candidate number shows. Frames come from
  the tracked `tools/aa/cluster_spot.c` printer over the repo codec; a
  static musl build sits in the car kit. If nothing shows, the variant is
  likely 3gen and the capture decides the backend.
- Capture UI (2026-12-11): the Projection page gained a Navi capture card
  (`Capture + gyári navi` starts both captures then opens the factory
  navigation app; `Mentés USB-re` stops and copies the logs to
  `hud-capture_<stamp>/` on the stick) backed by wifi-daemon endpoints
  (`/hud-capture/start|stop|status|save`, tools in `/rw_data/hudnav/`).
  Installer staging of the capture tools into `/rw_data/hudnav/` is still
  pending; the owner's car has them staged manually.
- Cluster variant warning (2026-12-11, same source): the IONIQ 5/6 cluster
is the `3gen` family (`0x4CC`/`0x4E8`/`0x6E7`, the ids in docs/34), while
the `0x115`/`0x123`/`0x1E7`/`0x49B` codec in this repo matches the `2D`
cluster (Inster). Which variant the owner's IONIQ 5 actually carries must
be settled by the diag capture before any TX: if it is 3gen, the deployable
backend needs the 0x4CC-family layout derived (docs/34 §4.2), not the
`--cluster` backend alone.

## Next gates

1. ~~Derive EU 260128 profile~~ (done 2026-12-11, above) and build with it.
2. ~~VM loader/binding proof~~ (done 2026-12-11, above).
3. Parked read-only capture, then `diag`, then `dry`; confirm real AA and
   CarPlay events, ownership changes and cluster frames.
4. Only after owner sign-off: parked TX, short drive, soak and recovery proof.
5. Integrate Projection+ and the combo installer after the backend is proven.

## Checked here

- `make -C packages/hudnav test`: pass; stock-file and root-only tests skipped
  explicitly where prerequisites were absent.
- `make -C packages/projection test`: pass; real-car artifact test skips without
  `PROJECTION_BASE`.
- Scoped `leaks`/`spdx` on changed integration files: clean.
- Full `spdx`, `oem`, `refs`, `ignore`, `git diff --check`: clean.
- Full-tree `leaks` remains blocked by pre-existing WiFi findings outside this
  change; they were not edited or suppressed.
