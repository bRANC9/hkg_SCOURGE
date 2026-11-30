# Projection+ integration (fetched reference + SCOURGE patches)

**Status: offline-tested WIP. No car install, no AppHomeScreen restart, no USB write.**

Projection+ is the home-screen settings/status page for HUD Nav. Its upstream
source is fetched from the same pinned commit as the HUD Nav backend and patched
in ignored `work/projection/`. Tracked files contain only the fetch pin, local
patch, build/test wrappers and documentation.

There is no region fork. A deployable build must name the actual car's captured
QML base and firmware identity. The installer compares that identity with
`/rw_data/hudnav/target.env` and refuses a mismatch before writing anything.

## Integrated

- Native-style Projection+ page/tile patch generator with strict anchors,
  base-hash verification and idempotency checks.
- Static baseline-x86-64 settings daemon and systemd unit.
- Target identity read from HUD Nav `target.env`; reference profiles are
  explicitly non-deployable.
- Payload `projection_target.env` carried through staging, installation and
  restore.
- Fake-root installer/restore tests, daemon API tests and target-mismatch tests.

## Build / test

`make -C packages/projection test` fetches and patches the reference, builds the
daemon, runs API/artifact/installer tests and verifies the integration policy.
The artifact test skips when no real car base is supplied.

A deployable artifact build requires the owner's own captured base:

`PROJECTION_BASE=/path/to/car/base PROJECTION_TARGET_ID=<firmware-id> python3 work/projection/patched/scripts/build_artifacts.py`

Then stage with:

`PROJECTION_COMMON_DIR=packages/common sh work/projection/patched/scripts/stage_payload.sh work/projection/patched/build work/projection/patched/build/usb`

The generated payload still must not be installed until the HUD Nav backend has
passed target-profile, VM and parked read-only/diag validation.

## Known boundaries

- The upstream UI assumes the owner's Tweaks/WiFi/Reboot-patched base; it is not
  yet order-independent with `compose.sh`.
- The daemon is loopback-only but has no authentication token yet.
- `restore_stock` disables HUD Nav switches; it is not a full uninstall.
- No EU QML base, VM loader proof or car UI validation is present in this
  checkout.

See `docs/25-hudnav-integration.md`.
