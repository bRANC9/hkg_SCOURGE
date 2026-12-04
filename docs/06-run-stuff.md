# 06 — The run_stuff failsafe and package authoring

The failsafe is the "standing door" the TOCTOU opens: a tiny systemd
service that, on every boot, watches the head unit's USB mounts and runs a
`run_stuff.sh` script from any stick whose content changed — as root. All
SCOURGE packages (docs/07) deploy through it.

## Host runs are silent

Set `SCOURGE_NO_BEEP=1` and the master's `play_tone`/`beep_n` log
`beep: suppressed …` instead of driving `aplay`. **The switch is host-only**: it
is a process environment variable, nothing writes it to a stick, and no script
that prepares one exports it (`scripts/24_sync_combo_stick.sh` explicitly does
not). The shipped master defaults to audible — `${SCOURGE_NO_BEEP:-0}` — because
the owner waits for those tones before pulling the stick; a test asserts that
default and that the preparer scripts stay clean. The tones are a real feature on
the car (the owner waits for them before pulling the stick), but on a developer
laptop they are noise, so the host tests, VM runs and `scripts/24_sync_combo_stick.sh`
export it. The beep *contract* is still tested: `packages/common/test_combo.py`
puts a no-op `aplay` on the sandbox `COMBO_PATH`, so the run stays quiet while
the beep lines and the log messages are asserted unchanged.

The end of a run has **two audible patterns**, so the result can be heard from
outside the car: **one start tone, then five completion tones on success**, or
**three slow tones on failure**. `run_stuff_result.txt` records which one ran
(`completion_beeps=5`, or `completion_beeps=3 pattern=failure`). The tones are
played *before* the log flush, so pulling the stick right at the end cannot swallow
them.

## The contract (what a package author can rely on)

- `run_stuff.sh` at the **root** of a FAT/exFAT stick is executed with
  `/bin/sh` as **root** within ~8 s of a content change.
- The environment variable `USB_DIR` names the stick's mount directory
  (typically `/media/usb/<N>/<VOLID>/`).
- Execution is **md5-gated per file**: the loader records the md5 of each
  script it runs and will not re-run an unchanged script. To re-run,
  change the file (even one byte — the combo master uses a `MODE=` line
  for exactly this).
- Output convention: write `run_stuff_result.txt` (or
  `<pkg>_result.txt`) back to the stick; also copy to
  `/rw_data/<pkg>/result.txt` for post-hoc reading.
- The loader re-applies all eleven updater/launcher stubs at startup
  (`/etc/initial_root/updater_guard.sh`), so a package that restores a
  stock updater does not silently un-root the box. (`run_stuff_loader.sh`'s
  own comments say "ten"; both are byte-frozen as part of the
  car-validated tar — editing either changes the pinned TE2 hash
  `d1eec7cb…`. docs/03 records the build constraint.)

## The loader (payload/rootfs/etc/initial_root/run_stuff_loader.sh)

Scans, in order: `/media/usb/*/*/run_stuff.sh`, `/media/usb/*/run_stuff.sh`,
`/media/usb/run_stuff.sh`, `/media/*/run_stuff.sh`,
`/run/media/*/run_stuff.sh`, `/run/media/*/*/run_stuff.sh`,
`/mnt/*/run_stuff.sh` — then raw-mounts unmounted `/dev/sd?1` (and
whole-disk `/dev/sd?`) devices **read-write first**, falling back to
read-only when the filesystem refuses, and checks them too. First new
script wins; runs with `USB_DIR` set; logs to
`/rw_data/initial_root.log`, falling back to `/tmp/initial_root.log` when
the `/rw_data` directory is absent (the loader tests `[ -d /rw_data ]`).

## Writing a package (the house rules)

A package stick carries, at its root:

```
run_stuff.sh            installer
run_stuff_restore.sh    restore (user renames it over run_stuff.sh)
run_stuff_diag.sh       read-only diagnostic (same rename trick)
payload/                everything the installer copies to the car
backup/                 the stock reference files the installer guards on
manifest.md5            md5 manifest of payload/ + backup/
README.txt              human instructions
```

Rules that every SCOURGE package follows (learned the hard way):

0. **Match the car's real fstype when scanning `/proc/mounts`.** The
   unit's exFAT is the Tuxera driver (`texfat.ko`) and reports as
   **`texfat`**, not `exfat` — accept `vfat|texfat|exfat|ntfs|msdos`, or
   better, match by content (marker files) rather than fstype. A fstype
   miss fails silently (docs/02, docs/11).
1. **Verify before write.** Check `manifest.md5`
   (`cd "$USB_DIR" && md5sum -c manifest.md5`) before touching the car.
2. **Guard on stock hashes.** Before patching any stock file, verify its
   hash matches the 260128 reference; abort with a clear message if the
   car's file is neither stock nor a known previous install state.
3. **Back up first.** Originals go to `/rw_data/<pkg>/backup/<stamp>/`
   and to the stick's `backup_current/`.
4. **Remount minimally.** Remount `/` rw only for the copy, restore the
   previous ro/rw state after.
5. **Preserve modes/owner/SMACK labels** on copy (`cp -p`); the car's
   LSM expects them.
6. **Restart the owning process properly** — via the AppLauncher D-Bus
   pattern (`terminate <id>` + `launch <id> "<name>" "<path>"`, bus
   address from `/tmp/session_appmgr.env`), e.g. app ID 11 for
   AppHomeScreen. Never `kill -9` the UI.
7. **Be idempotent.** A second run detects the installed state and
   no-ops (or upgrades) rather than double-patching.
8. **Never fake success.** Every stage writes explicit `status=OK|FAIL`
   lines; a failed gate aborts before the next stage.
9. **Firmware updates revert `/app`.** Say so in the README: re-run the
   installer after any firmware update.
10. **UI work must follow the styleguide** — `docs/ui/styleguide.md`,
    `deployment-modes.md`, `ux-patterns.md`, and the overlay checklist
    before any QML is written.

## The sample

`payload/run_stuff.sample.sh` is a complete, safe example: environment
proof (uid, SMACK label, mounts), a file copied each way between stick and
`/rw_data`, optional stock-updater restore (with `stock/KEEP_STOCK` to
leave it stock), and result files. Start from it.

`payload/dump_qml.sample.sh` is the read-only twin: it copies the unit's own
home-screen QML back to the stick (`dump/qml/…`, with a manifest) and prints the
payload markers and the variant name the installers derive from them. That is
the file every per-package QML matrix is built against — and because the head
unit has no address and no sshd until a package puts one there, the failsafe
stick is the way to get it, not the network. Copy the sample to the stick root
as `run_stuff.sh`.

`payload/dump_hello.sample.sh` is the narrow version of the same idea: it copies
only the files the WiFi builder reads for a Hello-app base (`base/hello`), plus
the evidence an importer can check (manifest, per-root `verdict`, `helloTile1`,
page-based battery candidates). `scripts/25_sync_hello_dump_stick.sh` puts it on
a stick with a fresh sync stamp and verifies it after a remount;
`packages/wifi/scripts/install_hello_base.py` installs it fail-closed. Both are
described in `packages/wifi/README.md` § "Base matrix and the Hello-app dump".

## Getting the bundle onto the stick (and proving it)

A plain `cp` plus `md5sum -c` looks clean even when bytes never reached the
medium, because the check reads through the page cache. `scripts/24_sync_combo_stick.sh`
copies the built bundle, then **syncs, unmounts, remounts and verifies** — every
package manifest, the two `combo/` helpers against the hashes baked into the master,
and the root manifest — re-copying anything that came back wrong (up to six rounds).
It exits non-zero rather than hand over a stick that will fail closed on the unit.

```sh
scripts/24_sync_combo_stick.sh                  # copy out/firstround to the RIGIMG stick
scripts/24_sync_combo_stick.sh --verify-only    # only re-check what is on it
scripts/24_sync_combo_stick.sh --payload out/x --mount /run/media/me/STICK
scripts/24_sync_combo_stick.sh --mode "wifi,tweaks"   # write the stick's MODE file
```

### Choosing what a run installs (`MODE`)

The loader puts the first line of the stick's `MODE` file into the master, so the
selection is a file, not a rebuild:

| `MODE` | effect |
| --- | --- |
| absent / `all` | every package in the bundle, in order; the removed-WiFi cleanup also runs |
| `wifi` | one package, reinstall/update only (the older aliases still work) |
| `wifi,tweaks` / `wifi tweaks` | exactly these, in the order given; a name with no `combo/<name>/stage.sh` is reported `status=missing` and the rest still run |
| `restore` | the reverse-order restore of every package |
Diagnostics are pruned on every run: the newest 10 `combo_export_*.log`,
`aa_*_probe.txt` and `/rw_data/boot_profile/*.txt` survive, `wifi_logs_*` /
`bt_logs_*` keep the newest 6, `/rw_data/combo/*.log` the newest 10; below 32 MB
free on `/rw_data` only 3 are kept. `MODE=clean` prunes to 5. `SCOURGE_KEEP_DIAGNOSTICS`
overrides the count. (Installers already bound their own backups — restore point plus
two snapshots — so this covers the diagnostics only.)

| `clean` / `reinstall` | **fresh install**: restores every package in reverse order first (back to the OEM home screen), clears the stage-skip ledger, then installs the whole bundle in order. Use it when a unit ended up in an unexplainable state — it erases the accumulated injection history (migrated blocks, leftover wiring, pages of a package that later stood down) and leaves a deterministic install |

A list run never touches a package it does not name: no reinstall, no deletion, no
service churn, and the evidence-gated removed-WiFi cleanup stays off (it is `all`-only).
It also **keeps the home-screen menu files already on the unit** — those five files
(`QHMI_HomeScreenMain_Advanced`, `_Wide`, `Screen_HomeScreen_AllMenus`,
`Submenu_Setup`, `QCustomizedMenuListAllowEmpty`) are shared by every package and each
bundle carries only the tile set it was built for. `battery`, `wifi` and `tweaks`
install a whole prebuilt variant; `ambient`, `fake-engine` and `cand` inject a block
into the live file, so a variant swap deletes what it does not carry (2026-11-26 for a
subset run, 2026-12-02 for a `MODE=all` run that dropped the SCOURGE launcher card, the
ambient and the engine-sound tiles).

The decision is **data-driven and MODE-independent** (`payload/lib/components.sh`,
`menu_swap_verdict`): the installer diffs the blocks the live file carries against the
blocks the staged file carries, and keeps the live file when it owns something the
staged one cannot re-inject. Over a stock screen — or when the live file lacks this
package's own tile, so a swap is required — it installs the variant and reports what
was dropped. Drop a file named `force_menu` on the stick to replace the menus anyway.
The result line carries `menus=0|1`, `menus_reason=force_menu|subset|foreign|own_missing|clean`
and `menus_dropped=MARKER,…`. The registry and the block ownership are in
`docs/33`.

## Combo sticks

`packages/compose.sh` assembles several packages onto one stick with a
master `run_stuff.sh` (MODE= line) that runs the per-package installers in
dependency-safe order and a reverse-order restore mode. See docs/07.

The order is **derived**, not hardcoded: `packages/common/components.sh` is the one
registry of components, their requirements (hard = must be in the bundle, `?` = the
unit must have it) and the home-screen blocks each one owns.
`components_order` puts dependencies first and keeps the canonical order as the
tie-break, with menu writers at the tail: `launcher → battery → wifi → tweaks → ambient
→ fake-engine … → cand → aa`. The **launcher runs first** because it installs the app host every package
registers into; `cand` follows the menu swaps, and the AA bootstrap runs as the final stage. A
left-in stick is re-run on every power-on; the persistent already-applied gate
in `/rw_data/combo/applied` exits before the stages unless MODE, an input or a
`reapply`/`force`/`reinstall`/`aa_reboot` marker changes. The
launcher's own carousel card is the exception: it is re-ensured by a separate step
(`combo/launcher/card.sh`) **after the last stage**, because a first install has no
SCOURGE marker yet for `menu_swap_verdict` to protect and the menu variant swap
drops it. The master logs it as `launcher_card=status=…` in the stages log. `compose.sh` refuses a selection with a missing hard requirement and prints a
note for a runtime-only one (aa and carplay need the WiFi/BT stack; wifi1b can be
installed standalone beside an existing WiFi app).

The launcher (`docs/33`) is the reason a feature package no longer needs a menu
tile: an app ships its page plus `apps/<id>.app`, its installer calls
`apps_install_bundle` (`packages/common/apps.sh`) and the launcher regenerates
the catalog section of `HomeScreen/ScourgeAppsRegistry.qml` from every manifest on
the unit (the catalog lives in that file: a separate generated type inside a
`QtObject` is a QML error, and that error takes the home screen down — black
screen, 2026-12-03).
