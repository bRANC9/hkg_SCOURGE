# 30 — vbtd / Android Auto Bluetooth bootstrap research

**Status: WIP.** Our adapter/session daemon are host-tested and remain car-unvalidated. An external owner reported Bluetooth/WPP/AP success on the same firmware (2026-12-05); that report stops at TCP/TLS 5288 and does not validate this repository’s fixed-channel adapter.

Cross-subsystem index: [docs/28-session-knowledge-base.md](28-session-knowledge-base.md).

## Live vehicle evidence

- Read-only SSH inspection found the WiFi daemon active and vbtd running as /app/bin/vbtd-51 (the /app/bin/vbtd path resolves to the running image).
- Ran the installed /rw_data/wifi/bin/vbtd_api.target directly against the live vbtd executable. It reported sdp_api=true and rfcomm_api=true, with all four required symbols exported: SDP_CreateRecord, SDP_AddServiceClassIdList, SDP_AddAttribute, and RFCOMM_CreateConnection. The existing /rw_data/aa/bt_api.json report agrees.
- This proves dynamic-symbol visibility only. It does not prove the call ABI, successful SDP registration, a working RFCOMM data callback, or a wireless AA session.
- That initial dynamic-symbol inspection did not restart vbtd, attach a preload, or change Bluetooth state. The vendor executable was copied only to temporary storage for analysis; no OEM binary was added to the repository. Credentials and network details are intentionally omitted.

- In the later native-receiver follow-up, the temporary `ListenSPP` registration was stopped after the test; vbtd was not restarted, no preload was attached, and the raw trace was deleted.

### Native HU receiver follow-up (2026-12-07)

- With the external adapter forgotten and the phone connected directly to the saved `Ioniq 5` BT bond, the live `serviceHFP` objects reported local UUID `0000111E-0000-1000-8000-00805F9B34FB` (HFP Hands-Free) and remote UUID `0000111F-0000-1000-8000-00805F9B34FB` (HFP Audio Gateway). Two objects existed; one was connected and one disconnected. The adapter reports `getDisableHfpOfNewDeviceAttribute=false`; that does not change the local HFP role.
- The AA UUID appeared only in HU-to-controller HCI writes, byte-reversed, and not in controller-to-HU reads; no AA SerialPort object/session appeared. This does not prove whether the phone made a generic SDP browse, but it does show no incoming AA-UUID search or AA RFCOMM session in this capture.
- Vendor `ListenSPP(AA_UUID, "Android Auto")` returned 0; `StopListenSPP` also returned 0. No fixed-channel-8 shim, preload, daemon restart, or persistent profile change was left behind.
- With the external adapter forgotten, a second parked-car probe registered `ListenSPP(0000111F-0000-1000-8000-00805F9B34FB, "Android Auto HFP AG")`; it returned 0. During the direct Ioniq 5 reconnect, the incoming UART text contained the HFP-AG UUID-16 SDP element in two read records, while the HFP-AG 128-bit UUID appeared in HU-to-controller writes. The AA UUID was absent from incoming reads, and no AA SerialPort node appeared. These are byte-pattern counts, not full SDP/RFCOMM decoding; the AT responder was not wired in, so HFP SLC was not established. `StopListenSPP` returned 0; the trace was removed and vbtd was not restarted.
- In a later 22-thread capture during direct reconnect, the HFP-AG UUID16 element again appeared inbound, but `AT+BRSF`, `AT+CIND`, and `AT+CMER` byte patterns appeared only in HU-to-controller writes from the existing HF client, not phone-to-HU. No SerialPort object appeared. This supports that the phone searched the generic 0x111F record but did not complete/connect the HFP-AG SLC; it is not a full HCI/SDP/RFCOMM decode. `StopListenSPP` returned 0, vbtd stayed running, and the raw trace was deleted.
- In a subsequent HFP-AG record probe, the outgoing UART trace contained an RFCOMM protocol descriptor, but no byte pattern matching the required ProfileDescriptorList entry (Hands-Free UUID 0x111E, version 0x0108). This is only a byte-pattern check, not full SDP decoding; the generic ListenSPP record may be missing/misencoding the HFP profile descriptor. The host-only `aa_sdp_build_hfp_ag_record` encodes the expected record but is not yet attached to the vendor listener.
- ADB was authorized. The installed Gearhead package was version `18.3.164954-release.daily`; the filtered recent logs showed no AA/HFP failure reason and showed Android freezing its `:car` and `:projection` processes.
- Static `readelf -Ws` inspection of the local extracted `work/rootfs/app/bin/vbtd-51` found 20 `BSA_Hs*` symbols and 49 `VBTHfpHf*` symbols, plus the `HfHandsfreeStub` implementation; it found no named `BSA_Ag*`, `BSA_Hf*`, `BTA_Ag*`, `BTA_Hf*`, `VBTHfpAg`, or `AgHandsfreeStub` symbols. The adapter D-Bus API also exposes no HFP-AG start/register method. A bounded host-only AT/SLC responder now exists in `packages/aa/src/aa_hfp_ag.c`, but it is not wired to vendor ListenSPP/UIPC or a live HFP-AG service. A simple SDP-only shim remains unsafe; the vendor transport and service-level connection must be proven before a car test. Absence of named API symbols is not proof that no hidden implementation exists.


### Offline vendor SPP data path (vbtd-51, 2026-12-07)

- Static symbol/call-site inspection shows `BrcmSppListenCmd` calling `BSA_DgListenInit`/`BSA_DgListen`. On an incoming open, `BrcmSppRxOpenEvt` opens a UIPC client with `BrcmSpp_uipc_cback`; that callback reaches `VBTSppManager::VBTSppReceivedDataCfm`.
- The outbound data route is also present: the generated SerialPort `SendData` method reaches `StackSerialPortStub::SendData` → `VBTSppManager::SendData` → `VBTSppSendDataReq` → `BrcmSppSendCmd`/UIPC. This is a promising generic RFCOMM transport for an HFP-AG SLC adapter, not proof it will be accepted as HFP AG.
- A receive bridge still needs a safe way to deliver the UIPC callback bytes to `aa_hfp_ag_feed`. The existing vbtd-63 CarPlay hook replaces the entire `VBTSppReceivedDataCfm` span and is explicitly build-only/unvalidated; do not treat it as a passive tap or port it to vbtd-51 without preserving the factory handler and adding the vbtd-51 hash/preimage gates.
- The new host-only `aa_spp_rx_event` / `aa_hfp_ag_bridge` modules decode this event shape, route HFP-AG bytes into `aa_hfp_ag_feed`, and emit replies only through a caller-supplied synchronous TX callback. Synthetic tests pass. They do not open D-Bus/UIPC, register `ListenSPP`, send a profile response to the phone, or validate the private event offsets against vbtd-51.
- `aa_sdp_build_hfp_ag_record` now host-encodes the standard HFP-AG service class UUID 0x111F, dynamic RFCOMM channel, and Bluetooth Profile Descriptor List Hands-Free UUID 0x111E/version 1.8. It is not registered in the vendor stack; the current ListenSPP record and channel have not been augmented with this descriptor.


### HFP-AG-only bootstrap probe (2026-12-08, host-tested; not installed)

The opt-in `AA_BOOTSTRAP_HFP_AG_PROBE=1` mode, still gated by `AA_BOOTSTRAP_RUN=1`, registers a separate HFP Audio Gateway record (service class `0x111F`, profile descriptor Hands-Free `0x111E` v1.8) and a channel-8 RFCOMM server. It routes PORT bytes through the minimal `aa_hfp_ag` BRSF/CIND/CMER SLC parser and does not request the AA AP, start WPP, or launch `aa_sessiond`. The host fake exercises fragmented AT input and verifies the SDP attributes and SLC-ready response. A target-ABI DSO built against the local rootfs reports max GLIBC 2.15 at `work/aa-hfp-ag-probe/libaa_bootstrap.so`; it was not copied to the car or activated.

This is only an HFP-AG diagnostic probe, not the final AA SPP transport and not proof that the phone will proceed to the AA UUID. Its fixed RFCOMM channel is distinct from the external-owner `ListenSPP` AA route.


### HFP-AG-only bootstrap probe (2026-12-08; host-tested, not car-validated)

`AA_BOOTSTRAP_RUN=1` plus `AA_BOOTSTRAP_HFP_AG_PROBE=1` selects an isolated probe mode in `tools/aa/aa_bootstrap.c`. It creates an HFP-AG SDP record (ServiceClassIDList `0x111F`, ProfileDescriptorList Hands-Free `0x111E` v1.8, RFCOMM channel 8), opens the server through the measured `RFCOMM_CreateConnection`/PORT API, and feeds PORT bytes to the minimal `aa_hfp_ag` BRSF/CIND/CMER responder. It deliberately does not start WPP, Wi-Fi/AP, TLS, or `aa_sessiond`; the ordinary AA mode stays unchanged.

The fake-vbtd test feeds a fragmented SLC sequence and verifies the record fields, AT replies, READY state, and absence of AP/sessiond activity. `make -C tools/aa check` passes. A target-glibc build was produced locally at `work/aa-hfp-ag-probe/libaa_bootstrap.so` (max GLIBC 2.15), but it has not been installed or loaded on the car. Activating it will require a controlled `vbtd` restart; no full vehicle reboot is expected. This probe establishes only whether the phone connects as HFP-HF and completes SLC; it does not advertise the AA UUID or join Wi-Fi.
## Reverse-engineered call shape (static REA/Ghidra: vbtd-51 and vbtd-63)

- An HSP2 listener calls RFCOMM_CreateConnection with seven arguments: service UUID 0x1101, server channel, server flag 1, MTU 0x80, a non-null local BD_ADDR, output-handle pointer, and management callback. The function dereferences/copies the address even for a server; the shim obtains it with BTM_GetLocalDeviceAddr. This is a vendor server example, not an AA on-car test.
- The function derives the RFCOMM DLCI from channel and server/client role; channel 8 is within the accepted channel range.
- REA/Ghidra on both vbtd-51 and vbtd-63 confirms the HSP2 management callback shape (event, port handle, vendor context): event 0 is connected, 0x10 disconnect, and 0x18 retry/failure. HSP2 registers a separate PORT event callback and mask 0x8201; event bit 0 triggers its PORT_ReadData drain.
- SDP_CreateRecord allocates and returns a record handle without visible input arguments. Internal profile code calls SDP_AddServiceClassIdList with a record handle, count, and UUID-list pointer.
- HSP2's service registration call site also calls SDP_AddUuidSequence(handle, 0x0005, 1, &0x1002): attribute 0x0005 is BrowseGroupList and 0x1002 is Public Browse Root. The helper takes 16-bit UUID values and builds each UUID element plus the sequence. Without this attribute, an otherwise-created record can be absent from generic SDP browse.
- A vendor AVRC call site shows SDP_AddAttribute(handle, 0x0311, type=1, length=2, data pointer). The general shape is handle, attribute id, type, payload length, data pointer. This direct form takes the child data element body: SDP_AddUuidSequence itself calls SDP_AddAttribute with type=SEQ and no outer sequence header.
- Offline disassembly also confirms btu_init_core calls sdp_init, which clears the whole sdp_cb before BTE_InitStack initializes its profiles. The shim already waits for the Bluetooth task/readiness; the remaining car-side check is whether the AA BrowseGroupList/UUID is visible after the subsequent vendor profile registrations.
- Other observed port APIs include PORT_SetEventCallback(handle, callback), PORT_SetEventMask(handle, 0x8201), PORT_ReadData(handle, buffer, max_len, &read_len), and PORT_WriteData(handle, buffer, len, &written_len). Both read/write return status 0 on success. PORT_SetDataCallback is a distinct two-argument API used by BTA-DG; the AA adapter follows the HSP2 event/read path instead.

## Existing repository components

- packages/aa/src/aa_btboot.c: WPP start/info/connect-status messages and bootstrap state machine.
- packages/aa/src/aa_rfcomm.c: RFCOMM framing and head-unit multiplexer handling (SABM, PN, DLCI open, MSC, credits/UIH data).
- packages/aa/src/aa_sdp.c: AA service-record/PDU codecs; UUID 4DE17A00-52CB-11E6-BDF4-0800200C9A66, L2CAP PSM 3, and caller-supplied RFCOMM channel.
- tools/aa/aa_bootstrap.c is the opt-in vbtd adapter; it publishes the SDP record, opens channel 8, drains HSP2-style PORT events into the WPP state machine, and starts the separate session daemon when credentials are ready. tools/bttap/shim.c remains a passive serial capture tool.
- `make -C tools/aa check` and `make -C packages/aa check` pass, including the fake-vbtd ABI test and session-daemon tests. These are host observations/tests; they do not prove a live phone connection.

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
| `tools/aa/vbtd_abi.h` | The ABI used by the adapter: RFCOMM management callback, local address getter, HSP2 PORT event mask, and status/out-length I/O prototypes, derived from both 51/63 HSP2 call sites. |
| `tools/aa/aa_bootstrap.c` | The opt-in LD_PRELOAD adapter. Publishes the AA SDP record, opens the RFCOMM channel-8 server with the local BD_ADDR, and handles HSP2 PORT events/read/write through `aa_btboot`. Dormant unless `AA_BOOTSTRAP_RUN=1`. |
| `tools/aa/fake_vbtd.c` | `libvbtd_fake.so`: the same exported symbol names, logging, and a scripted phone that performs the WPP exchange. No socket, tty or radio. |
| `tools/aa/tests/test_bootstrap.py` | Builds both and runs the real adapter against the fake, asserting the record, the channel, the WPP flow and that the key never reaches a log. |

```sh
make -C tools/aa check      # PASS: AA bootstrap (SDP UUID, channel 8, WPP start+info, credentials, no key log)
```

Design points that matter:

- **The vendor owns RFCOMM.** In HSP2, `RFCOMM_CreateConnection` takes seven arguments (service UUID, SCN, server flag, MTU, non-null local BD_ADDR, output handle, management callback); the seventh callback is not the PORT data callback. HSP2 separately registers `PORT_SetEventCallback` and mask `0x8201`, then reads payload with `PORT_ReadData(handle, buf, max_len, &read_len)`. The paired `PORT_WriteData` call also takes an out-length pointer; both port I/O functions return status 0 on success. The adapter now follows this HSP2 route and reassembles WPP across port-read chunks.
- **The endpoint comes from the WiFi daemon.** `wifi_daemon` writes `/rw_data/wifi/aa_endpoint.conf` (0600) with `ssid`, `key`, `bssid`, `address`, `port` only while the **AA** role is up, and unlinks it on AP stop. The BSSID is the wlan0 MAC (`/sys/class/net/wlan0/address`, uppercased), which is also newly exposed as `ap_bssid` in the status JSON.
- **Still needs a live phone capture:** whether a real phone accepts this vendor-side schema, connects over RFCOMM, sends WPP on this listener, joins the AP and completes the session TLS handshake. Static analysis of the car's encoder/parser does not prove phone behavior.

### Static Ghidra WPP contract (EU 260128, 2026-12-05)

REA/Ghidra analyzed the shipped `liblinux-head-unit.so` (SHA-256 `11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267`) and its generated-protobuf dependency `libreceiver-lib.so` (SHA-256 `124796e1c62220f62471d4ea8fb0372fdf90049aca698cd2284c594d26541718`). These observations settle the **car-side** WPP contract:

- `RfcommManager::sendMessage` at `0x128fb0` writes the big-endian body length at bytes 0–1, the big-endian message ID at bytes 2–3, then the protobuf body; it writes `body_length + 4` bytes. The message ID is **not** included in the length.
- `sendStartRequestMessage` at `0x12bf40` constructs message 1 with IP field 1 and port field 2. `sendStartResponse` at `0x12bbb0` constructs a success response with IP field 1, port field 2, and status field 3. `handleStartResponse` at `0x129eb0` requires status field 3 and treats value 0 as success.
- `handleConnectStatus` at `0x12a600` consumes status field 1; 0 is success, 1 is unsolicited, and -1 through -8 are named failure statuses.
- Generated parsers in `libreceiver-lib.so` confirm StartRequest fields 1/2, StartResponse status field 3, ConnectStatus field 1, and InfoResponse fields 1–3 as length-delimited values plus field 4 as an enum. The receiver parser skips field 5 as unknown; `WifiSecurityMode_IsValid` accepts value 8.
- The shim default now uses body-only framing and StartResponse field 3. The scripted host phone uses those vendor-observed choices. The public/APK-derived alternate layouts remain compatibility paths; the fake test is not a live-phone capture.

A live wireless SDP query on 260128 found no AA record, even though the old shim
logged success at handle `0x10000`: that handle answered as the vendor Device
Identification record. The ELF constructor runs before `vbtd` starts; sleeping
there delayed the initialization that cleared the SDP and RFCOMM tables.

  The opt-in shim returns from its constructor, waits up to 20 seconds for the
  controller and vendor Device Manager, and posts registration on the Bluetooth
  task. The host fake exercises this readiness gate and the corrected HSP2 port
  API shape. On the unit, still verify the AA UUID and RFCOMM channel 8 over SDP,
  then confirm management event 0, PORT data events and WPP traffic in the log;
  static HSP2 analysis alone does not prove that the AA service behaves identically.

## Legacy on-car one-shot procedure — fixed channel 8 (superseded for the current field path)

> **Do not use this as the next wireless-AA field procedure.** The external owner’s later car run used vendor `ListenSPP`, which assigned RFCOMM channel 3; the phone rejected the custom channel-8 shim with `DM`. WPP/AP succeeded through a separate `vbtd` tap/responder, then failed because TCP/TLS 5288 had no listener. The tap implementation is not published. Our Wi-Fi daemon already writes the same `aa_endpoint.conf` contract, so copying the fork’s AP script is unnecessary.

1. Install the WiFi package; confirm `ap_bssid` is populated and the Android Auto AP is up and stable.
2. Select `aa` in `compose.sh` (interactive, or `sh packages/compose.sh /path/to/stick battery,wifi,aa`). It builds the target-ABI `libaa_bootstrap.so` and installs it dormant to `/rw_data/aa/bt/`; it does not restart vbtd.  For a no-SSH trial, put an empty `aa_arm` file at the stick root: the stage backs up and patches `/etc/setup_bt_patchram.sh`, and the wrapper/watchdog falls back to stock vbtd and disarms after two failed boots.  Add `aa_reboot` to arm without a full reboot: the AA stage consumes the marker, restarts vbtd through the wrapper, and checks the shim.  On success it does not reboot (only a short BT drop); on failure it leaves a request and the combo master reboots after all stages and diagnostics.  The marker is consumed first, so the stick left in cannot loop.  Add `aa_select` to patch the factory SystemPopup USB dialog into a **Wireless Projection** chooser (Android Auto / CarPlay buttons, BT/AP line); restore reverts the vendor QML from its backup.
3. Park, and keep a recovery path: the adapter is opt-in and a failed start logs and leaves the vendor stack untouched.
4. With no `aa_arm` marker, start vbtd manually with `AA_BOOTSTRAP_RUN=1`, `AA_BOOTSTRAP_ENDPOINT=/rw_data/wifi/aa_endpoint.conf` and `AA_BOOTSTRAP_LOG=/rw_data/aa/aa_bootstrap.log` under `LD_PRELOAD=/app/lib/libaa_bootstrap.so`. With `aa_arm`, the boot wrapper uses the rootfs shim at `/app/lib/libaa_bootstrap.so`; no manual step is needed.
5. Read `/rw_data/aa/aa_bootstrap.log`: expect the SDP record, `rfcomm: create channel 8`, management event `0` (connected), PORT event bit `0x1`/read counts, and WPP messages. A missing symbol, empty local address or nonzero PORT status means the session did not reach WPP.
6. Pair an Android phone and start navigation.  A reboot does not disarm by itself: the `ARMED` marker lives in `/rw_data/aa`, so the trial stays active until restore or until two failed boots auto-disarm it.
7. Restore with the AA package's `run_stuff_restore.sh`; it removes the shim, helpers, `ARMED`/tries state and restores the backed-up `/etc/setup_bt_patchram.sh`, leaving vbtd/WiFi untouched.

**Do not run this while driving.** Restarting vbtd drops hands-free, media and BT CarPlay until it is back.

## Remaining work

1. The fixed channel-8 shim is not the demonstrated field route; the external owner reports vendor `ListenSPP` chose channel 3. Do not repeat the shim trial as a substitute.
2. The current `aa_sessiond` is AAP-framed and is not a WPP raw-TLS listener on 5288. A WPP TCP transport and a safe native `AppProjection` start path remain unimplemented.
3. For an authorized phone run, capture the WPP version actually used (legacy IDs 1/2/3/6/7 or newer 4/5/11), then separately verify AP association, raw TLS on 5288, AA frames and visible video.
4. For HUD/NAVIGATION, observe decrypted messages and queued cluster bytes, then separately validate any parked-car-gated sender for 0x115/0x123/0x1E7/0x049B.
5. After a successful 5 GHz baseline, run the separate, research-only 2.4 GHz AA trial. Do not add automatic fallback.

## WPP/TCP interoperability research (2026-12-06)

The phone-side reverse-engineering reference [mrmees/open-android-auto: WiFi Projection Protocol](https://github.com/mrmees/open-android-auto/blob/main/docs/channels/wifi-projection.md) describes both the legacy flow and the newer Android Auto 16.1–17.3+ path. The current path adds `WifiVersionRequest`/`WifiVersionResponse` (WPP IDs 4/5) and `WifiSetupInfo` (ID 11); legacy IDs 2/3/6 remain for compatibility, while StartRequest/StartResponse use IDs 1/7. `aa_btboot` now has offline codec-only APIs/tests for 4/5/11, but the runtime `aa_bootstrap` adapter still selects only legacy 1/2/3/6/7. The modern setup-token/version fields are caller-supplied; no values are invented. Do not infer the phone’s version from the external car report: that capture observed the legacy 7/2/6 exchange.

The phone-side reference describes TCP establishment followed by TLS with the phone as TLS server and HU as TLS client; normal AA framing follows the TLS handshake. The code here is not a drop-in implementation of that WPP TCP leg: `aa_session` encodes `SSL_HANDSHAKE` records inside AAP control frames (`aa_session.c`), while `aa_sessiond` accepts TCP and feeds those AAP frames. `aa_tls_openssl` has the right client role but uses memory BIOs for the AAP handshake. The repository now has a host-tested socket-level WPP TLS client primitive, but it is not wired into a 5288 listener/session daemon or AA frame parser. A complete path still needs raw TLS over the accepted TCP socket followed by AA framing. This is host-code evidence, not a phone test.

SBC/APK prior art is architectural, not directly installable here. The public [f1xpl/openauto](https://github.com/f1xpl/openauto) Bluetooth service advertises the AA UUID, but its inspected `AndroidBluetoothServer.cpp` only logs an accepted peer; it is not a complete WPP/media server. [Auto4Android](https://github.com/DigitalDistraction/Auto4Android/blob/main/docs/wireless-wpp.md) uses a companion APK and proxy for Android Auto 17.4 startup on a different GM topology. Neither is a drop-in for Hyundai’s native `AppProjection`; no third-party code was copied.

**Offline confidence boundary:** the local WPP codec, fake-phone exchange, AP endpoint contract, AA/AAP session and TLS primitives have host tests. The remaining unsupported join is the native `AppProjection` start call (or a new raw-WPP-TLS transport plus video renderer). Therefore these tests raise confidence in individual protocol pieces, not to 50% for a full on-car image.


## Local Ghidra verification against the pinned rootfs (2026-12-06)

The local `work/rootfs` files match the published EU 260128 fingerprints checked for this route, including:

- `liblinux-head-unit.so` SHA-256 `11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267`
- `libreceiver-lib.so` SHA-256 `124796e1c62220f62471d4ea8fb0372fdf90049aca698cd2284c594d26541718`
- `vbtd-51` SHA-256 `55e21d077082e97f56fb113a1d3b216c0f2e63aa02fc4cd754a6593bc6cec9e0`

Ghidra 12.2 on the local binaries confirms this native call chain in `liblinux-head-unit.so`:

1. `CAndroidAutoMain::setWifiConnectionInfo(path, WifiInfo)` at `0x1472b0` calls `DeviceManager::setWifiConnectionInfo(WifiInfo)` (`0x15ee00`), then `DeviceManager::startBluetoothConnection(path)` (`0x161e10`).
2. The setter stores the `WifiInfo` in `RfcommManager` (`0x129250`). `startBluetoothConnection` finds/updates `DeviceInfo` for the socket path and calls `RfcommManager::start(path)`.
3. `DeviceManager::startTcpConnection(path)` (`0x15f3f0`) refuses when the socket-path `DeviceInfo` is absent, `mWifiService` (`this+0x79`) is zero, or the manager lacks its TCP/RFCOMM objects. On success it obtains the Wi-Fi endpoint, attaches `DeviceInfo` to the `TcpServer`, and calls `TcpServer::start(ip, port)`.
4. `TcpServer::openSession` (`0x141520`) opens `AF_INET/SOCK_STREAM`, binds the supplied address/port and listens; `TcpServer::run` accepts peers and reports events. This confirms the native listener setup, not the TLS handshake or visible-video path.

Additional Ghidra findings in `liblinux-head-unit.so` narrow the service gate:

- `CAndroidAutoInterface::setInstanceIWifiProjectionServiceCB` (`0x169c10`) forwards the callback to `CAndroidAutoMain::setInstanceIWifiProjectionServiceCB` (`0x1468b0`). A non-null callback sets `CAndroidAutoMain+0x80835`, stores the pointer, and calls `DeviceManager::setWifiService(true)`; that setter writes `DeviceManager+0x79`, which `startTcpConnection` checks.
- `CAndroidAutoMain::initOptionalServices` (`0x14b1b0`) creates `LinuxWifiProjectionEndpoint` only when the callback flag is set; it obtains `WifiInfo` and passes it as `CarWifiCredentials`.
- `DeviceManager::sendStartWifiResponse` (`0x15fc80`) calls `startTcpConnection(path)` only when its `isPossibleWirelessStart` input is true.
- No resolved direct caller for the callback setter was found. The existence of the method is not a way to invoke it from another process; exact AppProjection object/callback creation remains unresolved.

In `vbtd-51`, `PersistenceInterface::GetSupportWirelessAA` is at `0x682490`; local disassembly shows `xor eax,eax; ret` (with the stack guard), so it returns false. This agrees with Fidel’s report.

Ghidra also narrows the native service gate:

- `CAndroidAutoInterface::setInstanceIWifiProjectionServiceCB` (`0x169c10`) forwards the callback to `CAndroidAutoMain::setInstanceIWifiProjectionServiceCB` (`0x1468b0`). A non-null callback sets `CAndroidAutoMain+0x80835`, stores the callback, and calls `DeviceManager::setWifiService(true)`; that setter writes `DeviceManager+0x79`, which `startTcpConnection` requires.
- `CAndroidAutoMain::initOptionalServices` (`0x14b1b0`) creates/initializes `LinuxWifiProjectionEndpoint` only when the callback flag is set; it obtains `WifiInfo` and passes it as `CarWifiCredentials`.
- `DeviceManager::sendStartWifiResponse` (`0x15fc80`) starts the native TCP server only when its `isPossibleWirelessStart` input is true; `startTcpConnection` then requires the socket-path `DeviceInfo` and `mWifiService`.

This makes the integration gap specific: a phone-visible WPP response is not enough; the correct callback object, RFCOMM socket path, `WifiInfo` layout, and wireless-service flag must reach the native interface. The direct caller of the callback setter was not resolved, so changing `GetSupportWirelessAA` alone is not a validated fix. No vendor binary was patched.