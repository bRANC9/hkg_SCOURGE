# Wireless AA WIP build and HU test deployment

**Status: experimental tooling only.** The owner confirms that Bluetooth/WPP automatically joined the HU AP; a manual Wi-Fi join is a separate failure. A supplied 15-minute field report records WPP, TCP/TLS, AA protocol callbacks and ivi_errors=0, but it used the unreproducible pure-v5 DSO (MD5 9236fb6e…) with aa_spp_bridge/aa_relay and an AP at 5180 MHz. This checkout’s bundle builds a different DSO (MD5 80e00bee…) and uses its own SPP daemon/relay, so the report is not validation of this bundle or of rendered video. This document describes a reversible WIP test, not a production or boot-persistent install.

## Build inputs and provenance

The builder accepts an **already extracted factory rootfs directory**. It does not decrypt or unpack raw/encrypted update archives; use the existing owner-package staging/extraction workflow first. Never put OEM binaries, packages, credentials, or extracted rootfs trees into Git.

It checks these stock files against the pinned known-good hashes, and optionally compares the same files byte-for-byte with a rootfs from the original reverse-engineering repository:

- app/lib/liblinux-head-unit.so
- app/bin/vbtd-51
- app/bin/AppProjection

The native candidate source is pinned to upstream commit `85ae4cfa010f343df90bf9de43955e290d9e92ff`; the combined local delta (including the guarded AppProjection hook) must apply cleanly. The HU daemons are built with the pinned baseline x86-64 static-musl toolchain; no glibc fallback is allowed. `bundle.json` records the upstream repository, exact commit, and local patch. The output bundle contains candidates and a SHA-256 manifest, **not** the OEM base files. This upstream update does not itself reproduce the externally reported pure-v5 DSO.

Example (paths are supplied by the owner; do not copy credentials into command history):

    python3 tools/aa/build_wireless_bundle.py build \
      --stock-rootfs "$FACTORY_EXTRACTED_ROOTFS" \
      --reference-rootfs "$ORIGINAL_REPO_ROOT/work/rootfs" \
      --output work/aa-wireless-bundle
    python3 tools/aa/build_wireless_bundle.py verify work/aa-wireless-bundle

The reference rootfs is optional, but when supplied its pinned stock-file hashes must match the factory rootfs. The output directory must be new; the builder never overwrites an existing directory.

## HU in-session test

Prerequisites: the owner’s HU is parked, SSH is available with key-based authentication, the stock Wi-Fi package has an active AA AP and aa_endpoint.conf, and the target bundle was built and verified locally. The installer does not change Wi-Fi credentials, select a regulatory domain/channel, patch CarPlay, or claim to fix a failed AP join.

The host wrapper streams the bundle over SSH/tar (no scp requirement). It requires explicit host/user/port, --allow-wip, and a typed confirmation before changing the HU:

    bash tools/aa/deploy_wireless_hu.sh status \
      --host "$HU_HOST" --user "$HU_USER" --port "$HU_SSH_PORT"
    bash tools/aa/deploy_wireless_hu.sh install \
      --host "$HU_HOST" --user "$HU_USER" --port "$HU_SSH_PORT" \
      --bundle work/aa-wireless-bundle --allow-wip
    # Type INSTALL-WIP-AA when prompted.

The HU runtime refuses stock hash mismatches, non-root execution, a non-read-only root filesystem, missing AP readback, mismatched configured/radio channel, and missing required tools. It backs up the stock DSO under /rw_data/aa/, binds the candidate over the stock library path only for the current session, uses a temporary /tmp/vbtd, starts transient SPP/WPP and TCP-relay units, and restarts only AppProjection through the launcher D-Bus (ApplicationLauncher.service itself is not restarted). For the trial itself it does not remount or write the root filesystem. The autostart gate points into /run, so it disappears on reboot; the VBTD replacement, bind mount, FIFOs and transient units are also session-only. The one exception is the opt-in autostart unit (see below), which is written to /etc during a short rw remount window that is closed again immediately. The Android Auto runtime does not replace the CarPlay service/configuration.

The bundle includes its own WIP keepalive: when vbtd’s PID changes or the SPP/WPP unit is no longer active, it clears the stale TX lock, restarts this bundle’s daemon so it reopens the FIFO, re-registers ListenSPP, and refreshes connectable state. The upstream aa_keepalive.sh is not copied verbatim because it launches aa_spp_bridge, a different bridge binary/configuration.

Status and recovery:

    bash tools/aa/deploy_wireless_hu.sh status \
      --host "$HU_HOST" --user "$HU_USER" --port "$HU_SSH_PORT"
    bash tools/aa/deploy_wireless_hu.sh restore \
      --host "$HU_HOST" --user "$HU_USER" --port "$HU_SSH_PORT"
    # Type RESTORE-AA when prompted.

The recovery path stops the transient services, unregisters the temporary SPP service, stops only AppProjection before unmounting the DSO, restores the stock /tmp/vbtd link, restarts stock services, removes the runtime gate/FIFOs, and verifies the stock hashes. It keeps the HU backup directory for manual recovery; do not delete it until stock VBTD/AppProjection operation is confirmed. After a sudden power-off, the bind mount and /tmp/vbtd patch disappear, but the staged bundle/state remain; the next boot's autostart (if enabled) does that cleanup itself before reinstalling.

### Opt-in autostart after a reboot

The trial is session-only, so a reboot used to end it. `enable-autostart` (or `install --apply-experimental --enable-autostart`) makes the bundle set itself up again at boot:

    sh /rw_data/aa/wireless-aa-bundle/wireless_hu_runtime.sh enable-autostart
    sh /rw_data/aa/wireless-aa-bundle/wireless_hu_runtime.sh disable-autostart

- The unit is `/etc/systemd/system/scourge-aa-autostart.service` with a hand-made `multi-user.target.wants` symlink; `systemctl enable` refuses it on this systemd, so the symlink is created directly. It runs `wireless_hu_runtime.sh boot` with `After=multi-user.target` and `Wants=` on ApplicationLauncher, vbtd and wifi-daemon; the script itself polls for those services and the AP. (Ordering directly after them left the job unexecuted on the first real reboot — ExecMainStartTimestamp stayed 0 — while wifi-daemon's `After=multi-user.target` pattern starts reliably.)
- `/etc` is on the read-only root, so the unit and symlink are written inside a `mount -o remount,rw /` window that always ends with `remount,ro` plus a verification of the ro state. Nothing else is written to the root filesystem.
- `boot` waits up to 120 s for ApplicationLauncher/vbtd and for `wlan0` to report `type AP`, then runs the same install path as a manual trial.
- A state file from an older boot (`install_boot=stale_after_reboot`) is cleaned back to stock first and then reinstalled; a state file from the running boot makes `boot` a no-op, so it never tears down a live trial.
- Any failure falls back to the stock restore path, and `restore`/`disable-autostart` removes the unit again, so a failing boot cannot loop.

Verified on the owner's HU on 2026-12-11: unit written, `systemctl is-enabled` = `enabled`, root back to `ro,noatime,data=ordered`, live trial untouched. On the first real reboot the unit did **not** execute (no `autostart.log`, ExecMainStartTimestamp 0) although it was enabled and listed in multi-user.target's dependencies; a manual `systemctl start` then ran the boot path cleanly (stale-state recovery + reinstall, `boot_active`). The ordering was therefore hardened to `After=multi-user.target` (the wifi-daemon pattern) — the next power-on is the confirming check for the automatic path.

## Current evidence and open blockers

- Rebuilt 2026-12-10 from upstream `85ae4cfa010f343df90bf9de43955e290d9e92ff`; the verified bundle is `work/aa-wireless-bundle-85ae4cfa`. The candidate DSO is SHA-256 `77bde7f7a092f64ac528a9001090494366178bc68a3f87dab53d60e7703a0f8f` (MD5 `80e00beed675c8c45f051ac6a20bf7c0`), VBTD tap SHA-256 `7be165556713dcd7529638a597fc735c0e28d00e1d689c388d4b8a397c8a91dc`. These match the previously documented local candidates; the upstream refresh did not change the AA builder/VBTD patcher, and this is **not** the reported pure-v5 MD5 `9236fb6e…`. Bundle verification passed; no HU installation or car test was performed.
- Phone-side ADB now confirms Wi-Fi association to the HU AP: WPA2 supplicant completed at 5 GHz, with the Android Auto/Gearhead package requesting the network. The earlier ap_clients=0 snapshot was not proof that it failed to join. Manual Wi-Fi association is a separate issue.
- The supplied 15-minute report records TCP/TLS and AA protocol startup, but the log excerpt ends with stopRendering/deinit and has no frame count or screenshot; treat rendering as unproven. Its 5180 MHz AP differs from this HU’s observed ch149/80 MHz AP.
- This bundle’s DSO is a new current-source build, not the reported pure-v5 MD5 9236fb6e… artifact. The exact validated artifact is not present locally, and its source is not reproducible from the current tree. Do not treat the bundle as the reported test build.
- This HU previously reported regulatory domain 00 with ch149/80 MHz and failed manual Wi-Fi joining. Verify the live radio/regulatory state and credential consistency before interpreting a new session result.
- The Wi-Fi daemon’s roughly 1.5 s systemctl/connmanctl timeout log entries come from its bounded diagnostic probe; they are not by themselves proof that the AP startup command failed.
- ap_clients=0 is not authoritative when a DHCP lease exists; its source is a separately recorded follow-up.
- ADB confirms the phone joins the HU AP on 5 GHz and Gearhead requests it. Initially the HU saw no TCP handshake; after a temporary source-restricted wlan0 TCP/5277 firewall allowance, HU /proc/net/tcp showed ESTABLISHED connections on both 5277 and 5278. This implicates the firewall, not a subnet collision. The temporary rule was added manually and is not yet managed by the bundle restore script; remove it during cleanup.
- After the TCP connections appeared, the HU still showed the Phone Projection USB-cable prompt, not an AA surface; the phone showed “Connected via Android Auto.” Transport is therefore up, but the HU has not surfaced the projection UI. The latest hook trace for the current AppProjection process shows an early H/state=1/flags=0x01 callback skipped by the 5-second gate, then H flags=0xBF (the enabled interface-start path ran), followed by H/state=1/flags=0x03 callbacks skipped by the per-process app_tried guard. Thus app_tried did not block the first eligible start; do not remove it blindly.
- The supplied 15-minute report shows TCP/TLS/WPP and AA protocol callbacks for its exact pure-v5 setup, but this checkout’s current-source bundle has not reproduced it and no rendered-frame count or screenshot is included. The current HU transport connection still needs a stable session and display/video validation.

The project’s end-state remains **both CarPlay and Android Auto**. Do not present this WIP bundle as a completed product until its exact artifacts establish the session and the HU display/rendering path is verified.
