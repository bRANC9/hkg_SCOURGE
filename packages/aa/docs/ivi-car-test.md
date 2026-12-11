<!-- SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors -->
<!-- SPDX-License-Identifier: AGPL-3.0-only -->

# Parked-car AA display test: one attempt, compare with stock

**Question:** does the Wireless AA session reach audio, then hit an IVI collision
on its first video open? Does the camera still work afterward? Keep the factory
surface ID; this is a measurement, not a workaround.

## Capture and stop conditions

- Parked vehicle only. Verify the 360° camera shows a real picture with the AA
  WIP runtime absent and close the view normally. If it does not work, stop:
  collect the stock baseline only. Keep the laptop connected and have a normal
  head-unit reboot available if SSH or the display stops responding.
- Collect the baseline **before any AA install**. Record the HU's UTC minute,
  camera result and current boot/process IDs. Use one fresh file per capture:

      bash tools/aa/collect_display_timeline.sh USER@HU 2222 YYYYMMDD_HHMM baseline.txt ~/.ssh/car-hu.sock

- Do not use LayerManagerControl, weston-info, a screen recorder or another live
  compositor client on the car. The capture script reads existing files and
  process state only. It never starts or installs AA.
- After the baseline is healthy and the operator explicitly agrees to the live
  trial, use the existing WIP installer. Before pairing or opening projection,
  recheck the camera once, with AA installed but no phone session. **If the
  camera fails at this point, do not try video.** Save the relevant minute if
  SSH still works and restore; if the camera stays down, fully reboot with AA
  disabled and check it again.

## Hold after the phone-free camera failure (2026-12-11)

The stock camera worked before the trial. With no phone connected, the WIP
relay listened on 5277, SPP stayed idle, and 5278 never opened. The installer
rolled back. The owner reported camera loss during the launcher restarts; it
persisted after restore, even though AppCamera and AppHomeScreen had new PIDs
and Weston and the boot ID were unchanged. The retained window showed no new
IVI collision. Do not repeat this WIP trial as written.

The pinned WIP source starts 5278 when it constructs the AA DeviceManager;
its experimental app autostart is intended to construct that core ahead of the
first TCP accept. That is distinct from the NDG native WPP path. A missing
5278 therefore means startup was not verified, not that a phone was required
by design. Keep the installer gate in place. The hook is invoked by
`setBTConnectInfo`, requires the main thread and five seconds since library
load, and is not itself a timer. The installer now records phase/flag counts
for bytes appended during that attempt in `apphook-summary.txt` in the HU
backup directory, before checking the listeners and rolling back. Use it to
distinguish no callback, an early callback, and attempted interface creation.
The counters are diagnostic only; no pointers or raw records are exported.

After a full reboot and confirmed stock camera recovery, the next separate
control, if explicitly approved, is a single stock launcher restart with no
WIP DSO, gate, patched VBTD, phone session or active camera view. Capture before
and after. If the camera fails, stop and recover with a full reboot; no WIP A/B
on that boot. If the camera survives, that does not clear WIP activation or
prove the watchdog trigger. Do not automate this control in the AA installer.

### Stock-only control result (12:09 UTC)

After a full reboot the owner confirmed normal camera video. With the stock
AppProjection, liblinux and VBTD hashes verified and no AA runtime or gate,
one stock ApplicationLauncher restart reproduced a black 360° camera view.
The owner could still exit to Home. AppCamera, AppHomeScreen and AppProjection
had new PIDs; Weston and the boot ID were unchanged. The 12:11 UTC capture
contained no new AppProjection backtrace, IVI collision or watchdog marker.

This establishes that the launcher restart alone can trigger the camera
failure in this setup, without the experimental AA DSO, SPP or relay. It does
not explain the lower-level camera failure or rule out a separate AA-video
collision. Stop further launcher/WIP trials on this boot. Recover with a full
head-unit reboot while parked, then confirm normal stock camera video.

### Stock wired-AA and camera control (12:18 UTC)

After the recovery reboot, the owner confirmed that wired Android Auto and
the 360° camera both worked in the same session. SSH observed a USB Android
Open Accessory device, an unchanged boot ID, and the same Weston, AppCamera,
AppHomeScreen and AppProjection PIDs as before the control. AA WIP was absent.
The selected DLT window contained no matching IVI collision or Weston WDT.
This is a functional stock coexistence control, not a 4010 ownership trace;
it narrows the camera problem toward the launcher restart path, not AA in
all modes. Keep the known-bad WIP install path on hold.

### AppProjection-only restart: VM control

Run `1796991662288151823` used the unmodified vendor launcher on compat DRM.
The launcher accepted terminate and launch for AppProjection (app ID 110):
PID 251 exited and PID 256 replaced it, while AppLauncher (199) and Weston
(188) stayed alive. The [VM-only probe](../../../tools/vm/probes/aa-projection-restart.sh)
uses reduced startup groups and does not exercise camera hardware, VBTD,
AA video or listener 5278. No car installer path has been changed. Before
using this path for WIP installation or restoration, separately validate the
stock-only camera control on a parked car while monitoring AppCamera,
AppEarlyCamera, VBTD, Weston and the boot ID.

### Stock targeted restart on the car (12:22 UTC)

With USB AA disconnected and stock hashes verified, a single app-ID 110
terminate/launch replaced only AppProjection (3231 → 10298). AppCamera,
AppEarlyCamera, AppHomeScreen, AppLauncher, Weston and VBTD kept their PIDs;
boot ID was unchanged. The owner confirmed normal 360° video and return to
Home. This clears the stock targeted-restart control only.

The next WIP candidate uses that targeted restart for install and restore,
refuses a present wired AA accessory, and checks that camera/display peers
remain unchanged across the AppProjection restart. VBTD still restarts
separately. There is no full-launcher fallback. The listener and camera
checks remain mandatory, and this candidate is not yet validated on the car.

### Startup settle before the listener gate

The targeted installer now waits seven seconds after a successful targeted
AppProjection start while that process remains alive, letting the candidate's
five-second startup guard elapse before the existing 60-second 5278 wait.
It does not remove the guard, change the surface ID, or assume that another
AppProjection callback will arrive. If the process exits during settle,
the trial rolls back as before.

### Targeted WIP call timing

The targeted WIP trial returned to stock without disturbing the camera.
Its hook summary showed one main-thread callback before the five-second
startup guard, and no subsequent callback. The next controlled variant
keeps the guard and existing rollback, and allows a bounded 60-second
window for a normal Bluetooth reconnect before requiring 5278. A reconnect
may not produce another eligible callback; this is a timing test, not a
verified autostart fix. Do not open the projection view during the wait.

### Deferred startup experiment (host only)

The local 260128 QtCore exports the receiver-bound QTimer::singleShot method.
The standalone Qt 5 probe `packages/aa/tests/qt_deferred_start.cpp` verifies
that a timer invokes the slot once on the main thread after the delay,
and that a disabled or destroyed receiver does not start. No OEM objects
are used in this test. Before changing the candidate, verify on the vendor
VM that a live CAAPCtrl is the timer receiver, that its stock slot initializes
the correct DeviceManager, and that the delayed path preserves any required
DeviceInfo preparation without duplicating initialization. Only then resume
the parked-car trial with the targeted install/restore route. Do not remove
the startup delay simply to make the connector pass.

The host test also queues a local ping before arming the timer. The pong
must run on the main event loop; cancellation after the pong still prevents
startup. This is a main-loop liveness check only, not a radio probe, a proof
of OEM receiver readiness, or a replacement for the measured 5278 gate.

### Vendor Qt timer control in the VM

Run 1796992745884196948 executed `tools/vm/probes/aa-deferred-start-qt.sh` with
vendor Qt, Core application mode and no renderer. Two incoming requests
produced one callback after 5095 ms, and the destroyed object's timer did not
fire. GUI-mode qmlscene failed for lack of an EGL context; the Core-mode
control deliberately removes that dependency. This does not schedule an OEM
AppProjection slot or demonstrate a 5278 listener.

### WIP candidate idle control in the VM

Run 1796992840145881768 verified both stock fingerprints, bound only the
current WIP DSO in an isolated guest, and started unmodified AppProjection
against vendor Weston on DRM. With the opt-in gate present, the candidate
reported init/enabled/patched once and no callback. AppProjection stayed
alive; 5278 did not listen. The VM reproduces the no-listener state but
not the car's early callback, so it cannot yet validate a deferred callback
fix. No Bluetooth, synthetic phone or camera was attached.

### Persistence is a separate acceptance gate

The existing WIP bundle files survive reboot, but the bind mount, transient
services, radio guard and autostart target do not. New recovery state includes
the boot ID; status reports `install_boot=stale_after_reboot` rather than treating
an old state file as proof of activation. A reboot therefore does not yet
activate wireless AA. Do not copy the candidate over stock at boot.

First prove delayed startup and clean rollback in a single parked session.
Then test opt-in startup on a normal boot, without a full launcher restart,
with a stock fallback and no retry loop. Acceptance requires a real camera
image, AA audio and video, and recovery after disabling the opt-in across
separate boots. The previously observed camera recovery occurred with the
stock runtime, not with the WIP runtime active across reboot.

### CAAPCtrl read-only VM scan: blocked on stock exit (hold)

The disposable VM candidate now loads and starts AppProjection. The bounded
read-only vtable scan reached the Qt symbol resolution stage and then the
AppProjection process exited before a validated CAAPCtrl result. Earlier, a
40-second post-start scan also found no candidate. These results do not
confirm an OEM receiver, interface state or 5278 listener. Do not proceed to
the car deferred-call wiring until AppProjection can remain alive long
enough in the VM for a bounded read-only scan, or another startup control
reproduces the early callback.

### Direct launcher variants

Runs 1796995353255660288 (launcher variant 2 plus EGL/QV4 overlays) and
179699535325... show the stock launcher stayed alive for ten seconds, then
Weston trapped during the long scan and the prologue check found
AppLauncher, not the requested AppProjection. That is not a CAAPCtrl result;
it shows the direct-launcher scan path is still not a valid receiver control.
Do not use it to wire a delayed start.

### Managed lifecycle VM attempts (hold)

Compat boot now reaches a responsive shell and the staged tools payload is
mounted. However, vendor-lifecycle did not execute its script body through
the managed launch path: the serial capture ended before HARNESS output and
the launcher script remained staged unexecuted. This is not proof that the
vendor lifecycle fails; it is an unresolved VM harness path. Do not claim a
stock lifecycle pass, start AppProjection from this rig, or proceed to the
car delayed-start work on this evidence.

Split-storage run 1796996336920004863 then reached only the synthetic-volume
checks and failed before the lifecycle script output. No lifecycle PASS
follows from that run either.

### Remote-only CAAPCtrl validation (fix built, VM not yet validated)

The scanner was revised to use target_pid maps and to validate only by
process_vm_readv: it reads the CAAPCtrl vtable as data and checks the
target QObjectData q_ptr at offset 0 and the exact vtable slot 0, never calling a
target VA in the scanner. The QEMU observe guest also no longer invokes GDB/dlopen in the
target. The remote VM run still ended before the scan because AppProjection
exited during the observation window, and the payload mount diagnostic did
not execute the full loop. This is not a validated CAAPCtrl discovery, a
5278 result, or a delayed-start wiring. Do not install this on the car yet.

### CAAPCtrl static-data validation (offline only)

The scanner now checks the target QObjectData q_ptr at offset 0 and the
exact CAAPCtrl vtable slot 0 as data. It removes the earlier
vestigial static-data read as a gate and overlaps scan chunks by one pointer
so a candidate at a chunk boundary is not skipped. The delayed VM run still
ended because direct AppProjection segfaulted before discovery; this does
not validate a live CAAPCtrl, a 5278 listener or the delayed-start wiring.

### CAAPCtrl address-space fix (offline only)

The read-only scanner uses target maps and verifies the exact CAAPCtrl
vtable/slot 0 as data. It no longer calls target Qt addresses in the scanner
or follows a QObjectData meta-object field. The delayed QEMU scan still ended because direct AppProjection
segfaulted before discovery, so a validated CAAPCtrl, a 5278 listener and
the delayed-start wiring remain unproven. Docs describe the current
targeted AppProjection restart, not a full launcher restart.

### Close-out after the short-window VM scan

Run 1796998841424781323 found one vtable candidate and validated none with
the current remote scanner before the direct AppProjection process exited.
The candidate-only path was not changed to force a result. No live CAAPCtrl,
5278 listener, delayed-start wiring, reboot automation or parked-car WIP
trial follows from this outcome. Keep camera and wired-AA recovery paths
separate from this diagnostic branch.

### V4 targeted install with phone and camera success (15:10 UTC)

The updated v4 packet was installed with the targeted AppProjection restart.
After a small initial lag, the owner reported stable wireless Android Auto
for four minutes and the 360° camera also worked. SSH then showed the same
boot ID, current install state, open WPP session at `info_sent`, no boot/listener
failure and the same AppCamera/AppLauncher/Weston PIDs. The 5278 listener
remained open and the camera/AppProjection PIDs did not restart. This is a
single successful live session; long-term stability and reboot persistence
are not yet validated. Do not uninstall until the owner finishes the test. At 15:17 UTC the owner
reported brief audio stutter roughly every two minutes while the session,
listeners, boot and camera remained stable. Treat the occasional stutter
as a separate performance item; it does not invalidate this session.

## One projection attempt (on hold)

1. Let the phone connect normally. Record the time and whether AA audio plays.
2. Open Android Auto **once**. Record the minute and whether usable video
   appears, the session disconnects, or the HMI resets. No repeated taps or
   reconnects. If video is stable, exit AA normally and check the camera once
   while still parked. Stop at any black screen, restart or camera loss.
3. Run the same collector with a new filename (e.g. `aa-open.txt`), selecting
   the HU-clock minute of the event. If the step straddled a minute, capture
   both separately. On a failed or unsafe trial, do not retry in-session;
   restore the AA runtime, then confirm the stock camera works. Do not delay
   recovery for log capture if the HMI is unhealthy. After a reboot, collect
   retained DLT and backtrace evidence again instead of recreating the fault.

## Verdict

| Observation | Interpretation |
|---|---|
| Camera fails before enabling AA | Stock baseline failure; no AA trial |
| Camera works on stock, fails with AA idle | WIP activation alone is enough in this attempt; skip video |
| Audio works; video open adds an IVI collision or drops the session | Video-path failure; compare timestamp and boot/process IDs |
| Boot ID changes or a new Weston WDT marker appears | Reset; stop the trial even if SSH later recovers |
| Video works and camera still works, same boot | One successful trial, not long-term validation |

A DLT `P:2110 C:4010` line is a parent/child registration, not proof of a
live owner. `SID(2080)` alongside that line does not make the camera the owner.
A collision log without an ID is not proof that 4010 was the conflicting ID.
Zero matching events is inconclusive if the DLT files for that minute are
missing or incomplete. The reported boot reason is for the current boot.
