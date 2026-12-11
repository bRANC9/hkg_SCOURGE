# SCOURGE session knowledge base — 2026-11-29

**Purpose:** single resume point for the work collected in this session: USB preparation, WiFi AP/client recovery, Android Auto Bluetooth bootstrap and HUD research, CarPlay, Ambient, Battery, and validation. This is an index and evidence summary, not a replacement for the linked runbooks.

**Target:** Hyundai Ioniq 5 Gen5W_L EU, firmware 260128, x86-64 Linux, vendor kernel 4.1.27, Qt 5.4 / qml_eco3.0. Claims about other cars, regions, firmware versions, or Android S5W_M units do not transfer automatically.

> **2026-12-04 update:** the Wi-Fi / Phone Projection split, launcher visibility,
> icon fallback, Ambient log theme and SSH watchdog fix are summarized in
> [docs/35-wifi-projection-ui.md](35-wifi-projection-ui.md).

## Validation legend

| Label | Meaning |
|---|---|
| **Host-tested** | First-party unit/integration tests passed on the development host; no vehicle proof. |
| **VM-tested** | Exercised against the decrypted vendor rootfs/kernel/Qt in the lab; still not a car proof. |
| **Car-observed** | A read-only measurement or an actual operation was observed on the target car. |
| **Car-validated** | The complete named behavior worked on the target car, with evidence. |
| **WIP** | Missing implementation, incomplete integration, or required validation still outstanding. |

## Executive status

| Area | Current status | Strongest evidence / limitation |
|---|---|---|
| Root, failsafe, ordinary USB custom update | Car-validated | See docs/01, docs/08 and docs/17. |
| Combo USB build/sync/remount verification | Host + car workflow exercised | Manifests and baked stage digests pass after remount. Runtime success still depends on each stage. |
| WiFi client import and SSH | Car-observed; recovery WIP | SSH worked during investigation. The latest AP-to-client recovery fix is host-tested, not yet car-validated. |
| 2.4 GHz AP control path | Car-observed control success | Channel 6 worked as a radio/AP control; no complete iPhone CarPlay session proof. |
| 5 GHz ch149 radio prime | Car-observed | Vendor country HU and chanspec 149/20 succeeded; a separate manual ch149 beacon was observed. |
| Integrated Android Auto AP | **AP car-observed; stability fix car-pending** | Build d182c0df reached ch149 / 5745 MHz, SCOURGE-AA, 10.42.0.1 and a DHCP lease. The CarPlay-only watchdog then tore it down every 10–20 s; purpose-aware fix f54929f6 is host-tested. |
| Client return after AP | **Inconclusive car run; fix host-tested** | Mode transition completed, but upstream SCOURGE-HUB was not visible (0 of 1). Repeat with the hotspot on; ap_scan=1 + scan_ssid=1 are in use. |
| Wireless AA Bluetooth bootstrap | **Adapter written, host-proven; car-pending** | tools/aa: vbtd ABI header, dormant LD_PRELOAD adapter (SDP record + channel 8 + WPP) and a host fake vendor stack; the exchange passes on the host. The vendor ABI is still inferred, so the on-car run is the proof. |
| AA navigation to cluster/HUD | **WIP — no sender** | NAVIGATION decoders and queued frame builders exist; aa_bridge explicitly performs no CAN/D-Bus writes. |
| Wireless CarPlay session | **WIP** | AP/IE/iAP2/mDNS code exists; no live iPhone-to-car session was validated in this session. |
| Ambient app install | Car-observed OK, follow-up WIP | Install reported OK; later daemon was inactive and restore returned PARTIAL. |
| Ambient music reactive | Host-tested, car source unavailable | On-car audio probe found microphone PCMs only, no safe loopback/monitor. |
| Ambient factory light output | **WIP — no frame identified** | Read-only D-Bus capture found no ambient color/brightness command. |
| Battery data/commands | Host/VM + car observations, feature validation incomplete | I-CAN 0x2FC/0x326 and M-CAN command layouts documented; exact preheat cluster anomaly remains unproven. |

## Current USB state

- Device label: RIGIMG, exFAT. The sync script verifies copy -> sync -> unmount -> remount -> manifest check; a successful check is stronger than a page-cache-only md5sum.
- The stick was left unmounted after the latest WiFi update.
- Latest root selection: MODE=wifi. This means the next insertion runs only the WiFi stage, not the whole combo.
- Latest WiFi build: f54929f6af965be64fde8949d501629b3afd9d230185641a9ce077c71403846f (AA watchdog fix).
- Previous car-tested AP-start build: d182c0dfe54b8ba523ec00f2d5cf23870c3ca8aa2ea3f495c906770936e4bb30.
- The Ambient package is present and manifest-verified on the same stick. It is deliberately not selected for the current run: change MODE to ambient only for a separate controlled Ambient test after checking the prior PARTIAL restore.
- WiFi package manifests, all other package manifests, preflight helper hashes and master stage digests passed after remount.
- Older AP-attempt logs were preserved on the stick, including wifi_logs_20261129215943/.
- Do not assume an installer OK line proves a live AP, phone association, DHCP lease, or projection session.

Detailed deployment rules: docs/06-run-stuff.md and packages/wifi/docs/INSTALL-RESILIENCE.md.

## Hardware and bus facts

- wlan0 is a Broadcom FullMAC device. Firmware channel table measured on this unit: 1–13 plus 149, 153, 157, 161 and 165. Channels 36–48 are not available.
- Vendor country control and cfg80211 regulatory state are different. wl country HU succeeded while NL80211_CMD_SET_REG returned EINVAL and iw reg get remained country 00.
- can0 is I-CAN. Battery temperature/SoC/connector data are on 0x2FC and 0x326. M-CAN commands go through com.lge.car.micom /Can SetCANMicomRecv or SetCANFixedMicomRecv.
- Bluetooth is a userspace vendor stack: vbtd on /dev/ttyS0. There is no usable kernel BlueZ socket path for the AA SDP/RFCOMM server on this image.
- AppHomeScreen is the QML host. Custom pages are overlays below the 90 px menu bar, not independent apps or swipe pages.

## WiFi: measured failure and code fix

### Latest failed AA AP attempt

The 2026-11-29 log shows:

1. AP requested channel 149 / 5745 MHz with app_info=0.
2. Vendor country returned HU/0 HUNGARY and chanspec 149/20 returned 0xd095.
3. The CRDA-shaped regdomain request returned EINVAL; cfg80211 remained 00.
4. iw dev wlan0 info showed AP immediately before launch.
5. Readiness later reported state=1, role=0, blank actual SSID and ap_active=false.
6. wpa_supplicant logged nl80211: Could not configure driver mode.

This is not proof that ch149 or the radio is dead. A prior manual ch149 beacon worked. It does prove that the integrated AP sequence was not ready.

### Root causes addressed in code

- ensure_wifi_ready() started a station supplicant immediately before static AP launch, creating two owners for one FullMAC interface.
- The AP launcher then started another mode=2 supplicant without first releasing the station owner.
- Client recovery reused ap_scan=2 after scan failures even though this nl80211 build explicitly warns that the mode is unsupported.

### Prepared fix

- AP readiness checks the managed radio without spawning a station supplicant.
- The existing station supplicant is stopped before channel priming and again before AP launch if needed.
- Client mode recognizes and stops an AP/stale supplicant before starting the station owner.
- Client configuration stays on ap_scan=1. scan_ssid=1 supports hidden SSIDs through normal directed scans.
- Failed AP launch returns a sanitized, key-free supplicant error tail and actual interface role.
- Failure diagnostics report how many configured networks were visible after a scan, without treating an unavailable scan readback as proof that the hotspot is absent.

Public references are consistent with these failure modes: hostapd/nl80211 Could not configure driver mode commonly follows a competing wpa_supplicant, and wpa_supplicant itself warns that ap_scan=2 is not designed for nl80211.

**Validation:** build d182c0df passed the car AP-start test on 2026-11-30: ch149 / 5745 MHz, SCOURGE-AA, 10.42.0.1, DHCP server and a lease. The AP was then repeatedly torn down by a separate watchdog defect: the supervisor demanded CarPlay IE/iAP2/mDNS even for AA purpose. Build f54929f6 makes that contract purpose-aware; host regressions cover ready AA without CarPlay services, real CarPlay service loss, and genuine AA AP loss. The stability fix still needs a car run.

## Android Auto Bluetooth bootstrap

### What is proven

- Live vbtd exports SDP_CreateRecord, SDP_AddServiceClassIdList, SDP_AddAttribute and RFCOMM_CreateConnection. The installed vbtd_api.target reported sdp_api=true and rfcomm_api=true.
- Additional exports include SDP_AddProtocolList, RFCOMM_DataReq, RFCOMM_RemoveServer, PORT_SetDataCallback and PORT_WriteData.
- HSP2 call sites reveal a server-side RFCOMM_CreateConnection pattern: service UUID 0x1101, server channel, listen flag 1, MTU, BD_ADDR pointer, output handle and callback.
- SDP_CreateRecord returns an allocated handle. SDP_AddServiceClassIdList takes handle/count/UUID list. A visible SDP_AddAttribute call uses handle, attribute id, type, length and data pointer.

### What exists in the repo

- aa_btboot: WPP start/info/connect-status state machine.
- aa_rfcomm: RFCOMM framing and head-unit multiplexer (SABM, PN, DLCI, MSC, credits/UIH).
- aa_sdp: AA UUID 4DE17A00-52CB-11E6-BDF4-0800200C9A66, L2CAP PSM 3, RFCOMM channel record/PDU codecs.
- tools/bttap: passive UART capture shim, not an AA service adapter.

### What is missing

1. Exact vendor callback/data-buffer ABI and ownership rules.
2. Verified SDP sequence/UUID128 registration in the vendor database.
3. Channel-8 RFCOMM server bridged to aa_rfcomm and aa_btboot.
4. A safe source of AP IP/SSID/BSSID/key for the bootstrap.
5. Real phone capture and end-to-end wireless AA session.

A vbtd restart interrupts Bluetooth. Any adapter test must be opt-in, parked, reversible and separate from the passive bt_tap_run marker.

Full ABI notes and resume steps: docs/30-vbtd-aa-bootstrap.md.

## AA bootstrap adapter (2026-11-30)

`tools/aa/` now carries the Bluetooth half of wireless AA:

- `vbtd_abi.h` — the vendor ABI, with each field marked measured or inferred.
- `aa_bootstrap.c` — dormant (`AA_BOOTSTRAP_RUN=1`) LD_PRELOAD adapter inside vbtd: publishes the AA SDP record, opens RFCOMM channel 8, drives the WPP exchange through `aa_btboot`.
- `fake_vbtd.c` — `libvbtd_fake.so` with the same exported names and a scripted phone, so the adapter is developed without a radio.
- `tests/test_bootstrap.py` — runs the real adapter against the fake; asserts the AA UUID, L2CAP 3 + RFCOMM 8, the WPP start/info flow, the announced SSID/BSSID/key and that the key never reaches a log.

The endpoint is the WiFi daemon's job: it writes `/rw_data/wifi/aa_endpoint.conf` (0600) only while the **AA** role is up, removes it on AP stop, and now reports `ap_bssid` (the wlan0 MAC) in status.

Still car-only: the RFCOMM event numbers, which data path the vendor uses for payload, and the two WPP guesses in `aa_btboot.h`. `make -C tools/aa check` proves the contract on the host.

## AA navigation and HUD

- NAVIGATION message IDs 0x8003–0x8007 have decoders and host tests.
- aa_bridge turns supported fields into queued Gen5W cluster outputs: 0x115 turn, 0x123 approach bar, 0x1E7 destination and 0x049B text payload.
- aa_bridge does not write CAN or D-Bus. A separate sender is still required.
- During a user-reported active stock AA navigation session, a 12-second read-only system-bus capture saw 118 signal headers but no navigation/HUD/cluster/projection member. It mostly saw speed, ETC telemetry and radio updates.
- That observation does not prove the stock HUD was inactive: private AppProjection/CAN traffic and encrypted AA traffic were not visible.
- No repository HUD frame was sent. First validate decoded messages and queued bytes only; enable a sender only after independent parked-car frame validation.

## CarPlay versus Android Auto AP

Both can use the same radio, but they are not the same protocol or UI action:

The daemon now models three explicit AP products (`ap_role()`): `carplay`, `aa` and `plain` (SSH only). One radio role, three different contracts.

| Property | CarPlay AP | Android Auto AP | Plain AP (SSH) |
|---|---|---|---|
| purpose= | carplay | aa | plain |
| app_info | 1 | 0 | 0 |
| Band | 5 GHz, one 2.4 GHz ch6 fallback | 5 GHz only, no fallback | 2.4 GHz allowed |
| Bluetooth/bootstrap | CarPlay pairing/identity path | AA SDP + RFCOMM channel 8 bootstrap required | none |
| Post-AP services | IE + iAP2 + mDNS + VBT | none (WPP/TLS later) | none |
| Watchdog contract | AP + IE + iAP2 + mDNS | AP ready only | AP ready only |
| Current proof | AP control only; no live iPhone session | AP + DHCP car-observed; bootstrap bridge missing | not exercised on car |

## Ambient

### Current implementation

- Ambient daemon on 127.0.0.1:8094 with effects, transitions, optional audio reactivity and none/file/wled/micom backends.
- Default file backend is a dry-run. No factory MICOM template ships.
- UI provides Capture frames and Save to USB for read-only factory-bus discovery.
- Host tests: 22 daemon tests, 14 QML contract tests and installer round-trip tests passed.

### Car evidence

- 2026-11-28 install reported status=OK with tile+page injection.
- Follow-up found the daemon inactive. Restore returned PARTIAL with inject=failed and config=kept.
- 2026-11-29 capture ran with the daemon inactive. Two laptop beeps cued brightness then color adjustments.
- Introspection found IHU/radio MICOM interfaces and light-ish LCD/disc methods, but no dedicated ambient color method.
- Baseline: 60 signals, 31 MICOM. Interaction: 100 signals, one system method-call event, zero session method calls; no ambient/light/theme hit.
- On-car audio probe found only microphone capture PCM devices. It deliberately did not open a default PCM or cabin microphone.

### Next safe step

Inspect and repair the QML restore state, install the prepared Ambient payload in MODE=ambient, verify daemon/status/listener first, then repeat capture on a known factory Ambient settings page. Do not send a guessed MICOM frame.

Details: docs/24-ambient-capture-notes.md and packages/ambient/docs/HARDWARE.md.

## Battery

- I-CAN RX: 0x2FC for SoC/minimum cell temperature, 0x326 for charge connector/charging.
- M-CAN command envelope: [id hi, id lo, DLC=8, data0..data7].
- Preheat command 0x0C7 has measured start/stop bursts. Charge door uses 0x4A2.
- Cluster countdown uses 0x4E8 plus 0x4CC. The 0x4E8 payload carries tenths/unit, integer distance and destination flag.
- A countdown-like value observed during preheat is not yet proven to be caused by a specific bad frame. send_cluster_display() call order and values remain the next investigation point.
- Gear/Park data is advisory because 0x036 is unreliable/differs between vendor consumers.

Details: packages/battery/SPEC.md and packages/battery/docs/MICOM_WHITELIST.md.

## Tests completed in this session

| Suite | Result |
|---|---|
| make -C packages/aa check | PASS, including bootstrap/RFCOMM/SDP/navigation/cluster/session tests |
| packages/wifi/tests/test_regressions.py | PASS |
| packages/wifi/tests/test_client_path.py | PASS |
| packages/wifi/tests/test_daemon.sh | PASS |
| packages/wifi/tests/test_bttap_package.py | PASS (2 tests) |
| packages/wifi/tests/test_installation.py stock | PASS, including reinstall/restore and rollback failure cases |
| Ambient daemon tests | PASS (22) |
| Ambient QML contract tests | PASS (14) |
| Ambient installer tests | PASS |
| BT-tap self-test / target build | PASS; GLIBC ceiling verified |
| USB package/preflight/master digest checks | PASS after remount |
| Strict host compile of wifi_daemon.c with -Werror | PASS |

## Prioritized resume checklist

1. **Car: validate the AA watchdog fix.** Install MODE=wifi, start the AA 5 GHz AP, and confirm it stays up beyond the former 10–20 s teardown interval with SSID/channel/address intact. Then return to client with the upstream SCOURGE-HUB powered on and confirm association plus address/SSH.
2. **If AP still fails:** compare the new sanitized wpa_supplicant tail and interface role with the old Could not configure driver mode log. The 2026-11-30 run already proved AP+DHCP startup; focus on stability and genuine AP loss. Do not change regulatory country blindly; HU/DK 5 GHz rule dumps are identical.
3. **Car: Ambient controlled retry.** Repair/check restore state, set MODE=ambient, verify daemon and page before any capture or backend selection.
4. **AA bootstrap:** finish vendor callback ABI, then implement an opt-in SDP/RFCOMM channel-8 adapter. Keep it separate from passive BT tapping.
5. **AA phone validation:** capture a real Android phone bootstrap and resolve framing/field-numbering guesses before claiming wireless AA.
6. **AA HUD:** observe decrypted NAVIGATION and queued bytes first; add a parked-car-gated sender only after frame validation.
7. **CarPlay:** perform a real iPhone session test; AP readiness alone is insufficient.
8. **2.4 GHz AA:** after 5 GHz works, run a separate research-only trial. Do not enable automatic fallback without explicit opt-in.
9. **Battery:** trace send_cluster_display() on preheat start/stop and verify the 0x4E8 values/order before attributing the countdown anomaly.

## Documentation map

- Root/update/runtime: README.md, docs/06-run-stuff.md, docs/07-packages.md, docs/17-usb-update-confirmed.md
- WiFi implementation/evidence: packages/wifi/README.md, packages/wifi/docs/STATUS.md, packages/wifi/docs/FINDINGS.md
- AA protocol/HUD: docs/22-aa-core.md, docs/30-vbtd-aa-bootstrap.md, packages/aa/README.md
- Ambient: docs/24-ambient-capture-notes.md, packages/ambient/README.md, packages/ambient/SPEC.md
- Battery/MICOM: packages/battery/SPEC.md, docs/15-micom-commands.md
- UI contracts: docs/ui/styleguide.md, docs/ui/deployment-modes.md, docs/ui/APP_OVERLAY_CHECKLIST.md
