# External Ioniq 5 mods share — integration notes

Source reviewed: the owner's `~/Downloads/ioniq5-mods-share` (cleaned share copy, dated 2026-12-01), especially README, iap2-bridge README, and owner-menu runbook. This is a second Gen5W_L implementation, not code already integrated here. Treat claims as source-reported, not independently reproduced. Do not copy binaries, firmware inputs, secrets, or deploy scripts into this repository.

## What the share contains

- **Wireless CarPlay:** Rust iAP2-over-Bluetooth bootstrap bridge, runtime patch to the stock Bluetooth daemon, Wi-Fi AP and factory `AppProjection` receiver. Source README reports a cold-start car test (2026-11-28) with media audio, Siri, calls and start-at-boot. A direct user report clarifies that their `cpr` standalone receiver does not work (video and audio are dead); they use the bridge with the stock receiver. Treat `cpr` as an experiment/spare, not the integration target. The share also documents an audio-quality issue after outbound calls and unfinished cluster/HUD directions / Apple Maps EV routing. A frozen known-good build is identified in that project docs; do not assume the current working tree is that build.
- **Owner menu:** QML menu modification and local helper service, with controls for CarPlay, preconditioning, camera capture, startup confirmation, favorite-button action, Wi-Fi/SSH, USB scripts and logs. Installer runs as root on an already-rooted unit. Its stated runtime bind-mount approach is reversible on reboot, but deployment still has operational risk.
- **Preconditioning / SSH:** available as menu features. The share script uses `0x4ED` navigation metadata and `0x0C7` station-event pulses via direct UART; the repository battery daemon currently uses a different WiCAN-derived sequence, which the owner reports does not work on their car. This makes the external sequence the next candidate to investigate, not yet a safe drop-in: its direct-UART transport, interlocks, and actual firmware compatibility still need deliberate validation. SSH is privileged access; never import configured credentials.
- **TBT/HUD:** separate HUD shims and bridge logic are included. The source describes one on-car HUD shim test, while turn guidance itself has reported dropped/garbled output and remains open. Do not label TBT complete based on the feature list.

## Integration guidance

1. **Design evidence, not drop-in implementation.** Our AA work is an existing message-level bridge and wireless work is in `packages/wifi1b`; compare protocol boundaries, lifecycle, diagnostics and failure handling before porting. Preserve ongoing work.
2. **CarPlay:** compare bootstrap and AP lifecycle with our SPP/bootstrap and Wi-Fi packages; record only verified protocol details. Preserve the requirement to advertise both CarPlay and Android Auto. Do not transplant firmware-specific media shims without matching binary hashes and licensing review.
3. **Navigation/TBT:** use HUD findings as test cases against existing AA navigation/CAN work. Keep AA metadata parsing, vehicle-side MICOM/CAN formatting, and display arbitration separate. Validate factory-process integration and sender whitelist constraints before changing code.
4. **Preconditioning:** map the UI concept onto battery/CAN services only after reviewing safety guards, authorization and car-state checks. A QML button or CAN identifier alone is not sufficient justification to trigger an action.
5. **Root menu / SSH / USB installer:** study UX and reversibility, but do not import a root SSH server, keys, or root-run arbitrary USB execution. Our install/update threat model and least-privilege model take precedence.
6. **Evidence labels:** distinguish source-documented, VM/desk-tested and independently car-tested behavior. Record firmware build/hash, artifact revision, test date and known failures for every claim.

## Next safe steps

- Cross-reference with `docs/22-aa-core.md`, `docs/30-vbtd-aa-bootstrap.md`, `packages/wifi1b/`, `packages/aa/`, `packages/cand/` and `packages/battery/`.
- Select one bounded comparison at a time (protocol/lifecycle docs first, then tests); avoid bulk code import.
- Before adopting code, inspect its license and firmware-specific dependencies. The share says its iAP2 bridge is GPL-3.0-or-later / built on LIVI; review all component licenses independently.

The source path is machine-local and intentionally not a build dependency. The share copy omits generated bundles, firmware inputs and owner credentials.

## What may be taken from it (position, 2026-12-03)

Three different things, three different answers:

| What | Can we use it? | Why |
|---|---|---|
| **Protocol facts** (frame ids, the two micom wire forms, "route start sends `0x0C7 (2,3)`, which is the preheat request", the HUD frames the factory nav writes, the fact that `micommanager` ignores `SetCANMicomRecv` from dbus) | **Yes** — already did | Facts are not copyrightable; the implementation stays ours (`docs/34`, `battery_daemon.c`'s `0x4ED`/`0x0C7` bytes, `micom_tap.c`) |
| **Their own code** (`owner-menu/*.sh`, `hudnav/*.sh`, the Rust bridge) | **Not as a copy today** | the bridge is **GPL-3.0-or-later** (built on LIVI) and the glue scripts carry **no licence statement at all**; nothing may enter this AGPL-3.0 repo without a cleared licence |
| **OEM material** (`firmware-inputs/`, the `libhudshim.so` binary embedded in `hud_shim.sh`, CAN/micom captures) | **No, never tracked** | Hyundai/LG copyright — `policy_check oem` blocks it; a binary with no source cannot be audited either |

If their code is ever wanted, the path is: clear the licence with the author (or accept
GPL-3.0), land it under `third_party/` with a `third_party.lock` sha256 pin, never put
our SPDX header on it, and keep `policy_check refs/leaks/oem` green.  Bulk import is
not a shortcut: the value in this share is the *experience* (which id does what, why
the cluster arrow blinks, which bus the micom actually listens to), and that part is
already written down.
