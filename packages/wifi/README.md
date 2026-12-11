# WiFi / Wireless CarPlay / SSH app — Ioniq 5 Gen5W (260128)

A QML home-screen app plus a static C daemon that controls the head unit's
onboard Broadcom WLAN (`wlan0`), starts a wireless CarPlay access point, and
runs a small SSH server.

It follows the same deployment model as the Hello and Battery apps: a USB
`run_stuff.sh` installer, a QML page/tile inside `AppHomeScreen`, a daemon in
`/rw_data/wifi`, and a systemd service. Nothing is flashed; the updater,
bootloader and partitions are untouched.

**Status: host-tested, car validation pending.** The latest audit fixes include
behavioral C tests, host Qt6 mouse hit-tests, and fake-root installer/rollback
tests. They have not been validated on the car's Qt5/Wayland stack or real radio.
Wireless CarPlay still needs the on-car iPhone test. Do not treat a local build
or an installer success line as proof of association or CarPlay readiness.

Client association and DHCP now have one owner: ConnMan. Credentials are sent
only after its agent requests them; there is no direct `wpa_cli` association
fallback. New hidden-network provisioning is not supported and fails explicitly.
Importing credentials or public keys never enables WLAN, a mode, or SSH.

AP startup, status, watchdog, teardown, scanning and SSH now share an actual-state
probe. A lagging `Tethering=False` no longer causes a verified AP to be torn down.
These AP-state fixes are host-tested only; the Nov 9 car bundles predate them.

---

## What it does

- Adds a **WiFi** tile to:
  - the Advanced home screen, using the first free app-grid cell across
    pages 1-3 (on the 1920 car this is often page 2; page 3 is possible),
  - the Wide home screen (next to All Menu / Hello),
  - All Menus and Setup via the shared menu-list component.
- Places custom tiles with one global allocator and an install-time ordinal
  (Hello=0, Battery=1, WiFi=2, Tweaks=3), so the tiles do not fight over page
  1. See `docs/UI-TILES.md`.
- Detects both Battery designs: the older page-based Battery app and the
  later Battery-tile app. The matching `battery_wifi` /
  `hello_battery_wifi` or `battery_tile_wifi` / `hello_battery_tile_wifi`
  variant is installed, so a WiFi reinstall does not drop the Battery tile.
- Refreshes the Hello/Battery tile components and their blue icons as part of
  the install, so all custom tiles follow the light/dark theme instead of
  drawing white text on a light background.
- Opens a full-screen WiFi page with four tabs. The page sits below the
  90px status bar with 24 px header clearance, owns all input (nothing
  falls through to the home grid), and follows the repo overlay checklist:
  `open()`/`close()`, foreground gating, and auto-close on navigation. The
  steering-wheel Home/Star key is a session-bus event, so the daemon tails
  it and writes `home.json`; the page closes on a new counter value.
  `WifiPage` explicitly synchronizes `visible` and `requested`, so an older
  Tweaks/Battery combo that assigns `wifiPage.visible = true` cannot leave
  Exit ineffective by destroying a QML binding:
  - **Status** — WLAN on/off, mode, IP, AP state, SSH state, import button.
  - **Client** — imported SSID, scan results, connect/disconnect, import.
  - **CarPlay AP** — SSID/key, band/channel, AP state, CarPlay transport,
    start/stop/restart.
  - **SSH** — enable/disable, port, imported keys, credentials, command.
- Imports credentials from **`wifi.txt`** at the USB root.
- Imports SSH public keys from **`authorized_keys`** at the USB root.
- Runs `dropbear` with password auth for `car` / `electric` by default.
- Writes status to `/rw_data/wifi/status.json`; the QML page polls it and
  falls back to the local HTTP API.
- Requests and verifies the SMACK exec label `_` for the daemon and dropbear;
  effective runtime permissions still require on-car validation. It masks the OEM
  `supplicantmanager.path`/`.service` so it cannot respawn and steal the
  wpa_supplicant control socket. Restore preserves pre-existing mask state.

---

## Files

```
wifi_app/
  src/wifi_daemon.c              static C daemon (HTTP + state machine)
  src/Makefile
  scripts/build_artifacts.py     generates patched QML variants
  scripts/build_payload.sh       builds out/usb
  scripts/run_stuff.sh           installer (copy to USB root)
  scripts/run_stuff_restore.sh   restore (rename to run_stuff.sh)
  scripts/run_stuff_diag.sh      read-only diagnostic (rename to run_stuff.sh)
  scripts/run_stuff_apdiag.sh    opt-in bounded AP/D-Bus header trace
  scripts/make_icons.py          generates the WiFi glyphs
  artifacts/qml/...              WifiPage + patched home-screen QML
  artifacts/assets/wifi/         wifi_icon_n.png, wifi_icon_d.png
  artifacts/systemd/             wifi-daemon.service
  base/                          stock/Hello/Battery QML used to build variants
  wifi.txt.sample                example USB credential file
  out/usb/                       assembled USB tree
  docs/FINDINGS.md               firmware evidence and mode analysis
  docs/PLAN.md                   phased implementation/test plan
  docs/UI-TILES.md               general tile placement/theming guide
  SPEC.md                        technical specification
```

---

## Build

```sh
cd packages/wifi
sh scripts/build_payload.sh
```

This builds `src/wifi_daemon`, regenerates QML artifacts and icons, copies the
static `dropbearmulti` from the package's pinned build (or `SCOURGE_DROPBEAR`
owner-provided static binary), and assembles the output below. Set
`SCOURGE_ROOTFS` to your extracted, pinned 260128 rootfs if it is not staged
at `work/rootfs`; it is also used for the disarmed mDNS experiment artifact.

```text
out/usb/            copied to the USB stick
out/wifi_app_usb.zip
  payload/
  backup/
  manifest.md5
  run_stuff.sh
  run_stuff_restore.sh
  run_stuff_diag.sh
  README.txt
  README-wifi.txt
```

Copy the **contents** of `out/usb/` to the root of a FAT/exFAT USB stick.

The ZIP is regenerated from that same staging tree. `payload/build-id.txt`,
`payload/build.json`, daemon status and install results identify the build.
The installer requires a newly written status file with the expected identity;
it reports `REBOOT_REQUIRED` rather than claiming the UI restarted when its PID
did not change. SMACK exec-label failures abort and roll back; no global policy
is disabled. QML access labels are best-effort: `onlycap=Privileged` rejects
`security.SMACK64` writes from the `_` USB installer context, so the copied QML
keeps its inherited `_` floor label (readable by AppHomeScreen) and the install
logs a WARNING instead of rolling back on that step. An unexpected inherited
label still aborts. Existing ambiguous legacy account/VBT ownership is not guessed.
New firewall rules live in `WIFI_APP_SSH` / `WIFI_APP_CP` chains, so cancelling
a worker cannot lose track of a chosen SSH port. Legacy untagged firewall rules
are not automatically deleted because they may belong to vendor/owner tooling.

Run `make test` for behavioral, Qt input, packaging and fake-root install/restore
checks (host Qt6 development tools and Node.js are needed for UI tests). Tests
use private paths under the process temp dir; they do not run vehicle binaries or
modify the host account database. Exported logs are filtered event summaries,
not raw historical credential-bearing transcripts; original logs remain private.

### Base matrix (`base/<variant>`) and the Hello-app dump

`scripts/build_artifacts.py` reads its QML inputs from `base/<variant>` and
**skips** a variant whose base is missing, so the installer prints "page
installed, tile skipped" instead of failing. Only the bases somebody dumped
exist locally — on this host: `stock` and `battery_tile`.

`base/hello` and `base/battery_hello` cannot be synthesised. A fabricated base
produces a variant that references a tile component the unit's OEM app set may
not define (and puts the WiFi tile on `firstEmptySlot(0)` instead of `(1)`), and
the installer would carry that variant to the car. `build_artifacts._have()`
therefore treats a base carrying a `SYNTHESIZED` marker as missing
(`skip base hello: synthesised fixture, not a dump`); only a real dump is used.

Dumping it from a unit that really ships the Hello app set:

```sh
scripts/25_sync_hello_dump_stick.sh            # payload + fresh stamp onto the RIGIMG stick
#   plug it in: the failsafe runs payload/dump_hello.sample.sh as root,
#   three long beeps = complete base, two short ones = no Hello tile on that unit
python3 packages/wifi/scripts/install_hello_base.py \
        --dump /run/media/me/STICK/hello_dump/<stamp> --check     # verify only
python3 packages/wifi/scripts/install_hello_base.py \
        --dump /run/media/me/STICK/hello_dump/<stamp>             # -> base/hello
python3 packages/wifi/scripts/build_artifacts.py && make test
```

The dump copies exactly the five files this builder reads (plus `component/HelloTile.qml`
for reference) and records the evidence the importer checks: the manifest, the
per-root report (`verdict`, `helloTile1`, markers) and the page-based battery
candidates. The importer fails closed — a damaged manifest or a dump whose
Advanced page proves no Hello tile is refused (`--check` never writes), and
`--as battery_hello|battery_tile_hello` requires the matching evidence
(`id: batteryPage`, `BatteryTile`). The payload also runs **over SSH**: with
`SSH_CONNECTION` set it finds the stick by its own files (`/media/*` with
`run_stuff.sh` or `beep-start.dat`) when `USB_DIR` is not the mount point, and it
keeps the tones off by default, because nobody is standing at the stick and they
play through the head unit's speakers. `SCOURGE_BEEP=1` forces them back on,
`SCOURGE_BEEP=0` silences them everywhere (the console-bell fallback is loud on a
laptop).

---

## Install

1. Copy `out/usb/*` to the USB root.
2. Optional: put your `wifi.txt` at the USB root (see below).
3. Optional: put `authorized_keys` at the USB root.
4. Plug the stick into the head unit.
5. The `initial_root` failsafe runs `run_stuff.sh` as root within ~8 s.
6. Check `run_stuff_result.txt` on the stick.
7. **Reboot the head unit.** The daemon updates via systemd, but
   `AppHomeScreen` keeps the already-loaded QML in memory: without a
   restart of the UI process the old page layout stays active. The
   installer restarts it via AppLauncher and reports
   `restart=... verified=1`; if it says `REBOOT_REQUIRED`, the reboot is
   mandatory for the new UI.

The installer:

- verifies `manifest.md5`,
- detects the current QML base (stock / Hello / Battery / Hello+Battery /
  previous WiFi),
- backs up the original QML to `/rw_data/wifi/backup/<timestamp>/` and to
  the USB `backup_current/`,
- remounts `/` rw only for the copy,
- installs the daemon, dropbear, icons, QML and service,
- creates the `car` SSH user,
- imports `wifi.txt` and `authorized_keys` if present,
- stops the OEM `supplicantmanager` path/service and removes `/tmp/no_unece`,
- enables and starts `wifi-daemon.service`,
- restarts `AppHomeScreen` through AppLauncher app ID 11, verifies it is
  running again and reports `REBOOT_REQUIRED` in the result file when it
  is not (the QML disk cache under `/root/.cache/qmlcache` is cleared too).

The installer keeps the daemon in **off** mode by default. Open the WiFi tile
and press **On** or **CarPlay AP**.

---

## `wifi.txt`

Put this at the USB root. Key=value is preferred; a plain two-line
`SSID` / `password` file also works.

### Multiple client networks (priority order)

The client (station) mode supports up to 4 networks in priority order:
the daemon scans once and connects to the **first configured network
that is visible**. The plain `ssid`/`psk` pair is network 1 (highest
priority); `ssid2`/`psk2` … `ssid4`/`psk4` add lower-priority fallbacks
(e.g. phone hotspot first, home network second).

```ini
ssid=Fixture-Phone
psk=iphone-hotspot-password
ssid2=MyHomeWiFi
psk2=MyHomePassword

carplay_ssid=IONIQ5-CarPlay
carplay_psk=ChangeMe-CarPlay
carplay_band=5
carplay_channel=36
carplay_hidden=0
carplay_max_sta=2

ssh_port=2222
```

`client_networks` in `status.json` lists the imported networks in
priority order (never the passphrases); the WiFi page shows the list and
which one is connected.

### CarPlay identity (`carplay_btaddr` is required)

`carplay_btaddr` is the car's **Bluetooth MAC** and is required for the
CarPlay information element: without it the daemon skips the IE with
"Bluetooth address unknown" and the iPhone will not offer wireless
CarPlay. Set the actual Bluetooth MAC of your head unit; no universal
WiFi-to-Bluetooth MAC offset is assumed.

Optional CarPlay identity overrides:

```ini
carplay_manufacturer=Hyundai
carplay_model=Ioniq 5
carplay_name=Ioniq 5
carplay_id=IONIQ5-260128
```

The app never logs the PSK. `config.conf` is mode `0600`.

---

## Optional mdnsd "continue as root" patch (`MDNSD_ROOT_ARM`)

**Experimental, not VM/car-validated; leave disarmed.** The vendor `mdnsd`
drops to `nobody`, and multicast `EPERM` was observed on-car. Whether the
uid drop causes it is unresolved. `scripts/patch_mdnsd.py` generates
`payload/bin/mdnsd.rooted` from owner-provided firmware with SHA256 pins
in `config/firmware_locks.env` and exact call-byte verification. The
five-byte `setuid` call at `0x43c2` is NOPed; no vendor binary is committed.
Retaining root is a diagnostic experiment, not a confirmed CarPlay fix.

The patch is **opt-in**: create the marker file `MDNSD_ROOT_ARM` at the
USB stick root before installing. The installer then:

1. verifies the on-car `/app/bin/mdnsd` matches the stock md5 (or is
   already the patched md5) and the payload copy matches the patched
   md5 — anything else aborts the patch step without touching the
   vendor binary;
2. backs the stock binary up to `/rw_data/wifi/backup/mdnsd.stock`;
3. copies the patched binary over it (`cp -f` keeps the inode and
   therefore the vendor `SMACK64EXEC=App::projection` label);
4. verifies the installed md5 and restarts `carplay_mdnsd.service`.

`run_stuff_restore.sh` restores the stock binary from the backup and
removes the `carplay_mdnsd` restart drop-in. The installer also
installs a systemd drop-in (`Restart=always`) for `carplay_mdnsd`
unconditionally: the vendor unit is `RemainAfterExit=true`, so a dead
mdnsd still reports "active" and nothing restarts it.

---

## Firewall

The daemon's `WIFI_APP_CP`/`WIFI_APP_SSH` chains are hooked into **both**
`INPUT` and `OUTPUT` on `wlan0`. The OUTPUT hook matters: the vendor
`HARDEN_LOUT` chain silently drops all multicast (`224.0.0.0/4`,
`ff00::/8`) unless a rule accepts it first, and the stock rules only do
that for the USB `ncm0` interface — without the OUTPUT hook the phone
never sees the car's `_airplay._tcp` records even with the AP up.

---

## SSH

Default credentials, per the build request:

```text
user: car
pass: electric
port: 2222
```

The `car` account is created with UID 0 so it is useful for head-unit
diagnostics. This also means it remains a root shell account when the
firmware's secure-console mode is enabled (`/etc/passwd.secure`); that is an
intentional part of this app. Change the password after install if you keep
password auth.

The firmware keeps `/etc/passwd` in `/tmp/passwd` and regenerates it on every
boot from `/etc/passwd.legacy` or `/etc/passwd.secure`. The installer patches
both templates (and the daemon re-checks at startup), so the `car` account
survives a reboot. SSH defaults to port 2222; if that port is busy, the daemon
falls back to 2223/2224/... and reports the actual port in the UI.

**A mode apply gets a bigger command budget.** `cmd_budget()` gives the worker
15 s (`g_apply_cmd_budget`) instead of the 8 s default while a `WORK_MODE`
apply runs, and the observation probe 4 s instead of 1.5 s while an apply is in
flight. Reason: on 2026-11-30 16:34 the AA AP never came up because the worker
hit a 8018 ms timeout (and the probe three 1519 ms ones) on the cold radio right
after the install, so `ap_start_static()` was never reached and the parent
logged "worker failed; result absent, invalid or stale". The same line now names
the program that ran out of budget (`program=wl`), and the reason travels to
`/status` as `ap_fail_reason`, which the WifiPage shows under the AP role note
when the AP is not active.

**The listener binds to every IPv4 address of `wlan0`, not to one of them**
(`wlan_listen_specs()`, `wifi_daemon.c`). Bounding it to the address that made
the ready check pass meant SSH died on a role change: on 2026-11-30 the AA AP
was up on the tether address and handed out a DHCP lease, while dropbear was
still bound to the previous client address — from the AP side every port was
closed (ARP and DHCP fine, 22/2222/8090 all refused or dropped) until the unit
was switched back to client mode. `rmnet` (cellular) is deliberately never in
the list, so the port is not exposed on the modem side.

Recommended hardening:

1. Put `authorized_keys` at the USB root and press **Import SSH keys**.
2. Disable password auth later by changing the daemon/dropbear launch.
3. Keep SSH enabled only while WLAN is on.

Connection examples:

```sh
# CarPlay AP mode (default AP address)
ssh car@10.42.0.1 -p 2222

# Client mode: use the IP shown on the Status tab
ssh car@<head-unit-ip> -p 2222
```

The daemon adds a firewall rule for `wlan0` and the selected port and removes
it when SSH stops.

### Client-mode addressing: `dhcp_client`

Measured on the car (2026-11-25): **there is no DHCP client at all** —
`udhcpc`, `dhcpcd`, `dhclient`, `dhcp6c`, `pump` and `netctl` are absent,
busybox has no `udhcpc` applet, and ConnMan refuses the wifi technology
(`Method SetProperty … doesn't exist`).  A client association could therefore
succeed and still be unreachable; the fallback was the static address from
`/rw_data/wifi/static_ip`.

**A configured static address wins over DHCP.**  It can be set three ways, and all of
them end up in the same two plain files (`/rw_data/wifi/static_ip`, `static_gw`) —
plain files because the daemon rewrites `config.conf` from its own struct and used to
drop these keys:

```sh
# 1) inside wifi.txt, so the UI's "Import USB" provisions it together with the key
ssid=SCOURGE-HUB
psk=…
static_ip=<head-unit-ip>/24
static_gw=<gateway-ip>
dhcp_probe=1        # optional: keep ONE informational DHCP query in the log

# 2) the stage: static_ip / static_gw files at the stick root
# 3) by hand over SSH: printf '<head-unit-ip>/24' > /rw_data/wifi/static_ip
```

`dhcp_probe=1` never configures the interface: it asks once
(`dhcp_client --no-config`) and logs what a lease *would* have been
(`dhcp: probe (informational only, static … kept): …`), so a bundle can check whether
the configured upstream network replies and what lease it offers.  Without it, this
package's informational DHCP query is not sent while a static address is configured.

### Field observation (2026-11-27): client DHCP only

The install USB's `wifi_probe.txt` captured `DHCP[wlan0] - DISCOVER [TX]`,
`OFFER [RX]`, `REQUEST [TX]`, `ACK [RX]`.  This records an upstream DHCP server
answering the head unit as a **client/station** during that run.  It does not test
our AP's `ap_dhcpd` or prove that a phone received a lease from the head unit.  The
same run reported `DAEMON_UNVERIFIED`, a failed late profile import, and `country 00`
with 5 GHz `PASSIVE-SCAN`; no AP startup occurred.

`src/dhcp_client.c` is the first element of that chain now (payload
`bin/dhcp_client`, ~930 kB static, no libnl, no shell-outs):

```sh
/rw_data/bin/dhcp_client -i wlan0 -t 4            # ask, then apply + record
/rw_data/bin/dhcp_client -i wlan0 --no-config     # ask only, print the lease
/rw_data/bin/dhcp_client --release                # drop the lease
```

It speaks the same wire format as our own AP server (`packages/common/ap_dhcpd.inc`),
applies the result with `packages/common/net_iface.inc` ioctls (never by shelling
out to a tool the image does not have), and writes
`/rw_data/wifi/dhcp.lease` as `key=value` (`ip`, `mask`, `prefix`, `router`,
`dns`, `server`, `route`, `lease`, `iface`, `acquired_unix`) so the daemon can
read it back without a parser.  Exit: 0 lease (applied), 1 usage, 2 no answer,
3 apply failed.  It never flushes an address it did not set, and it does **not**
take the default route away from the modem by default: the leased router is only
installed when no default route exists at all (`--default-route` forces it,
`--no-default-route` never touches it, and the `route=` field says which happened,
`installed`/`kept-existing`/`skipped`/`failed`).  Note what `--default-route` can and
cannot do: `SIOCADDRT` here carries no metric, so the kernel refuses a second
metric-less default route with `EEXIST` — that is reported as `kept-existing`, not as
a failure, because an existing default route won and the operator needs to know
which one routes.  AA and AP modes depend on the
modem route staying; a test asserting the wrong order here would surface as
"everything but the car network is unreachable".

### Name resolution: `mdns_adv`

The image has no avahi, and `carplay_mdnsd` is not a general resolver (it
advertises CarPlay's `_airplay`/`_raop`), so the unit had no name.  `src/mdns_adv.c`
(payload `bin/mdns_adv`) advertises

```text
<host>.local            A     the wlan0 address
_ssh._tcp.local         PTR   <host>._ssh._tcp.local (+ SRV, TXT)
_http._tcp.local        PTR   … with --http-port 8090
```

with `<host>` defaulting to `scourge-<last two MAC bytes>` (stable across reboots,
and it does not change when a DHCP lease does).  It is a **convenience layer
only**: in AP mode with client isolation, or behind a router that drops
multicast, the name will not resolve — the address (static or leased) stays the
primary way in.

```sh
/rw_data/bin/mdns_adv -i wlan0 --ssh-port 2222 --http-port 8090 -v
```

Both tools are covered by `tests/test_net_tools.py`: the DHCP exchange runs
against a scripted server through an injected I/O object, the responder's records
are decoded from its own wire bytes, and one live unicast query on `lo` proves
the socket path (multicast is not usable in every sandbox).

---

## Read-only vendor Wi-Fi dump

To collect the exact Wi-Fi driver and vendor control files for offline reverse
engineering, create an empty file named `dump_wifi_vendor` at the USB root and
insert the stick. The dump-only branch exits before the installer can write to
`/rw_data` or change the radio. It verifies that the stick root is a mounted
filesystem, then writes `wifi_vendor_dump/` on that stick with any files found
among `bcmdhd.ko[.xz|.gz|.zst]`, `cfg80211.ko[.xz|.gz|.zst]`, `wl`,
`rtecdc.bin`, and `nvram.txt`. It also captures module dependency maps, matching
module-load configuration, `/proc/modules`, read-only `iw phy`/`iw reg get` output,
and only bcmdhd/cfg80211-related `dmesg` lines (MACs redacted). File hashes and
source paths are in `manifest.txt`. It does not change radio state or reload a driver.

Leave the marker in place until you unplug the stick: the failsafe may rerun the
script when the new dump files change the stick contents, and the marker keeps
that rerun in dump-only mode. `nvram.txt` can contain board calibration or
hardware identifiers; keep the raw dump private and do not commit it. Remove the
marker later on a computer, not while the stick is still connected to the unit.

## Access point: method and purpose

`connmanctl tether` is refused by the vendor on this unit (`AP tether request
… rejected=1`, measured for hours on 2026-11-25), so the AP has two methods and
the default is the one that can actually work:

| key | values | meaning |
| --- | --- | --- |
| `ap_method` | `static` (default) / `tether` | `static` runs our own vendor-supplicant AP (`mode=2`) plus our own DHCP server (`packages/common/ap_dhcpd.inc`, the behaviour-identical extraction of Wifi1b's proven `--dhcpd`); `tether` asks ConnMan and keeps the vendor-refusal cooldown as a diagnostic |
| `ap_purpose` | `ssh` (default) / `aa` | `aa` refuses any band fallback: the phone only joins a 5 GHz AP, so an AA bootstrap stays on 5 GHz and fails loudly instead of silently moving to 2.4 GHz channel 6. The 5 GHz channel also has to be one the firmware has: `carplay_channel` defaults to **149** for 5 GHz (ch36–48 are not in this unit's firmware table) and `vendor_channel_prime()` still falls back to 149 if a unit refuses the requested one |

The sequence is Wifi1b's, step for step: validate SSID/key → regulatory domain →
AP config → interface up → supplicant → static address (10.42.0.1/24) →
readiness → DHCP (pool .10-.200) → owned firewall rules.

The daemon's actual AP-start check runs only when AP mode is requested: it waits for
`AP_WAIT_READY`, requires `ap_dhcpd_ensure()`, and logs `static AP: up ... freq=...`
only after the AP is ready. A client-mode install therefore cannot be treated as a
5 GHz AP startup test.

`/status` reports associated stations, not DHCP leases. It reads
`iw dev wlan0 station dump` first and checks the Broadcom `wl -i wlan0 assoclist`
when nl80211 returns an empty or unavailable table:
`ap_clients_known` distinguishes a measured zero from a failed measurement,
`ap_client_list` is a comma-separated list of associated station MACs,
`ap_client_list_truncated` marks a bounded list, and `ap_max_clients` is the
configured `carplay_max_sta`. Zero clients means the AP is up with no associated
stations; it is not itself an AP failure. ConnMan `tether=-1` means its Wi-Fi
property is unavailable, not that the static AP failed; only an explicit false
property is a disagreement.

A successful install skips the extra end-of-install radio dump after the daemon
binary is verified. Set `SCOURGE_DIAGNOSTICS=1` when invoking the installer to
collect it anyway; a failed daemon verification still captures the bounded report.
The much larger AA probe is already one-shot opt-in via the `aa_probe` or
`aa_probe_full` marker on the stick. Runtime AP readiness and watchdog checks are
not skipped.

`ap_role()` in `src/wifi_daemon.c` is the single decision point. Every identity,
band, service and watchdog rule derives from it; no call site repeats the old
`aa_ap || ap_purpose == AP_PURPOSE_AA` test.

| Role | `purpose=` | `app_info` | Band | CarPlay IE / iAP2 / mDNS / VBT | Watchdog contract |
| --- | --- | --- | --- | --- | --- |
| CarPlay | `carplay` | 1 | 5 GHz, one 2.4 GHz ch6 fallback allowed | **required** | AP ready **and** IE **and** iAP2 **and** mDNS |
| Android Auto | `aa` | 0 | **5 GHz only**, no fallback | off | AP ready only |
| Plain (SSH) | `plain` | 0 | 2.4 GHz allowed | off | AP ready only |

`/ap/start?ssid=…&method=static&purpose=<role>` selects the product; the legacy
`aa=1` query and the legacy `ap_purpose=ssh` config value still work — the latter is
migrated to `carplay` on load, because that is what it actually did before the split.
`/mode?value=carplay`, `/carplay/start` and `/carplay/restart` all pin the role to
`carplay` so an earlier plain/AA choice cannot survive a CarPlay button press.

Status carries `ap_role` (`carplay`|`aa`|`plain`) and `ap_role_note`, a sentence the
WiFi page renders verbatim, so the UI can never describe a different product than the
one the daemon is running.

The regulatory domain is the whole 5 GHz story, and on **this** unit (kernel
**4.1.27-abl**, measured 2026-11-25) only one of the three paths can work:

| path | status on the car |
| --- | --- |
| `regulatory.db` + `regulatory.db.p7s` in `/lib/firmware` | **inert** — cfg80211 only learned to read the signed database in 4.15. We still ship it (payload `firmware/`, upstream wireless-regdb pinned in `config/third_party.lock`, `scripts/fetch_regdb.py`, installed with a `.scourge-bak` and an `RGDB` magic check) because it costs nothing and any newer kernel uses it. |
| `ieee80211_regdom` hint (`/etc/modprobe.d/90-scourge-regdom.conf`, `HU`) | **read, but ineffective** — the module parameter is `HU` after boot (verified), yet 4.1 passes the regdomain request to **CRDA**, a userspace daemon that does not exist on this image, so `iw reg get` stays `country 00` (world) and world forbids 5 GHz beacons. |
| vendor firmware country (`wl -i wlan0 country HU`) | **works** — `wl -i wlan0 country` went `DE (DE/0) GERMANY` → `HU (HU/0) HUNGARY`. The FullMAC firmware keeps its own country table and never publishes it to cfg80211, so this is the lever that decides whether the driver will beacon on a 5 GHz channel. |
| `regd` — the CRDA stand-in (payload `bin/regd`, unit `regd.service`) | **rejected on the 2026-11-29 integrated AA AP run** — it sent `NL80211_CMD_SET_REG` for HU, but this kernel returned `EINVAL`; `iw reg get` stayed at `country 00`. Host tests do not prove that cfg80211 accepts this request on the car. The separate vendor `wl country HU` call still succeeded; do not conflate its firmware-country result with cfg80211's regdomain. |

`HU` is the owner's country (ETSI; same 5 GHz ranges as the vendor's own
`ccode=GB`, MICOM country EU). The daemon sets `iw reg set HU`, calls
`wl -i wlan0 country HU`, and logs both answers plus the resulting `iw reg get`
— `00` there is expected on 4.1 and is **not** proof that the AP cannot beacon;
the AP's own readiness probe is.

`src/regd.c` closes the CRDA hole. It is not a port of CRDA: no libnl, no RSA
verification (4.1 cannot verify the signature either, and the pinned upstream
pair is what makes the data trustworthy), and the rule flags are translated from
db2fw's compact bits to `NL80211_RRF_*` — the mapping was read off the shipped
database (world 5490–5730 MHz = NO-IR|DFS, 5250–5330 MHz adds AUTO-BW, HU
5945–6425 MHz = NO-OUTDOOR) and is asserted in `tests/test_regd.py`.

```sh
/rw_data/wifi/regd --dump --country HU        # the rules in the database
/rw_data/wifi/regd --dump-message --country HU # the exact SET_REG frame
/rw_data/wifi/regd --once --country HU        # hint, answer, verify (root)
/rw_data/wifi/regd --listen --country HU      # stay resident (CRDA-shaped)
```

Two facts measured on the car (2026-11-25) keep this in proportion: the vendor
firmware's channel table is `1–13 + 149,153,157,161,165` (**no ch36–48**), and
the 5 GHz AP does come up on **ch149** once the vendor chanspec is primed. So a
regdomain is not what makes 5 GHz possible here — it is what makes cfg80211's
view of the radio correct (HU allows 5725–5875 MHz at 25 mW with no NO-IR,
i.e. ch149..165 may beacon, while world keeps them passive), and it is what the
supplicant's own `set channel` needs when it is not handed a primed chanspec.

### HU AP attempt (2026-11-29)

> For the newer host-tested AP/client fix and current validation matrix, see the [session knowledge base](../../docs/28-session-knowledge-base.md) and [WiFi status](docs/STATUS.md).

The 2026-11-29 AA AP attempt requested HU, and the vendor tool returned `HU/0 HUNGARY`; `wl chanspec 149/20` was accepted (`0xd095`) and `iw dev wlan0 info` showed AP mode immediately before launch. The CRDA stand-in received `EINVAL` from `NL80211_CMD_SET_REG`, and `iw reg get` stayed at `00`. After launch the readiness probe still reported `state=1`, `role=0`, blank actual SSID, and `ap_active=false`; the collected supplicant log includes `nl80211: Could not configure driver mode`. Thus the vendor prime alone is not enough for this integrated `app_info=0` path. The manual ch149 beacon test used a different captured config with `app_info=1` and is not proof of AA readiness. Changing HU to DK is not a fix: the 5 GHz rule dumps are identical.

The attempted station recovery then failed to join the configured network: its trace reports `CTRL-EVENT-SCAN-FAILED`, `ap_scan=2` unsupported, and a rejected scan-less join. This is a separate recovery failure, not evidence that the AA AP started. The 2.4 GHz AA trial requested for later remains research-only; production AA still refuses silent band fallback.

The status and the Status card show `ap_method`, `ap_purpose`,
`ap_dhcp_pool`, `ap_dhcp_leases` and the **actual** band/channel, plus the AA
verdict ("Android Auto needs 5 GHz …") when `ap_purpose=aa` and the AP is not
on 5 GHz.

### AP/client recovery fix (2026-11-29, host-tested)

The failure above exposed two owner/configuration defects:

- `ensure_wifi_ready()` started a station supplicant immediately before the static AP launcher. The AP path then started another process for the same FullMAC interface. AP readiness now checks the managed radio without starting that station instance, and `supplicant_try()` stops the existing station owner before an AP role launch.
- Client mode used the unsupported `ap_scan=2` fallback after a scan failure. It now keeps `ap_scan=1` and writes `scan_ssid=1` so a hidden configured SSID can still be found by a normal directed scan. This is the public wpa_supplicant/nl80211 behavior as well: the ap_scan=2 warning and the need to stop a competing supplicant before AP/hostapd initialization are documented upstream/user reports.

The AP path now also returns a sanitized, key-free supplicant error tail when launch fails. These are host-tested fixes, **not yet car-validated**; the next car run must show a single supplicant owner, no `Could not configure driver mode`, and a working client join after AP teardown.


### AA AP car result and watchdog fix (2026-11-30)

Build `d182c0dfe54b8ba523ec00f2d5cf23870c3ca8aa2ea3f495c906770936e4bb30` **did bring up the integrated 5 GHz AA AP** on the car: ch149 / 5745 MHz, SSID `SCOURGE-AA`, address `10.42.0.1`, DHCP server active, and at least one DHCP lease was acknowledged. This is the first successful integrated AA AP evidence; it is not yet an AA phone/session proof.

The AP then collapsed roughly every 10–20 seconds because the watchdog still required CarPlay IE, iAP2 and mDNS for every `MODE_CARPLAY` apply. An AA AP intentionally has none of those. The log repeatedly showed a ready AP followed by `watchdog: CarPlay AP down; re-applying`, which stopped the supplicant and primed the interface again.

The watchdog is now purpose-aware: a ready AA AP requires only its AP contract, while real CarPlay still requires IE/iAP2/mDNS. Genuine AA AP loss still triggers recovery. The new build is `f54929f6af965be64fde8949d501629b3afd9d230185641a9ce077c71403846f`; regression/client/daemon tests and strict host compilation pass, but the watchdog fix is **car-pending**.

The attempted return to Client mode completed its mode transition, but the configured upstream `SCOURGE-HUB` was not visible (0 of 1 configured networks). That run cannot distinguish a client-recovery defect from an absent hotspot. Repeat with the upstream AP powered on.

## Wireless CarPlay

CarPlay mode does:

1. stop client mode and the OEM `supplicantmanager`,
2. load `cfg80211` / `bcmdhd`,
3. start and keep our own `/usr/sbin/wpa_supplicant -u -Dnl80211 -iwlan0`
   (the OEM manager otherwise leaves no supplicant for ConnMan),
4. start ConnMan AP tethering with the option form this vendor
   `connmanctl` actually parses:
   `connmanctl tether wifi on <ssid> <psk> --hidden no --frequency <freq>
   --maxsta <n> --appinfo 1`
   (the positional form is rejected with `unknown option`; `--appinfo 1`
   marks the AP as CarPlay),
5. add the CarPlay information element:
   `connmanctl tether_carplay_ie wifi on <manufacturer> <model> <name> <id> <btaddr>`,
6. start `carplay_iAP2.service` and `carplay_mdnsd.service` if needed,
7. set `ENABLE_WIRELESS_CARPLAY=true` in `/app/data/vbt/VBTConfig.json` and
   restart `vbtd` only if the file changed.

**Phone Projection** is available from the SCOURGE Apps registry when the
launcher and WiFi package are both installed. **Factory projection** sends the
native AppHomeScreen item event regardless of daemon status; starting the AA
AP only requests the network, not an AA session. The CarPlay control uses the
existing pairing route. When launched through SCOURGE Apps, Wi-Fi hides the
projection and Bluetooth controls; the old Wi-Fi tile path retains them until
the launcher migration is validated.

The read-only log tabs show recent allowlisted wireless AA daemon/WPP events,
Bluetooth SDP/RFCOMM and selected `vbtd` journal events, or USB accessory
detection plus matching
AppProjection journal events. Raw payloads, keys and phone identifiers are not
shown. Wired projection still uses the stock app; DLT-only messages may not
be present in journald. Neither a ready AP nor USB accessory enumeration
proves a projected session.

**Start CarPlay AP** (on the CarPlay AP tab) additionally:

1. enables Bluetooth powered/discoverable/pairable through the vendor `vbtd`
   CommonAPI adapter on the **session bus** (`/tmp/session_appmgr.env`),
2. reads the real Bluetooth address for the CarPlay IE,
3. starts the AP + iAP2/mDNS stack in the same action,
4. shows the address, discoverable/pairable state, and the iPhone steps.

On the iPhone use **Settings > Bluetooth > IONIQ5-CarPlay**, or
**Settings > General > CarPlay > Available Cars**. **Stop pairing** turns
discoverability off again.

If pairing reports “Bluetooth control unavailable”, the exact vendor D-Bus
name differs on that build; the diagnostic stick prints the session-bus names
and the adapter introspection XML so the candidate list can be updated.

### AP readiness and recovery

- Readiness requires a fresh AP role, the **actual** expected SSID from `iw`,
  WEXT or completed supplicant AP status, and a usable IPv4 address. ConnMan's
  configured `TetheringIdentifier` is not broadcast evidence. Conflicting or
  unsupported observations stay unknown. A recorded previous station address
  (`ap.station-ip`) is excluded, including across worker/daemon restarts.
- Startup requires three ready samples and allows up to 30 seconds for an
  interface/address to settle. A working AP is reused even if `Tethering=False`.
  An existing AP with a different SSID is not automatically torn down; use an
  explicit Restart or Stop/Start after changing settings.
- A single 5 GHz → 2.4 GHz fallback is allowed only if an AP was **never
  observed**, absence is confirmed, and teardown completes. A late AP blocks
  fallback teardown. `enabled_then_lost`, pending/unknown state, and permission
  errors do not cause a blind frequency retry. The watchdog backs off; pending
  observations receive a 30-second grace period, stale/unknown probes do not
  trigger radio resets, and recovery reuses an existing AP.
  - If a client-mode apply is still waiting for a station association, an explicit
    AP or Off choice cancels that worker and starts the requested successor. The
    UI leaves AP/Off controls available during this client join; AP-to-client
    transitions remain serialized to protect radio teardown.
- Explicit Stop, Restart and switching to client mode may stop a real AP, but
  must confirm actual non-AP state and `Tethering=False` before another enable.
  Off is not successful merely because the property is false.
- Active WiFi station services are disconnected through ConnMan during AP
  setup, not just the imported SSID. Cellular, unrelated technologies, saved
  profiles and persistent AutoConnect settings are untouched. Unexpected station
  association during startup is reconciled once; unresolved races fail safely.
- SSH's shared start path rechecks the requested role and address. CarPlay
  requires AP readiness, client mode requires association and matching ConnMan
  address readback. A station IP alone cannot start CarPlay SSH.

Status adds `ap_interface`, `ap_state` (0 unknown, 1 absent, 2 interface-up/pending,
3 ready), and `ap_tether_field` (-1 unknown, 0 false, 1 true). `ap_active` means
actual readiness. `observations_fresh` still governs every cached observation.
Stage-specific messages and sanitized `AP stage=` events retain startup history.

The old logs establish AP enable followed by a local D-Bus disconnect; they do
**not** establish who sent it or prove ConnMan property lag caused teardown.
The new logic removes that failure path without claiming to identify the caller.

### Firmware-verified command syntax

The car binaries were executed with the firmware's own loader to capture
their parser behaviour, not just their help text:

| Command | Verified form |
|---|---|
| AP tether | `connmanctl tether wifi on <ssid> <psk> --hidden no --frequency 5180 --maxsta 2 --appinfo 1` |
| CarPlay IE | `connmanctl tether_carplay_ie wifi on <mfg> <model> <name> <id> <btaddr>` |
| Client key | ConnMan agent flow: `agent on`, `connect <service>`, passphrase on stdin |
| `wpa_cli` | `wpa_cli -p /var/run/wpa_supplicant -i wlan0 ...` |
| `wpa_supplicant` v2.5 | no `-f`, no `-B`; `-u -Dnl80211,wext -i wlan0 -c <conf> -O /var/run/wpa_supplicant`; detached with `setsid`, PID captured by the launcher |

This build has **no `connmanctl config --wifi`**; the old command printed
`Error '--wifi': Invalid argument` and connmand then refused the connect
with `Not registered` because no agent was registered. The daemon now runs
the prompt-driven agent flow without logging raw interactive transcripts.

---

## Diagnostics

Rename `run_stuff_diag.sh` to `run_stuff.sh` on the stick and plug it in. It
writes `wifi_diag.txt` to the stick root and `/rw_data/wifi/diag.txt`.

### Screenshot of the home screen (SSH only)

No app or daemon code is needed for this: the unit runs **Weston 1.10** and the
firmware ships Weston's own screenshot client at
`/usr/libexec/weston-screenshooter` (the same tool the
`Fidel10/ioniq5-gen5w-car-tweaks` repository documents for its `docs/images`
captures, on the same 1920x720 panel). Over SSH, as root:

```sh
ssh car@<head-unit-ip> -p 2222 \
  'XDG_RUNTIME_DIR=/run/user/root WAYLAND_DISPLAY=wayland-0 \
   /usr/libexec/weston-screenshooter /tmp/shot.png'
```

Then pull the file: `scp -P 2222 car@<head-unit-ip>:/tmp/shot.png .` (or
`/rw_data/wifi/shot.png`, which survives a reboot).

Details that cost time if unknown:

- `weston` is started by `esinit` with `XDG_RUNTIME_DIR=/run/user/root`
  (mode 0700, so only a root client can connect); without those two variables
  the client prints `failed to create display` and exits.
- The socket is `/run/user/root/wayland-0`; `ls /run/user/root/wayland-*`
  if a second display ever shows up.
- With no argument the client writes `wayland-screenshot.png` into the current
  directory (`argc != 2` takes the built-in name); with one argument it writes
  to that path.
- It fails closed when the compositor does not expose the `screenshooter`
  global.
- The result is a **full-frame 1920x720** render: OEM theme, status bar, and
  whatever the home screen shows. Treat it as sensitive (SSID, IP, avatar) —
  blur before publishing, as that repository does (its captures were blurred,
  downscaled to 1280x480 and re-encoded without metadata).
- The stick install path deliberately does **not** capture anything: a capture
  during an install costs time and leaves a PNG on the stick that nobody asked
  for.

### AA route probe (SSH, not while the USB port is occupied)

The WiFi installer stages a read-only helper at `/rw_data/wifi/bin/aa_route_probe.sh`;
it does not run during install. Remove the stick, connect the AA dongle, start a
navigation route, then invoke it over SSH:

```sh
ssh car@<head-unit-ip> -p 2222 'sh /rw_data/wifi/bin/aa_route_probe.sh'
```

It records firmware/binary hashes and target process maps, then captures only
navigation-related D-Bus message headers for 12 seconds (no bodies or route text).
The report is saved at `/rw_data/aa/aa_route_probe.txt` and printed to the SSH
terminal; start or refresh a route during the capture window.

For an **opt-in AP trace**, use `run_stuff_apdiag.sh` instead. It is not run by
the installer or daemon. It captures 25 seconds of D-Bus **profile headers only**
for supplicant Disconnect/interface changes and WiFi technology property calls,
with best-effort sender → PID/executable/SMACK label/capability resolution.
Before/after snapshots include actual interface state, whitelisted ConnMan and
supplicant fields, build identity, and `get ap_scan`. It writes a new
`wifi_apdiag_<timestamp>_<pid>/` directory, never overwriting historical bundles.
It does **not** enable WLAN or trigger a restart: use the app's Restart button
manually during the capture if desired. Individual commands have deadlines;
the whole script is limited to 90 seconds (plus forced-kill headroom).

Vendor `timeout -k`, D-Bus profile mode, WEXT and `get ap_scan` support still need
car validation. Unsupported profile mode never falls back to raw message bodies.
Short-lived bus names may disappear before resolution; missing evidence is not
proof of an absent process or denial. No production `ap_scan` change is made.
Treat these exports as sensitive network/process metadata even without keys.

### Live console

On the 1920 (wide) layout the app content shifts left and a **live console**
appears on the right side of the page:

- **Daemon** / **Supplicant** tabs show the tail of `daemon.log` and
  `wpa_supplicant.log` (2 s refresh, auto-scroll);
- **Dump** writes a full log bundle to the stick immediately.

The console reads through `GET /logs?source=daemon|wpa|ssh`, which returns
only the last 16 KB, so it is cheap for the single-threaded daemon. On the
1280 layout the console is hidden (the content stays centred).

### Log dumps to the stick

The daemon also writes log bundles straight to the stick:

- **Automatically ~15 s after it starts** (so every install leaves a
  bundle behind), and **every 10 minutes while the WiFi/CarPlay apply
  keeps failing** — the failure state lands on the stick without anyone
  pressing anything.
- **On demand**: Status tab → **Save logs** (or `POST /logs/dump`, or
  `wifi_daemon --dump-logs`).

Each dump creates `wifi_logs_<timestamp>/` on the stick with:

```text
daemon.log           the daemon's own log
wpa_supplicant.log   supplicant output (why scan/connect/tether failed)
ssh.log              dropbear output
install.log          the installer's log
status.json          last status snapshot
config.conf          config with primary, secondary and CarPlay PSKs redacted
state.txt            build ID and monotonic timestamp; ps, connmanctl,
                      wpa_cli status/get ap_scan/scan_results, iw/iwconfig,
                      ifconfig, iptables, dmesg tail,
                     ENABLE_WIRELESS_CARPLAY
```

Only the newest 5 bundles are kept. The stick is detected via
`/proc/mounts` under `/media/usb`, `/media` or `/run/media` with no
filesystem-type whitelist (the car's exFAT is Tuxera **texfat**, which the
first version wrongly rejected) and remounted rw if needed. The bundle
includes `/proc/mounts` in `state.txt` so the mount layout is always visible.

It collects:

- `pcb_version`, `optUNECE`, `/tmp/no_unece`
- `wpa_cli` ping/status/networks/scan, `/etc/wpa_supplicant.conf`,
  `wpa_supplicant.log`, `iw list` AP-mode support
- `vbtd`, `/sys/class/bluetooth`, `VBTConfig.json`, the session-bus D-Bus
  names and `org.bluez.Adapter.Adapter` introspection
- `lspci`, `lsmod`, `dmesg` Wi-Fi lines
- `ifconfig`, `iw`, `iwconfig`
- `supplicantmanager` / `connman` / CarPlay service status
- `connmanctl technologies` / `services`
- `VBTConfig.json`, `USBSerial.txt`, BT address
- `iptables` rules
- QML hashes and payload markers
- daemon status/log

---

## Restore

Copy `run_stuff_restore.sh` over `run_stuff.sh` on the stick and plug it in.
It restores the pre-install QML, removes the WiFi QML/assets/service, removes
the `car` user, closes the firewall rule, and restarts `AppHomeScreen`.
Backups under `/rw_data/wifi/backup/` are kept; the live config and imported credentials are removed. The refreshed shared `HelloTile.qml` / `BatteryTile.qml` components and their blue icons are left in place; they are compatible with the Hello/Battery apps and are a theme fix, not WiFi state.

---

## VM validation

Earlier revisions were exercised against the real firmware in the project's
QEMU/KVM harness (vendor kernel + decrypted 260128 rootfs): vendor Qt 5.4
qmllint over every shipped QML file, the daemon on the guest kernel, the
tether/agent command forms against real connmand, the Home/Star session-bus
watcher, log dumps onto a real Tuxera texfat stick, full install/restore on
the real QML tree, and a real AppHomeScreen launch that loads the patched
qml_eco3.0 tree and draws the patched Advanced page with zero QML errors.
See `docs/FINDINGS.md` §5.2f.
Those historical runs do not validate the current audit fixes. The current
revision has host behavior/Qt6/fake-root coverage only; the vendor Qt5, real
radio, live SMACK policy and iPhone transitions must be tested again.

## Known limitations / risks

- Wireless CarPlay is not yet proven on this exact car. Apple authentication,
  the `SupportWirelessCP` persistence flag, or the stock Bluetooth trigger may
  still block it.
- `carplay_iAP2.service` runs `/etc/iap2_mod.sh`, which may switch the front
  USB port to gadget mode. If it is already running for wired CarPlay, the
  app leaves it alone; if not, test USB media afterwards.
- The OEM `supplicantmanager` is masked by the installer; a firmware update
  can reset `/etc/systemd/system` and undo the mask. The daemon's watchdog
  still stops a respawned manager, and the diagnostic reports the mask
  state.
- SSH password auth uses a known default password. Change it.
- The app is a QML page inside `AppHomeScreen`, not a separate AppLauncher
  app ID/process (same limitation as Hello/Battery).

### On-screen log history

Use **Logs** on the Wi-Fi page to open the full-width daemon console. Select
Wi-Fi, Supplicant, SSH, WPP or TCP relay, with an optional **Errors only** filter. Scrolling to
the top loads an older page; **Older** also works when a filtered page is too
short to scroll. **Latest** jumps back to the live tail. The console keeps the
viewport on the entry being read and only polls for new entries at the live end.

History is limited to the currently retained files, not a persistent archive.
If a log is truncated, use **Latest** to start with the new file contents. The
updated AA WIP runtime mirrors its WPP and TCP relay journal events into
private, 1 MiB-capped logs for this page. The journal remains available.

### SSH upgrade instead of USB

On an already provisioned, parked HU with trusted root-capable SSH and an
active Wi-Fi daemon, build the normal Wi-Fi payload, then run:

	normal_out="$PWD/packages/wifi/out/usb"
	make -C packages/wifi payload
	bash tools/wifi/deploy_hu.sh install USER@HU 2222 "$normal_out" "$HOME/hu-backups"

An optional final argument selects an existing OpenSSH control socket. The
script uses strict host-key checking. Restore the experimental AA runtime
before starting. The SSH session can drop when Wi-Fi restarts; the installer
runs as a detached systemd unit. After reconnecting, inspect the printed HU
stage directory's `installer.exit`, `run_stuff_result.txt` and `installer.log`
before treating the upgrade as successful. The exit code alone is not the
Wi-Fi service verdict.

The laptop gets a verified pre-install tar of installed QML, Wi-Fi assets,
binaries and the Wi-Fi unit, plus the HU stage/unit reference. It does not
copy Wi-Fi credentials, SSH keys, shadow files or full transaction state.
The normal installer still makes its own HU-side rollback backups, including
its metadata. Keep the laptop archive private; it is not a full HU restore
image. Only the Wi-Fi payload is deployed, not the experimental AA bundle.
