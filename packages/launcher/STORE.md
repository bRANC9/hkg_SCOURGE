# SCOURGE App Store (launcher package)

The launcher hub can install SCOURGE packages from a remote release index
without a USB stick.  Nothing is built on the car: packages are prebuilt on
the maintainer machine (or CI), published as release assets, and the head
unit downloads, verifies and installs them with their own installers.

## Pieces

- apps/store.app — registers the App Store tile in the hub catalog
  (page AppStorePage.qml, icon store_icon_n.png).
- HomeScreen/AppStorePage.qml — lists index packages with their installed
  state; Install/Update buttons talk to the daemon below.
- src/store_daemon.c — scourge-store-daemon, a localhost-only HTTP
  service (127.0.0.1:8097) installed by the launcher payload as the
  scourge-store.service systemd unit.

## Daemon API

    GET  /health          liveness + version
    GET  /store/list      cached index merged with installed state
                          (installed, update, job status)
    GET  /store/status    current/last job {state, package, message}
    POST /store/refresh   fetch INDEX_URL into the cache (background)
    POST /store/install   {"id":"..."} download, verify, extract, install
                          (background)

Job states: idle, refreshing, downloading, verifying, extracting,
installing, done, error, persisted in status.json so the page can
poll across daemon restarts.

## Index format (store-index.json)

Hosted on GitHub Pages from bRANC9/g5w-l-auncher (the launcher + app
manager source home):
https://branc9.github.io/g5w-l-auncher-/store-index.json
The browseable registry page is https://branc9.github.io/g5w-l-auncher-/ .
One entry per package; url points at the zip (a whole USB tree:
run_stuff.sh at the zip root, payload/ below — exactly what
build_payload.sh produces), sha256 pins its exact bytes.  Registering a
package means publishing its zip, filling sha256/size with
make_store_index.py and committing the updated index in the g5w repo
(see its README).

    {"packages": [{"id": "wifi", "title": "Wi-Fi", "detail": "...",
                    "version": "2026-12-12",
                    "url": "https://github.com/.../wifi.zip",
                    "sha256": "<hex>", "size": 1234567}]}

Each package entry also carries a releases array (newest first:
version, date, url, sha256, size, notes).  The top-level
version/url/sha256/size mirror the newest release for older daemons.
The App Store page expands a package into its releases with dates and
change notes; installing sends {id, version} and the daemon installs
exactly that release (downgrades included).  Add releases with
scripts/make_store_index.py --add-release semantics (see the script
docstring); registering a package end to end is a pull request to
bRANC9/g5w-l-auncher — see REGISTERING.md in that repository.

## Trust model

- The daemon refuses to extract or install a zip whose SHA-256 differs from
  the index entry, then runs the payload's own run_stuff.sh with
  USB_DIR pointing at the extracted tree — the installer's internal
  manifest gate still applies.
- Successful installs drop a marker (installed/<id>.version), which drives
  the Installed/Update state in the list.
- The daemon binds loopback only and accepts no shell input from the page
  beyond a package id (validated [a-z0-9-]).

## Transport caveat

Downloads use busybox wget (the unit ships no curl) or a plain copy for
file:// URLs.  The vendor libssl is 1.0.2-era, so HTTPS to modern hosts
may fail certificate verification on the car; store.conf (written by the
launcher installer to /rw_data/launcher/store.conf, keys INDEX_URL,
WORK_DIR, PORT) can point at any http(s) or file:// mirror meanwhile.
A failed download surfaces as a job error state, never a half-install.

## USB bootstrap and self-update

The launcher itself installs from a pendrive exactly like a store
install: unzip launcher.zip onto the stick root (run_stuff.sh and
payload/ at the top level) and plug it in — the installer puts the hub
pages, tile and store daemon on the unit.  From then on the store
updates itself: a newer launcher release installed through the App
Store replaces the hub files and the daemon binary (via temp-file +
rename, safe while the old daemon runs) and restarts the service; the
UI picks the new pages up at the next deferred UI restart.  The same
zip is the store-v1 release asset for already-running units.  Wi-Fi
(including its SSH server) ships as the wifi package; Wireless Android
Auto adds the aa package on top of its AP.

## Bootstrap compatibility (SINON and usb2root)

Both alternative jailbreak foundations for the same Gen5W platform run
an arbitrary root script, and the SCOURGE payload tree plugs into both
through payload.sh:

- **SINON** (lu.cy/sinon) sets SMACK permissive and runs payload.sh from
the USB root as root.
- **usb2root** (CloudPapi/gen5w-s5w_l-usb2root) runs the payload() shell
  function of an encrypted VarUpgrade as root (AppEngineerMode).  Paste
  scripts/usb2root-payload.sh into poc.sh, keep the stick plugged in
  (the vendor automounter mounts it at /media/usb).

The shim finds the tree next to itself, or, when it was copied elsewhere
(usb2root keeps it in /rw_data/om), the mounted stick, then delegates to
run_stuff.sh.  The same stick works under either bootstrap and a plain
USB install.

The store itself does not depend on SINON: the daemon runs the
extracted tree's run_stuff.sh directly (as root, via systemd), and
payload.sh is ignored on that path.  SINON only matters for the first
install on a car that has no SCOURGE bootstrap yet.
