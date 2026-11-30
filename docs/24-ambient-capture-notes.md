# Ambient factory-bus capture — 2026-11-29

**Status: observation only; no brightness/color control was identified.** This records the on-car round so a later test can continue without treating a quiet trace as a working control path.

Cross-subsystem index: [docs/28-session-knowledge-base.md](28-session-knowledge-base.md).

## Setup and timing

- The Ambient daemon was not active during this round: no ambient_daemon process, ambient-daemon.service was reported as unknown, and /rw_data/ambient/status.json was absent. Existing state/backup files and the stored hw_capture.sh remained.
- Ran the stored two-phase capture to a temporary vehicle-side /tmp file (8-second idle baseline, then a 15-second interaction window), preserving the previous /rw_data/ambient/hw_capture.txt. The capture only observed buses; it did not send lighting commands or start the daemon.
- Played two laptop beeps during the interaction window as requested: first for brightness, second for color.

## Prior install/restore state

The USB records show an Ambient install result of status=OK with tile+page injection, but the later restore returned status=PARTIAL with inject=failed and config=kept. The follow-up daemon report showed the unit inactive; daemon log entries reported backend=none. The current package is therefore being staged for a controlled retry, not declared car-validated. Check/repair the QML restore state before plugging the prepared stick into the vehicle.

On 2026-11-29 the Ambient payload was built and added to the combo stick. It is present and manifest-verified, while the root selection remains MODE=wifi for the current WiFi test. Switch to MODE=ambient only for a separate controlled Ambient run; this preparation did not trigger an install.

## Result

- Introspection of /, /Ihu, /Radio, /Light, /Ambient, /Interior, /Theme, and /Setting returned com.lge.car.micom.ihu and com.lge.car.micom.radio interfaces. The light-ish method-name filter found SetHWLCDBackLightControl and SetHWDiscIndicationLEDControl; no dedicated ambient-color method was identified in those replies.
- Baseline: 60 system signals, 31 mentioning the MICOM service; mostly periodic NotifySpeedValueEvent and NotifyETCPeriodicAVNStatusEvent, plus radio station updates.
- Interaction window: 100 system signals, 1 system method-call event, 0 session method-call events. No light/ambient/theme filter hits appeared. The only distinct method-monitor member was NameAcquired.

## Interpretation and next check

This round did not identify a brightness or color command/frame. It does not prove that no such interface exists: the custom Ambient daemon was inactive, the capture covered only the listed paths/buses, and it is not established which control page produced the adjustments. If the adjustments were made on the SCOURGE Ambient overlay, first confirm its daemon is active; if they were made in the factory Ambient settings, repeat the capture on that page and verify the sliders visibly change. Keep raw target traces and OEM binaries out of the repository; this summary alone is retained.
