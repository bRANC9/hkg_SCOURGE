# HUD Nav integration (fetched reference + SCOURGE patches)

**Status: offline-tested WIP. No car activation, no USB payload, no CAN transmit.**

This package integrates the useful parts of
[nickles-lee/hkg_SCOURGE#7](https://github.com/nickles-lee/hkg_SCOURGE/pull/7)
without vendoring its source. The upstream commit is fetched into ignored
`third_party/`, verified by commit and archive hash, copied into ignored `work/`,
and patched there. Tracked files are only the fetch pin, SCOURGE patch series,
build/test wrappers and this documentation.

There is **no region lock**. The AU `260319` profile is reference data for host
tests. A deployable build selects a firmware profile derived from the actual
stock binaries. Hashes, signatures and symbols are firmware-specific, but the
cluster protocol is evidence-selected: this repo uses its measured MICOM
0x115/0x123 codec, not the upstream PR's AU 0x4CC frames.

## What is integrated

- AA and CarPlay turn/distance normalization, motion/glide state machine and a
  repo-codec cluster backend (`0x115` turn, `0x123` bar).
- Firmware-profile generated C constants, runtime `target.env` and
  `firmware.sha256`.
- Boot-before-services bind-mount activation design, diagnostic/dry/TX ladder,
  recovery and boot/store guards.
- Local safety fixes:
  - CarPlay patched Identify writes finish the whole frame; a short write is
    never reported as success.
  - Runtime call-site rollback is verified; wrappers pass through if patch
    activation is incomplete.
  - Native-navigation takeover and loss of the AppManager feed clear projection
    guidance once before the daemon goes silent.
  - Uninstall/recovery remove persistent units and both session overlays.
  - Unsupported maneuvers and destination/text output fail closed; no unmeasured
    AU frame is borrowed.
- Baseline x86-64 code generation and target-glibc checks.

## Build / test

`make -C packages/hudnav test` fetches the pinned reference, applies all patches,
builds with the host compiler, runs the upstream offline suite and verifies the
reference kit shape. Tests use `HUDNAV_REFERENCE_BUILD=1`; that artifact is not
deployable.

A deployable build needs an explicit profile from the target's own stock files:

`PROFILE=profiles/<firmware-id>.json sh work/hudnav/patched/scripts/make-car-kit.sh out/car-kit`

Derive the profile with the fetched `tools/port_check.py` per `PORTING.md`.
`HUDNAV_TARGET_ID` is optional: when supplied it must equal the profile identity.
The generated `target.env` carries the actual stock hashes; runtime scripts do
not fall back to AU pins. `hudnav-run.sh` starts the daemon with `--cluster`, so
the deployable path uses the measured repo codec; `--can` is reference-only.

## Validation boundary

- Host/offline suite: green, including malformed-input, handoff/clear, rollback,
  short-write, profile-gate and recovery tests.
- Stock-file acceptance test skips when no decrypted target rootfs is available.
- Root-only installer/preload tests skip when run unprivileged.
- EU `260128` profile derived and car kit built (2026-12-11,
  `scripts/derive-eu-profile.sh`, kit in ignored `work/hudnav-eu260128/car-kit`);
  verdict needs-review. No EU `260820` profile yet.
- VM loader proof passed for the EU `aa_shim.so` (2026-12-11, vendor-kernel
  guest). Parked-car diag/dry/TX still pending; the capture probe is
  `scripts/capture-cluster-bus.sh`.
- Projection+ has a separate fetched-only package under `packages/projection/`;
  `compose.sh` integration is still pending.

See `docs/25-hudnav-integration.md` for the decision and next gates.
