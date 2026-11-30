# 30 — vbtd / Android Auto Bluetooth bootstrap research

**Status: WIP (2026-11-29).** The live vehicle exposes the required SDP/RFCOMM symbols, and this repository contains the AA protocol codecs. The vendor callback adapter, actual service registration, and a phone-to-car session are not complete or validated.

Cross-subsystem index: [docs/28-session-knowledge-base.md](28-session-knowledge-base.md).

## Live vehicle evidence

- Read-only SSH inspection found the WiFi daemon active and vbtd running as /app/bin/vbtd-51 (the /app/bin/vbtd path resolves to the running image).
- Ran the installed /rw_data/wifi/bin/vbtd_api.target directly against the live vbtd executable. It reported sdp_api=true and rfcomm_api=true, with all four required symbols exported: SDP_CreateRecord, SDP_AddServiceClassIdList, SDP_AddAttribute, and RFCOMM_CreateConnection. The existing /rw_data/aa/bt_api.json report agrees.
- This proves dynamic-symbol visibility only. It does not prove the call ABI, successful SDP registration, a working RFCOMM data callback, or a wireless AA session.
- The inspection did not restart vbtd, attach a preload, or change Bluetooth state. The vendor executable was copied only to temporary storage for analysis; no OEM binary was added to the repository. Credentials and network details are intentionally omitted.

## Reverse-engineered call shape (inferred from the live ELF)

- An HSP2 listener calls RFCOMM_CreateConnection with service UUID 0x1101, a configured server channel, server/listen flag 1, MTU 0x80, a Bluetooth-address pointer, an output-handle pointer, and a callback pointer. This is a server-side example from the vendor's own profile, not an AA test.
- The function derives the RFCOMM DLCI from channel and server/client role; channel 8 is within the accepted channel range.
- The HSP2 management-callback body uses arguments shaped as event, port handle, and context. Its port callback forwards event data into the HSP2 state machine. These are disassembly-based inferences; the exact vendor typedefs and buffer-ownership rules remain unconfirmed.
- SDP_CreateRecord allocates and returns a record handle without visible input arguments. Internal profile code calls SDP_AddServiceClassIdList with a record handle, count, and UUID-list pointer.
- A vendor AVRC call site shows SDP_AddAttribute(handle, 0x0311, type=1, length=2, data pointer). The general shape is handle, attribute id, type, payload length, data pointer. Confirm sequence/UUID128 encoding before creating the AA record.
- Other exported candidates include SDP_AddProtocolList, RFCOMM_DataReq, RFCOMM_RemoveServer, PORT_SetDataCallback, and PORT_WriteData.

## Existing repository components

- packages/aa/src/aa_btboot.c: WPP start/info/connect-status messages and bootstrap state machine.
- packages/aa/src/aa_rfcomm.c: RFCOMM framing and head-unit multiplexer handling (SABM, PN, DLCI open, MSC, credits/UIH data).
- packages/aa/src/aa_sdp.c: AA service-record/PDU codecs; UUID 4DE17A00-52CB-11E6-BDF4-0800200C9A66, L2CAP PSM 3, and caller-supplied RFCOMM channel.
- These are transport/protocol components, not a vbtd adapter. tools/bttap/shim.c currently taps serial read/write for passive capture; it does not register an SDP record or route RFCOMM callbacks into aa_rfcomm/aa_btboot.
- make -C packages/aa check passes, including the local bootstrap/RFCOMM/SDP tests. These offline tests do not validate the vendor ABI or on-car behavior.

## AA HUD and active navigation

- The repository has NAVIGATION decoders for AA message IDs 0x8003–0x8007 and an observer/bridge in packages/aa/src/aa_bridge.c.
- The bridge maps supported maneuvers, step/destination distance, ETA, and text into queued Gen5W cluster CAN-frame/MICOM-TP payloads. The builders cover measured frame IDs 0x115/0x123/0x1E7 and text payload 0x049B.
- Crucially, aa_bridge.h states that it never writes CAN or calls D-Bus: a future sender must drain the queue. This is not yet a live HUD path. No active-navigation AA session was run in this investigation.
- After the Bluetooth bootstrap exists, the safe next check is a real phone session with navigation active, first observing decoded messages and queued outputs only. Do not enable a vehicle sender until each frame is independently validated and the car is parked.

## Current active-navigation report

The user reported that Android Auto navigation was active and confirmed that the car was parked. A 12-second, read-only system-bus capture was taken while that session was visible; no CAN/MICOM frame was sent and no service was restarted.

- 118 signal headers were seen; 85 matched MICOM/navigation/HUD/cluster/projection filters. The observed names were periodic NotifySpeedValueEvent, NotifyETCPeriodicAVNStatusEvent, and NotifyStationListUpdate. No NAVIGATION, HUD, cluster, or projection member appeared.
- One method-call header was seen; none matched the navigation/HUD filters.
- This does not establish that the stock AA HUD is inactive: the capture observed only the system D-Bus headers, not private AppProjection/CAN traffic or AA's encrypted session. It also does not validate the repository's WIP wireless bootstrap.
- Temporary capture files were removed from the vehicle after summarizing; no payload or route details were retained.

The repository's aa_bridge can decode decrypted NAVIGATION messages and queue HUD/cluster outputs, but it has no vehicle sender. A real HUD test still requires a safe source of decrypted AA messages and a separately validated, parked-car sender.

## Latest AA access-point attempt (2026-11-29)

The USB log from the integrated Android Auto AP attempt requested channel 149 / 5745 MHz with app_info=0. The vendor country call returned HU/0 and chanspec 149/20 returned 0xd095, but the CRDA-shaped regdomain request returned EINVAL and cfg80211 remained at country 00. The interface was AP immediately before supplicant launch, then the readiness probe found state=1, role=0, no actual SSID, and ap_active=false; the saved wpa_supplicant log includes “nl80211: Could not configure driver mode”. No 5 GHz AA AP or phone join was verified. The later station recovery also failed with the ap_scan=2/nl80211 warning. See packages/wifi/README.md for the measured details.

## AP/client code fix prepared (2026-11-29, host-tested)

The integrated AP path no longer starts a station supplicant before channel priming, and it stops the existing station owner before the AP launch. The client path keeps ap_scan=1 instead of the unsupported ap_scan=2 fallback, with scan_ssid=1 for hidden networks and clearer failure diagnostics. A fresh musl WiFi payload (build d182c0dfe54b8ba523ec00f2d5cf23870c3ca8aa2ea3f495c906770936e4bb30) was staged on the USB with MODE=wifi; manifests passed after remount and the stick was unmounted. This is not yet car validation. The next car run must prove the 5 GHz AP comes up and client mode reconnects afterward; then the separate vbtd bootstrap work can continue.

## AA AP stability result (2026-11-30)

The d182c0df car build successfully started the integrated AA AP: ch149 / 5745 MHz, SCOURGE-AA, 10.42.0.1, DHCP active and a lease acknowledged. It was then repeatedly torn down because the watchdog required CarPlay IE/iAP2/mDNS for AA mode. The f54929f6 build makes the watchdog purpose-aware and is host-tested; car stability validation remains pending. The attempted client return saw no upstream SCOURGE-HUB, so it is inconclusive rather than a proven recovery failure.

## CarPlay status

The WiFi package has CarPlay AP/client UI and daemon paths. This turn did not validate a live iPhone-to-car CarPlay session. A beacon/AP-start result alone is not a CarPlay-session proof; keep that validation separate from AA.

## Bootstrap adapter and host fake (2026-11-30)

The adapter now exists as code, with a host-side stand-in for the vendor stack, so it can be developed and proven without risking the unit's Bluetooth.

| File | What it is |
| --- | --- |
| `tools/aa/vbtd_abi.h` | The vendor ABI we act on: SDP and RFCOMM prototypes, event codes, callback shape. Every field is marked measured (live `.dynsym`) or inferred (vendor HSP2 call sites). |
| `tools/aa/aa_bootstrap.c` | The LD_PRELOAD adapter. Publishes the AA SDP record, opens the RFCOMM channel-8 server and bridges the WPP exchange to `aa_btboot`. Dormant unless `AA_BOOTSTRAP_RUN=1`. |
| `tools/aa/fake_vbtd.c` | `libvbtd_fake.so`: the same exported symbol names, logging, and a scripted phone that performs the WPP exchange. No socket, tty or radio. |
| `tools/aa/tests/test_bootstrap.py` | Builds both and runs the real adapter against the fake, asserting the record, the channel, the WPP flow and that the key never reaches a log. |

```sh
make -C tools/aa check      # PASS: AA bootstrap (SDP UUID, channel 8, WPP start+info, credentials, no key log)
```

Design points that matter:

- **The vendor owns RFCOMM.** vbtd runs the multiplexer and raises OPEN when the DLCI is usable, so what crosses `PORT_WriteData`/`PORT_ReadData` is the WPP payload, not a GSM 07.10 frame. `aa_rfcomm` stays for the case where we have to be the multiplexer ourselves; framing twice would corrupt every message.
- **The endpoint comes from the WiFi daemon.** `wifi_daemon` writes `/rw_data/wifi/aa_endpoint.conf` (0600) with `ssid`, `key`, `bssid`, `address`, `port` only while the **AA** role is up, and unlinks it on AP stop. The BSSID is the wlan0 MAC (`/sys/class/net/wlan0/address`, uppercased), which is also newly exposed as `ap_bssid` in the status JSON.
- **Still inferred, still needs a capture:** the RFCOMM event numbers, whether payload arrives as a data event or through `PORT_ReadData` (the adapter handles both and logs which fired), and the two WPP guesses in `aa_btboot.h` (field numbering, whether the length counts the message id).

## On-car one-shot procedure

1. Install the WiFi package; confirm `ap_bssid` is populated and the Android Auto AP is up and stable.
2. Select `aa` in `compose.sh` (interactive, or `sh packages/compose.sh /path/to/stick battery,wifi,aa`). It builds the target-ABI `libaa_bootstrap.so` and installs it dormant to `/rw_data/aa/bt/`; it does not restart vbtd.  For a no-SSH trial, put an empty `aa_arm` file at the stick root: the stage backs up and patches `/etc/setup_bt_patchram.sh`, and the wrapper/watchdog falls back to stock vbtd and disarms after two failed boots.  Add `aa_reboot` to arm without a full reboot: the AA stage consumes the marker, restarts vbtd through the wrapper, and checks the shim.  On success it does not reboot (only a short BT drop); on failure it leaves a request and the combo master reboots after all stages and diagnostics.  The marker is consumed first, so the stick left in cannot loop.
3. Park, and keep a recovery path: the adapter is opt-in and a failed start logs and leaves the vendor stack untouched.
4. With no `aa_arm` marker, start vbtd manually with `AA_BOOTSTRAP_RUN=1`, `AA_BOOTSTRAP_ENDPOINT=/rw_data/wifi/aa_endpoint.conf` and `AA_BOOTSTRAP_LOG=/rw_data/aa/aa_bootstrap.log` under `LD_PRELOAD=/rw_data/aa/bt/libaa_bootstrap.so`.  With `aa_arm`, the boot wrapper sets these and starts vbtd; no manual step is needed.
5. Read `/rw_data/aa/aa_bootstrap.log`: it must show the SDP record, `rfcomm: create channel 8` and the WPP messages. If it shows `symbol missing`, nothing was registered.
6. Pair an Android phone and start navigation.  A reboot does not disarm by itself: the `ARMED` marker lives in `/rw_data/aa`, so the trial stays active until restore or until two failed boots auto-disarm it.
7. Restore with the AA package's `run_stuff_restore.sh`; it removes the shim, helpers, `ARMED`/tries state and restores the backed-up `/etc/setup_bt_patchram.sh`, leaving vbtd/WiFi untouched.

**Do not run this while driving.** Restarting vbtd drops hands-free, media and BT CarPlay until it is back.

## Remaining work

1. Confirm the inferred ABI on the unit and reconcile it with `tools/aa/vbtd_abi.h`; a disagreement is one line in that header plus the adapter, not a redesign.
2. Decide how the bootstrap process talks to the session: today the adapter lives inside vbtd, so the TCP/TLS AA session would too. That is the next architectural choice.
3. A real TLS provider (the `aa_tls` seam has no cryptography) and the live `aa_wireless`/`aa_tcp` session glue.
4. HUD/NAVIGATION: observe decrypted messages and queued cluster bytes, then a parked-car-gated sender for 0x115/0x123/0x1E7/0x049B.
5. After the 5 GHz baseline works, run a separate, explicitly research-only 2.4 GHz AA trial. Do not add automatic fallback.
