<!-- SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors -->
<!-- SPDX-License-Identifier: AGPL-3.0-only -->

# Native Wireless Android Auto candidate source

This is an Android Auto-only, **offline candidate build** path. SCOURGE keeps
its own Wi-Fi/AP daemon. The upstream text-only source is fetched into the
ignored third_party/gen5w-wireless-aa directory at commit
85ae4cfa010f343df90bf9de43955e290d9e92ff; its full SHA256SUMS manifest
is verified. The active build applies the combined rebased local patch
`native-aa-delta-v5.patch`; previous patch files remain for audit/history.
The upstream refresh split wifi1b into its own package and reorganized files;
the AA library builder and VBTD patcher sources are unchanged from 5097aad.

## Build candidates

With the owner-extracted stock rootfs at work/rootfs:

    make -C packages/aa native-candidates

This builds into ignored work/aa-native-candidates:

- liblinux-head-unit.candidate.so + a complete, preimage-checked delta-v5 JSON;
- vbtd-51.spp-tap.candidate + its generated helper blobs;
- candidate-sha256.txt.

The target checks the stock liblinux-head-unit.so SHA-256
11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267, stock
AppProjection SHA-256 8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3,
and stock vbtd-51 SHA-256 55e21d077082e97f56fb113a1d3b216c0f2e63aa02fc4cd754a6593bc6cec9e0.
It does not install, patch the rootfs, restart vbtd, or touch the car.

## Audit limitations

- On the current local toolchain (GCC 16.2.1 / Binutils 2.47 / Python 3.14.10),
  the hardened liblinux candidate repeated deterministically at SHA-256
  77bde7f7a092f64ac528a9001090494366178bc68a3f87dab53d60e7703a0f8f,
  MD5 80e00beed675c8c45f051ac6a20bf7c0. These differ from the documented
  placeholder and car-validated lib hashes; this is not a validated binary.
- The local patch adds a runtime byte-preimage guard for AppProjection's
  setBTConnectInfo entry (+0x91bb0), and restores that code page to RX and the
  optional sink strings to read-only after patching. The builder also pins the
  local AppProjection SHA above. This is a site guard, not a full runtime hash.
- The new PT_LOAD is still RWE; code-hook ABI/race assumptions still need
  independent review before any car test.
- The reproducible vbtd patch is 7be165556713dcd7529638a597fc735c0e28d00e1d689c388d4b8a397c8a91dc.
  The later car-reported connectable 459d9147… variant is not included upstream.
- The upstream README reports a 15-minute 1080p session, but no raw logs or
  test suite are included; that claim is not independently verified here.
- The local aa_vbtd_spp_daemon and aa_native_relay are host-tested, not yet
  integrated with an installed patched vbtd or native AppProjection listener.

Do not deploy these candidates. Car installation requires a separate review,
recovery plan, explicit owner approval, and on-car validation. Current phase
scope is Android Auto only; the final dual CarPlay/AA requirement is unchanged.

## Black screen and 360° camera triage

- **Artifact identity:** Upstream `REPRODUCIBILITY.md` at the pinned revision
  lists MD5 prefixes `9236fb6e…` (upstream car-validated reference),
  `fff56d4c…` (current upstream source with original phone AA ID, sink-ID
  variant), and `a538842c…` (placeholder ID). The local hardened build is a
  different artifact and needs its own validation. A mismatch alone does not
  diagnose a black screen; do not try to force a matching hash.
- **Apphook compatibility:** The local candidate builder sets
  `AA_APP_AUTOSTART=1`. The offline stock AppProjection matches the upstream
  owner reference: MD5 `d84b3bcacd95a8069a3d1a9fa5c3ba75`, and its first
  12 bytes at file offset `0x91bb0` are `41 57 41 56 49 89 ce 41 55 49 89 d5`.
  This is not a measurement of the live head unit. If the live AppProjection
  differs, do not enable the apphook on it.
- **Capture before changing state:** Record the live MD5s of AppProjection,
  liblinux-head-unit.so and vbtd-51, the AppProjection site bytes, and the
  presence (not contents) of `/rw_data/aa/aa_autostart_enable` and
  `/rw_data/aa/aa_sink_surface_id`. Capture the black-screen window in
  `/tmp/aa_projection.err` and relevant kernel messages. The upstream owner
  expects both override files absent for the baseline. The local experimental
  installer refuses an existing sink override (including a dangling symlink)
  rather than removing it or attempting to select a different surface.
- **An IVI surface collision was logged on the Ioniq 5 test:** the phone
  negotiated WPP with status 0, the TCP relay reached AppProjection, and the
  owner heard AA audio. Opening the AA view dropped the session;
  `/tmp/aa_projection.err` reported `surface_id is already assigned by another app`.
  The sink override was absent and the upstream shim documents a default of
  4010, but that log does not identify the colliding ID or its owner. Do not
  pick a replacement ID or change radio settings based on this evidence alone.
- **Rollback observation:** the first unmount reported a busy target after
  stopping ApplicationLauncher; retry succeeded. Stock DSO, active launcher
  and VBTD, absent AA state and closed relay/listener were verified over SSH.
  The owner reported that the 360° camera did not return after this in-session
  restore. Confirm the camera after a full reboot with AA disabled before any
  further AA trial.
- **Camera first:** Pause AA tests. With the owner, restore the verified stock
  components, confirm both override files are absent, reboot the head unit,
  and test the 360° camera with AA disabled. If the camera returns, the AA
  modifications are implicated, but the stock-baseline comparison alone does
  not distinguish the apphook from a surface clash. If it still fails on
  stock, investigate the camera separately before resuming AA tests.

### IPv4 relay firewall

The WIP installer opens TCP/5277 on the HU loopback and Wi-Fi AP (wlan0) without
pinning a phone IP. It does not open the AppProjection core port 5278 or add
an allow rule for other interfaces. The runtime manages a separate, nonpersistent
iptables chain and removes only its own rules on restore or install rollback.
It refuses to override the stock offline firewall mode. An old manual rule is
not owned by the installer and must be reviewed separately.

### Test runtime and radio mode

With the updated Wi-Fi daemon, the runtime's volatile radio guard blocks Wi-Fi
mode changes while the experimental AppProjection/VBTD runtime is staged or
active. Run the existing AA `restore` command before switching to CarPlay or
station mode. SSH settings and read-only diagnostics remain available. A
failed rollback keeps its recovery state for retry. The installer checks that
the keepalive registered SPP on the current candidate VBTD PID both before and
after the application launcher restart. The relay closes a session after 90 s
with no forwarded bytes (override: `--idle-seconds`), and bounds core connect
attempts at five seconds.

### WPP channel-list trial

The WPP 4.1 VersionRequest now advertises the measured AP centre frequency as
one packed entry, before the StartRequest. This is a protocol change in the
SCOURGE SPP daemon, not an import of the NDG native receiver. NDG's Inster
report is the motivation, not an Ioniq 5 validation:
https://github.com/cohaolain/ndg/blob/b8ff1bbc6c2734cdeba06b7a14c632788c096497/features/aa-wireless/README.md

Capture `event=wpp_version_response version_status=…` from WPP Logs or the
journal. An explicit nonzero status stops the attempt without rewriting the
phone's response. Status 0 confirms version negotiation only; correlate the
later WPP transitions, phone Wi-Fi association and relay accept/core-connect
with the visible projection outcome. RFCOMM closing after the handshake alone
is not proof of failure. Do not run NDG and the SCOURGE AA runtime together.

### Native-timing probe

Vendor-Qt runs 1796993654193471541 (binary) and 1796993687114577539 (stdout
capture) confirm QCoreApplication, the queued invoke and QTimer are loadable.
The reported slot elapsed time was 4755 ms, below the temporary 4900 ms
accept window, so the test failed its own bound. This means elapsed
processing and timer behavior must be measured before defining an acceptance
window; the result does not validate the OEM autostart slot or the 5278 listener.

### Collect display-reset evidence without contacting Weston

For the parked one-attempt procedure and stop conditions, see the
[IVI car test case](ivi-car-test.md).

Use the HU clock (UTC in the 2026-12-11 trial) and a fresh output filename:

	bash tools/aa/collect_display_timeline.sh USER@HU 2222 YYYYMMDD_HHMM timeline.txt

An optional final argument selects an existing SSH control socket. This reads
existing DLT files for the selected filename minute, an AppProjection backtrace
and current process metadata. It emits only selected markers, not raw logs.
The current boot reason is independent of the requested historical window.
No IVI client is launched; do not repeat LayerManagerControl on the car while
the trigger is unresolved. The 07:21 UTC window has the AppProjection backtrace
at :29, the Weston WDT signal at :35, and the next boot at :46. The camera-only
07:27 UTC control had no matching new marker or process restart. This does not
establish causality; investigation of the IVI client belongs in the VM.

### NDG comparison: factory video still uses surface 4010

The four local 260128 SHA-256 prefixes independently match NDG's published
fingerprints: AppProjection `8f0096bc`, liblinux-head-unit `11048155`,
libreceiver-lib `124796e1` and vbtd-51 `55e21d07`. See the [NDG receiver notes](https://github.com/cohaolain/ndg/blob/b8ff1bbc6c2734cdeba06b7a14c632788c096497/evidence/aa-native-receiver-stage1.md).
This establishes matching inputs, not matching GUI layers or camera behavior.

The stock AppProjection contains two `mfxsink display=2 ivi-surface-id=4010`
pipeline strings (1920×720 and 1280×720; file offsets `0x1b945f` and
`0x1b954f` point to `ivi-surface-id`). The WIP DSO exposes an optional sink
override; no override was present on the failing car. Thus using the factory
receiver does **not** by itself imply a different surface ID. A difference, if
observed, could be pipeline ownership, start/stop ordering, or GUI behavior.

The [vendor window-manager inventory](../../../docs/ui/reports/wayland-process.md#surface-ids--identity)
places 4010 in the playerengine/GStreamer pool, differentiating it from the
AppCamera Qt surface (2080), AppEarlyCamera (5000), and AppProjection Qt
surface (2110). These are configured identities, not observations of the owner
at the time of the collision. Prioritize a duplicate video-sink start or an
unreleased playerengine surface over an assumed direct camera-ID clash.

VM comparison order: (1) stock AppProjection plus compositor with no AA patch;
(2) factory wired AA if the VM can exercise it; (3) the existing WIP path in a
separate disposable run. Keep surface IDs unchanged and record which process
requests the surface, and when it is released, before drawing any conclusion.
For a run that reaches video, collect a monotonic timeline of surface-create,
surface-destroy, client PID, renderer start/stop, and projection view switches.
Check the idle baseline, first open, close/reopen, then repeat with a camera
transition only if that transition can be represented in the guest. Expected:
no duplicate create while the same ID is live, and a release before reuse.
Use compositor-side tracing or passive existing logs; keep introspection, if
needed, a separate VM-only variable. If the guest cannot reach real video,
report that limitation rather than infer camera compatibility from a listener.
No live IVI query or AA trial on the HU.

VM results (2026-12-11): the default input filenames are absent, but the
existing date-stamped vendor kernel, rootfs and tools images boot with explicit
paths. Run `1796975813196830553` confirmed matching unmodified AppProjection and
liblinux, the vendor IVI window-manager library and LayerManagerControl in the
guest; there were no DRM device nodes in this boot. Run `1796975869428655293`
started vendor Weston 1.10 under its headless backend with the IVI shell and
window-manager/controller modules. `weston-info` returned 0 and enumerated
`ivi_application`, `ivi_window_manager` and `ivi_controller`. This verifies the
headless compositor baseline only, not the stock launcher or video pipeline.
Neither run started AppProjection video, opened surface 4010 or exercised the
camera. The owner-referenced CloudPapi VM checkout currently returns 404 and
is not installed locally. As a fallback, a private initramfs rebuilt against the
booted compat kernel (7.3.8) restored virtio DRM without changing the repo pin.
Run 1796977958881971416 passed the visible Wayland/Qt Quick smoke; run
1796977986372756707 exposed card0/renderD128 and confirmed that vendor Weston
with the IVI shell and vendor window-manager/controller works on DRM with
pixman. This does not start the stock launcher or exercise H.264 decoding.
Run `1796978218229183995` started unmodified AppProjection on that DRM/IVI
substrate with client-side Wayland tracing and a minimal D-Bus environment,
without AppLauncher or a phone. It remained alive for the 16-second observation
window and bound `ivi_application`. There was no observed `surface_create` for 4010.
A running client and an IVI bind are not a video-session trigger. To compare
4010 ownership, the next gate is a real projection trigger in the VM (or a
separate, explicitly synthetic video-sink lifecycle test). Do not use this
idle observation to conclude that the ID is free or that the car bug is fixed.

Synthetic Qt run 1796978418728661345 made two sequential IVI application
requests for 4010 from separate client processes. The trace showed no
`surface_id is already assigned` in either run, but both clients aborted
before rendering (missing swrast/EGL context, exit 134). This is only evidence
that the VM trace can see requests for 4010. It is not a clean create/destroy
or reopen test, nor a stock projection or camera result. An EGL-independent
client is needed for a clean synthetic lifecycle control.

EGL-free run `1796978822834779461` used `tools/vm/probes/ivi-lifecycle.c` against
vendor Weston/IVI on compat DRM. A single client created surface 4010, waited
for a Wayland roundtrip, explicitly destroyed the IVI role and wl_surface, and
successfully repeated both operations on the same connection. Weston stayed
alive. This proves clean sequential ID reuse on that substrate; it does not
exercise buffers, video, separate overlapping owners, AppProjection or the
camera. Next isolate what happens to the existing owner during actual video
startup and teardown, rather than changing the default ID.

Vendor sink comparison: with the guest passwd fixture in place, run
`1796979184976058990` loaded the stock `mfxsink`, `mfxdecode` and `videotestsrc`
plugins. The sink advertises both raw video and MFX surfaces. Run
`1796979205510051632` then tried the stock sink with a short NV12 test pattern
and surface 4010, twice in separate processes. Both stalled before any
observed IVI create/destroy and reported a libva driver lookup failure; the
first also reported absent `/dev/media0`. Weston stayed alive. The runner's
PASS is for bounded diagnostic completion, not a sink/video pass. This VM's
virtio DRM/pixman is sufficient for the EGL-free control but does not supply
the vendor media device/VA path. Do not infer the on-car owner from this test.

### Collect one attempt before rebooting or restoring

The WIP SPP daemon and TCP relay emit structured events on stderr. On the HU,
use the journal timestamps to correlate the two units and AppProjection’s
`/tmp/aa_projection.err`; the relay `session` counter is local to its process.

```sh
journalctl -b --no-pager -o short-iso \
  -u scourge-aa-vbtd-spp-test.service \
  -u scourge-aa-native-relay-test.service
tail -n 100 /rw_data/aa/wireless-aa-state/keepalive.log
```

The WPP log reports state transitions and bootstrap errors. The relay reports
phone accept, core connect or failure, and closure with byte counts and socket
error codes. Neither logs payloads or credentials. A listening relay with no
`phone_accepted` event is not evidence that the phone reached it. Save the
needed time window before reboot: journal persistence is not assumed, and
`/tmp/scourge-aa-wpp-status` is only the latest snapshot. The WIP runtime also
mirrors the structured events into `wpp.log` and `tcp-relay.log` under
`/rw_data/aa/wireless-aa-state` for the Wi-Fi page, with a 1 MiB cap per file.
Restore does not delete these diagnostic logs. The new Wi-Fi daemon and QML
must be installed alongside the updated AA WIP runtime for in-car browsing.
