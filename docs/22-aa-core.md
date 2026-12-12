# 22 — The AA core: one Android Auto implementation, two transports

TARGET: Ioniq 5 Gen5W_L (Linux), firmware `260128` (EU), stock projection
`AppProjection`. This document records the decision behind `packages/aa` and
the order of work. **The AA core is not activated on the car.** The frame/protocol
layers are offline-tested; there is no live repository AA phone session or HUD sender.

Current evidence: [vbtd bootstrap research](30-vbtd-aa-bootstrap.md) and the
[session knowledge base](28-session-knowledge-base.md). Ambient observations are
recorded separately in [docs/24](24-ambient-capture-notes.md).

## 1. The problem this answers

Two owner-visible gaps remain when a ready-made wireless Android Auto dongle
sits in the stock USB port:

- **Navigation does not reach the cluster or the HUD.** Turn-by-turn is an AA
  *NAVIGATION* data exchange from the phone; what the Gen5W cluster/HUD shows
  today is produced by the factory navigation stack (`com.mnsoft.navi.canservice`
  → micom cluster frames), not by AA.
- **No battery state of charge in Google Maps.** Maps only plans EV routes when
  the head unit advertises an electric vehicle and keeps sending a vehicle
  energy model plus connector state.

A transparent dongle cannot fix either: both are messages the phone accepts
only *from the head unit*. The head unit's own projection stack speaks wired
AA only and offers no extension point. Two properties therefore have to be met
by our own code: it must sit inside the AA session, and it must serve the wired
and the wireless case without two protocol implementations.

## 2. Decision

Implement one Android Auto core with a transport seam:

| Layer | Scope |
|---|---|
| Shared: frame codec | `aa_wire` — header/size field, fragmentation, bounded reassembly, strict validation |
| Shared: channel vocabulary | `aa_channels` — channel IDs, control message IDs, feature names |
| Shared: session | control channel (version, service discovery, channel open, ping, focus), channel multiplexing |
| Shared: features | EV energy toward the phone, navigation extraction, video/audio/input |
| USB-only | AOAP accessory handshake, bulk endpoints, gadget descriptors |
| Wireless-only | Bluetooth RFCOMM bootstrap, 5 GHz AP + DHCP, TCP listener, TLS server role |

Nothing above the transport may know which one is in use. That is what makes
the feature work affordable: the EV and navigation code is written and tested
once.

Evidence for the split: aasdk commit
`046b3b381595509d0939fa84b14a90978f46ff63` implements the same core over a USB
transport and a TCP transport with one messenger, and `aa-proxy-rs` runs the
same protobuf core over both. Both were read as protocol references only —
**no code is vendored, copied or derived**, and neither tree is a dependency.

## 3. Routes considered

| Route | What it means | Verdict |
|---|---|---|
| A — upstream dongle | Keep a commercial wireless-AA dongle in the stock USB port | No work, but cannot deliver cluster navigation or EV data |
| B — bridge dongle | Own hardware between phone and head unit: wireless on the phone side, USB AOAP gadget on the head-unit side, payload passed through | The tractable implementation route: no decode, no projection window, stock USB untouched |
| C — the AA stack on the unit itself | The head unit speaks AA to the phone and renders it | Rejected twice over: no OEM AA receiver to reuse, and §5b-2 showed the owner's dongle already provides the receiver — we would be rebuilding a working thing |
| D — pass-through middle (§5b-2) | A device between phone and head unit that forwards every channel and answers SENSOR itself | **The plan**: the head unit keeps rendering (proven working), we supply the car state it cannot know, and no video is ever decoded |

Route B is why the transport seam matters: the bridge is the only process that
uses *both* transports, so a single core is not a stylistic choice there, it is
the assembly. Route C would reuse the same core if it is ever attempted.

### Why BlueZ is not shipped to the head unit

Shipping BlueZ is technically possible and practically the wrong trade:

- **The controller already has an owner.** `vbtd -d /dev/ttyS0 -p
  /tmp/bt_patchram.hcd` opens the HCI over `ttyS0` and loads the patchram
  firmware. A second HCI owner is not a coexistence problem but a hijack: the
  vendor daemon loses the device, and with it hands-free telephony (HFP),
  media (A2DP/AVRCP), phonebook (PBAP) and the Bluetooth leg of the wireless
  CarPlay handshake. Those are safety- and legality-relevant features.
- **The runtime environment fights back.** The rootfs is vendor glibc 2.25 with
  SMACK (`onlycap`), the kernel is the 4.1.27 vendor fork, and `bluetoothd`
  expects D-Bus system policy, udev rules and its own `hciattach` sequencing
  instead of the vendor patchram path. Everything we install there has to be
  maintained against an image we do not control, and a vendor update can undo
  it silently.
- **We would own the whole Bluetooth surface forever**, not just the 40 lines of
  SDP registration the AA bootstrap needs.

So the order of preference stays: (1) ask the vendor stack for an RFCOMM channel
if it exposes one (socket or D-Bus) - `aa_probe.txt` collects exactly that;
(2) route B, where BlueZ runs on hardware we control and the head unit sees only
USB AOAP; (3) shipping BlueZ, only if (1) and (2) both fail and the owner
accepts losing the vendor BT profiles.

## 4. Where the two missing features live

| Feature | Layer | Source of truth |
|---|---|---|
| EV energy model + connector state | Shared feature, SENSOR channel | `I-CAN 0x2FC` SoC, `0x326` connector/charging — already decoded by `packages/battery` (`packages/battery/SPEC.md:53`) |
| Turn-by-turn to cluster/HUD | Shared feature (extract), head-unit side (deliver) | AA navigation data in, then the unit's own cluster path: `com.mnsoft.navi.canservice` (`packages/battery/docs/MICOM_WHITELIST.md:156`) and the cluster frames Battery already sends (`0x4E8`/`0x4CC`) |

Both are why a pass-through dongle cannot work: on route B this lives in our
bridge, in route C on the unit, but never in a transparent accessory.

## 5. Checkpoints

| ID | Work | Status |
|---|---|---|
| AA1 | Frame layer + channel vocabulary + strict/ASan tests | **Done offline** — `packages/aa`, `make check` passes |
| AA2 | Protobuf wire codec + control-channel state machine (version, auth, discovery, channel open, ping, shutdown) | **Done offline** — three test programs pass normally and under ASan/UBSan |
| AA3 | TLS seam (provider contract, handshake sequencing, bounds) + session glue (frames in/out, encryption table, queue) | **Done offline** — a scripted phone drives the whole negotiation; five test programs pass normally and under ASan/UBSan |
| AA4 | SENSOR channel: start handshake, value events, EV energy model toward the phone | **Done offline** — aa_bridge accepts a validated Battery-owned aa_sensor_vehicle snapshot and pushes it through the request-gated session; `aa_vehicle_status` parses the Battery `/status` object, but the current status has no pack capacity, so `aa_dump status` refuses it and `aa_dump ev-model` remains the probe. No runtime transport calls the provider yet |
| AA5 | NAVIGATION: turn-by-turn extraction and cluster delivery plan | **Host-only bridge seam tested** — aa_session decrypts and dispatches NAVIGATION messages to aa_bridge; the bridge queues measured 0x115/0x123/0x1E7 frames and bounded 0x049B text payloads. aa_dump nav-* inspects the five supported shapes. No MICOM/D-Bus/CAN sender is wired; on-car writes remain behind the stationary gate (§6 gate 4) |
| AA5b | Gen5W cluster bytes (aa_cluster): pure MICOM frame encoding for 0x115 turn, 0x123 bar, 0x1E7 destination and 0x049B text payload | **Done offline only** — fixed vectors cover measured bytes; aa_bridge uses these encoders and leaves TP segmentation/sending to a future platform adapter. No car validation |
| AA6 | AOA accessory-mode responder (`aa_aoap`): request table, six identification strings, START gate, descriptor values | **Done offline** for the responder half; the bulk frame pipe and the phone-role protocol mirror are AA8 |
| AA7c | TCP transport (`transport/aa_tcp.c`): listener, accept, byte pump, and the queued-frames-first rule | **Done**, tested over a real loopback socket; bind address and the firewall accept rule wait on the unit probe |
| AA7b | Wireless path orchestration (`aa_wireless`): readback → bootstrap → phone on the AP → head-unit-role session | **Done offline** end to end on the Wifi1b numbers; sockets, BlueZ and the real TLS provider stay outside |
| AA7a | AP-to-bootstrap seam (`aa_ap`): access-point readback → the two RFCOMM messages, validation delegated to `aa_btboot` | **Done offline** against a Wifi1b-shaped readback; the AP layer must still expose the BSSID and its IPv4 address |
| AA7 | Wireless bootstrap codec (`aa_btboot`): RFCOMM framing, start/info/status messages, credential gates, five-stage state machine | **Done offline** for the codec half; the BlueZ SDP/HFP/RFCOMM plumbing and the TCP listener are the transport half, and they belong on the bridge |
| AA8 | Phone-role mirror (`aa_mirror`): version answer, discovery request, channel opens, sensor start, EV read-back | **Done offline** for the protocol half, tested against head-unit messages generated by the head-unit code; needed only on the bridge fallback |
| AA9 | On-unit Bluetooth ownership (`probes/bt_owner.c`) | **Superseded, kept as a diagnostic**: the kernel has no Bluetooth stack and no modules on disk (§5b), so it can only ever print `EAFNOSUPPORT`/`ENODEV` |
| AA9b | The vendor seam: does `vbtd` expose SDP record creation and an RFCOMM server | **Answered: yes** — `SDP_CreateRecord`, `SDP_AddAttribute`, `SDP_AddServiceClassIdList`, `RFCOMM_CreateConnection` are exported (`nm -D vbtd-51`) |
| BB1 | RFCOMM frame layer + head-unit multiplexer (`aa_rfcomm`) | **Done offline** — GSM 07.10 framing, the GSM CRC-8 FCS, SABM/UA/DM/DISC/UIH, PN/MSC, credit flow, resynchronisation; §5f |
| BB2 | SDP record + responder (`aa_sdp`) | **Done offline** — the AA UUID record with L2CAP PSM 3 and our RFCOMM channel, plus answers to the three request kinds; §5f |
| BB3 | WPP field numbering: the guide numbers the messages from 1, the APK-derived reference from 2 (§5b) | **Mitigated offline** — `aa_btboot` reads the numbering out of the phone's first message (a status varint at field 1 is the guide's, at 4 or 2 the APK's), adopts it for everything it sends, and treats 12 as success in the APK numbering; `aa_btboot_set_field_offset` pins one numbering when a test has to force it, and the guide's stays the default. A capture can still confirm it, but a wrong guess no longer means a silent timeout |
| AA9c | The active shim: AA SDP record (UUID only, RFCOMM 8) + RFCOMM server in `tools/bttap`'s plugin, RFCOMM bytes pumped to `aa_btboot` over a UNIX socket, glibc-2.25 build, opt-in and revertible | **Next implementation step of the Bluetooth half** |
| AA10 | Video track for the on-unit route: H.264 decode, ivi surface on Weston, input events | **Measured, not built** (§5e-2): no in-process decoder, VA-API/i965 exists but only as glibc `.so` → a glibc-2.25 helper process + dmabuf fd passing; the open link is the buffer-transport API (`libImageProvider`/EGL-image/vendor IPC) |

Each checkpoint records: exact commit, commands and results, coverage gaps and
the next action. Passing unit tests is not transport validation, and a mocked
exchange is never a phone or vehicle result.

## 5b. AA7 wireless bootstrap: the facts, pinned

Documentation-derived, **not verified on this unit**. Source: the
`open-android-auto` wireless Bluetooth setup guide (BlueZ 5.82, Raspberry Pi 4,
Android 14 phone, 2024-02), cross-checked against `aa-proxy-rs`/`bluer`
behaviour. Facts only — no third-party code is copied.

**RFCOMM exchange.** Packet format is `[length: u16 BE][message id: u16 BE]
[protobuf body]`. Five stages, head unit first:

| Stage | Direction | ID | Message | Note |
|---|---|---|---|---|
| 1 | HU → phone | 1 | `WifiStartRequest { ip_address = 1, port = 2 }` | announces the TCP endpoint the phone must dial |
| 2 | phone → HU | 7 | `WifiStartResponse { status }` | 0 = accepted |
| 3 | phone → HU | 2 | `WifiInfoRequest` | empty, or with cached credentials |
| 4 | HU → phone | 3 | `WifiInfoResponse` | the AP credentials, see below |
| 5 | phone → HU | 6 | `WifiConnectStatus { status }` | 0 = the phone joined the AP |

After stage 5 the phone opens the TCP connection to stage 1's address and the
AA session (TLS over TCP) begins — that is the point where `aa_session_feed`
takes over.

**Field numbering is not settled — and the two sources disagree.** The table
above comes from the 2024 setup guide. The APK-derived protocol reference
(`open-android-auto/docs/channels/wifi-projection.md`, read 2026-11-25) numbers
the same messages one higher: `WifiStartRequest.ipAddress = 2`, `port = 3`,
`start_reason = 4`; `WifiStartResponse.ipAddress = 2`, `port = 3`,
`messageStatus = 4`; `WifiInfoResponse.ssid = 2`, `bssid = 3`, `password = 4`,
`wifiSecurityMode = 5`, `accessPointType = 6`; `WifiConnectStatus.connectStatus
= 2`. Both readings agree on the *order* of the fields, not on the numbers, and
a phone that sees a mismatched protobuf simply ignores the message — the failure
looks like a timeout, not a parse error. `aa_btboot` currently encodes the
1-based form by default, but it no longer has to guess: it reads the numbering
out of the phone's first status message and switches to it (and accepts 12 as
success in that numbering), so a phone speaking either layout gets an answer it
understands. See BB3.

**`WifiInfoResponse` fields** (the classic mistake is a varint BSSID):

```
ssid              = 1  LEN
key               = 2  LEN
bssid             = 3  LEN   uppercase colon-separated MAC, e.g. "DC:A6:32:E7:5A:FE"
security_mode     = 4  VARINT   WPA2_PERSONAL = 8 (WPA_PERSONAL = 4, WPA_WPA2 = 12, OPEN = 1)
access_point_type = 5  VARINT   DYNAMIC = 1 (STATIC = 0)
```

**Bluetooth service setup** — this is where the effort actually is:

- the SDP record must contain **only** the 128-bit AA UUID
  `4de17a00-52cb-11e6-bdf4-0800200c9a66` in its service-class list, L2CAP +
  RFCOMM **channel 8** in the protocol list, no SPP UUID and no profile
  descriptor list: Android compares UUID *sizes* strictly and rejects a mixed
  record as `invalid length for discovery attribute`;
- **HFP AG** (`0000111f-0000-1000-8000-00805f9b34fb`) must be registered and
  connected, otherwise the phone refuses to start wireless setup at all
  (`WIRELESS_SETUP_FAILED_TO_START_NO_HFP_FROM_HU_PRESENCE`); it does not need
  to carry calls. **HSP HS** (`…1108`) keeps the link alive;
- BlueZ wants `--compat` (legacy SDP socket) and `-P *` (no auto-registered
  profiles); WirePlumber and a second BT controller add records that break the
  strict-UUID rule;
- the socket BlueZ hands over is non-blocking: set it blocking with a timeout
  before the first read, or the info response is never seen
  (`WIRELESS_RFCOMM_INFO_RESPONSE_MISSING`).

**Measured on the unit (2026-11-23, from `aa_probe.txt`, collected by the WiFi
tab's probe).** There is **no BlueZ**: `bluetooth.service` is `not-found`,
`bluetoothd` is absent, `/sys/class/bluetooth` does not exist, and neither
`hciconfig` nor `sdptool` is installed. The stack is the vendor one:
`/app/bin/vbtd -d /dev/ttyS0 -p /tmp/bt_patchram.hcd` (BCM4349B1 firmware),
with `BluetoothHMI`, `btsco`, `vbtd-51` and `vbtd-63` beside it.

The vendor stack is nevertheless not empty of the pieces AA needs: its
strings include `sdp_conn_originate`, `sdp_db_find_record`, `SDP_ReadRecord`,
`sdpu_compare_bt_uuids`, `rfcomm_l2cap_if_init` and `RFCOMM_DataReq`, and both
`VBTConfig.json` copies carry an `ENABLE_WIRELESS_CARPLAY` key plus an `HFP`
section. An on-unit wireless path is therefore a reverse-engineering question
about that stack's profile registry — the same shape as the CarPlay C3
research — **not a proven impossibility**. It is not what this checkpoint
pursues: the bridge board stays the practical route because it needs no
vendor ABI work.

The Ghidra pass over `vbtd-51`/`vbtd-63` then found the vendor's *pairing*
surface: `v2::org::bluez::Adapter` (CommonAPI, on the **session** bus, not the
system bus where BlueZ would be) with `setPairableAttribute`,
`trySetPairableAttribute(bool)`, `setDiscoverableAttribute`,
`setDiscoverableTimeoutAttribute`, plus `RemoteEventHandler::onRemoteSetPairableAttribute`,
`fireDiscoverableAttributeChanged`, `VBTGapManager::SetDiscoverableConfig(unsigned)`
and `DeviceManager::AddPairedDeviceInterface`. So the unit *can* be made
pairable and discoverable without BlueZ — that half of the on-unit path is an
API call, not research. **Update 2026-11-26: the add-record path exists too.**
An earlier reading of the same binaries found only client-side SDP helpers
(`sdp_conn_originate`, `sdp_db_find_record`, `SDP_ReadRecord`,
`sdpu_compare_bt_uuids`) and concluded that nothing could add a record. The
car run of 2026-11-26 measured the running `vbtd-51` (pid 2563,
`BCM4349B1_002.002.014.0197.0487.hcd`) with the freshly built `vbtd_api.target`
and reports all four server-side symbols as **exported**:
`SDP_CreateRecord`, `SDP_AddServiceClassIdList`, `SDP_AddAttribute` and
`RFCOMM_CreateConnection` (`out/aa_probe/bt_api.json`, `sdp_api=true`,
`rfcomm_api=true`). The earlier "absent" result was an artefact of the probe
binary not being built, not of the vendor stack. So the AA UUID record *can* be
published from inside the vendor stack — AA9c is unblocked on this measurement
and only needs the shim.

The same pass pinned the AA switch the phone settings drive:
`deviceSettings.phoneProjectionSettings.androidAutoSettings.enableAndroidAuto`
via `BluetoothHMI`, and `connected PP Type: AndroidAuto`.

**The kernel-socket assumption does not survive the stick probe (2026-11-23,
ten runs).** An earlier hope in this document was that SDP (L2CAP PSM 1) and
AA's RFCOMM channel 8 could be *ours* because both are kernel sockets. The
device's own kernel module list, captured from `dmesg` in the same probe, has
**no Bluetooth subsystem at all**:

```
Modules linked in: … bcmdhd(O) mfd_iap2 g_iap2 usb_f_iap2 u_iap2 usb_f_ncm
cfg80211 … libcomposite dwc3 … lgivi_usbrmnet(PO) lgivi_usbser(O) usbserial …
```

No `bluetooth`, no `l2cap`, no `rfcomm`, no `hci_uart`, no `btusb` — and
`/sys/class/bluetooth` is absent in **every** run while
`/app/bin/vbtd -d /dev/ttyS0 -p /tmp/bt_patchram.hcd` holds the UART (its fd
table shows `/dev/ttyS0` open, plus its D-Bus sockets). In other words the
vendor stack is not a client of the kernel's Bluetooth stack: **it *is* the
stack**, implemented in userspace on the Broadcom controller, with the patchram
loaded by the daemon. So `probes/bt_owner.c` cannot succeed here for the reason
it was built — with no HCI device behind `AF_BLUETOOTH`, a bind can only return
`EAFNOSUPPORT`/`ENODEV`, and the three real options are:

1. **The vendor stack exports the server-side API — and this is the route.**
   `nm -D /app/bin/vbtd-51` shows `T` (callable) exports for
   `SDP_CreateRecord`, `SDP_AddAttribute`, `SDP_AddServiceClassIdList` and
   `RFCOMM_CreateConnection`, with the rest of a BTE/BTA stack beside them
   (`BTA_AvkEnable`/`Open`/`ProtectReq`…). So an AA SDP record and an RFCOMM
   server can be published **inside the vendor stack's own database**, with no
   kernel module and no guessed ABI. The vehicle already drives this from our
   side: `tools/bttap/shim.c` is an `LD_PRELOAD` shim that the WiFi stage
   installs and restarts `vbtd` under
   (`bt tap shim installed: /rw_data/bt/libbttap.so`, `vbtd restarted under the
   shim`). Today it only taps the UART; making it *active* — `dlsym` the four
   exports, add the record, accept RFCOMM, pump the payload to our daemon — is
   the smallest real step this route has had.
2. **Replace the stack for the UART — not available.** The next measurement
   killed it: `/lib/modules/4.1.27-abl/kernel/net/bluetooth` does not exist on
   the image and there is no `bluetooth.ko`, `rfcomm.ko`, `hci_uart.ko` or
   `bnep.ko` in the module tree. There is nothing to load; only the vendor stack
   can talk to the controller.
3. **The bridge board** (§5e-3), where BlueZ is ours and the unit only sees USB.

What the shim must be careful about, because it runs **inside a vendor daemon**:
a fault there is not our process dying, it is the car losing Bluetooth. So the
plugin is small and defensive (no allocation in callbacks, bounded buffers, no
`exit`), it is opt-in and revertible (start `vbtd` without the preload), and it
carries **no protocol code**: the five-stage AA bootstrap (`aa_btboot`) stays in
the tested musl daemon, the plugin only forwards RFCOMM bytes over a UNIX socket.
One build detail follows from that: the present tap compiles with `musl-gcc
-shared` because it is passive, but a plugin that *calls* vendor exports and
runs callbacks in the vendor process must be built against the vendor glibc 2.25
(the `build_carplay_native.py` path), not with musl.

**Which binary carries them, and why that matters.** The exports were proven on
`/app/bin/vbtd-51` (`nm -D`), but the process that actually runs is
`/app/bin/vbtd -d /dev/ttyS0 -p /tmp/bt_patchram.hcd`. Both facts are needed,
because the shim calls `dlsym(RTLD_DEFAULT, …)` inside that *running* process:
a symbol resolves only if the object that defines it is loaded and its
`.dynsym` is exported (`--export-dynamic`), so the binary to check first is the
one the init script launches, then `vbtd-51`/`vbtd-63` as fallbacks. Whether
those three are the same file is unresolved — the probe should record
`ls -l` plus a sha256 for each, one line apiece, and then the answer stops being
a guess. `probes/vbtd_api.c` does the actual check (defined vs imported symbol,
no `nm` needed on the unit) and writes the two flags the status JSON wants.

One useful side-fact from the same module list: `libcomposite`, `dwc3`,
`u_ether`, `usb_f_ncm` and `mfd_iap2`/`g_iap2`/`usb_f_iap2` are loaded, so the
unit's USB port demonstrably works as a **device** (the CarPlay direction). The
USB **host** role that wired AA needs is not proven by anything in the probe.

Everything else the probe measured, in one place:

| Fact | Value |
|---|---|
| AP interface | `wlan0`, ifindex 13, currently `type managed` |
| Radio | Cypress CYW88359 / BCM4359 Rev 5, `bcmdhd 1.363.68`, firmware `wl0 9.40.112.10` |
| AP mode supported | yes — `#{ AP } <= 2, #{ managed } <= 2, total <= 4, #channels <= 2` |
| Radio MAC (the BSSID to announce) | `28:0F:EB:02:21:8A` — explicitly *not* the Bluetooth MAC |
| 5 GHz | Band 2 supports ch149 (5745 MHz); ch36–48 is absent. A **manual** vendor chanspec prime beaconed on ch149 in the 2026-11-25 direct test, and daemon defaults/fallback were changed to 149. But the integrated static-AP attempt in the 2026-11-27 RIGIMG trial did **not** come up: the worker timed out, AP interface/role stayed absent and AP DHCP never started. See §5f; do not equate the manual prime test with a working AA AP |
| Country | nvram `ccode=GB`, runtime `wldev_set_country DE` / `wl country DE`; cfg80211 reports `00` (world) → 5 GHz **passive scan**; `iw reg set` has no effect; MICOM Country EU |
| AP config | SSID `SCOURGE-AA`, band 5, channel 149, hidden 0, max_sta 2, PSK set — redacted here and never committed |
| Can the stock tether API start that AP? | **No, on this unit.** Every `connmanctl tether` request comes back `rc=0 rejected=1` (not a permission error), once a minute for hours (`wifi_logs_20261125070202`). So the AA/CarPlay access point has to be brought up the way `wifi1b` already does it — our own `wpa_supplicant` in AP mode plus our DHCP server — not through ConnMan's tether path |
| Projection binary | `/app/bin/AppProjection`, sha256 `8f0096bc…60e3`, matching the pin in `docs/wireless-carplay/PROGRESS.md` |
| Platform | Linux 4.1.27-abl, x86_64, **glibc 2.25** |
| `/rw_data` | 1.2 GB with 274 MB free (76 % used) — an installer budget |
| Session bus | no `android_auto` name while nothing is projecting |

The glibc 2.25 line is why the unit build is musl + baseline ISA (§5d).

The AP side is measured too: the CarPlay AP is configured from
`carplay_ssid`/`carplay_band=5`/`carplay_channel=149`/`carplay_psk`, and in AP
mode there is no `bssid=` to read (the supplicant control socket does not exist
while the radio is in client mode, and a host AP has no upstream BSSID) — the
BSSID to announce is the radio's own MAC, measured as `28:0f:eb:02:21:8a`.
`aa_ap_bssid_canonicalize()` accepts exactly that form, and `/ap-check` pins the
canonical uppercase text.

The firewall has CarPlay precedent worth copying for our port: `CARPLAY_IN` /
`CARPLAY_OUT` chains that accept DHCP (`--dport 67`) across the AP interface, and
a separate `WL_STATIC_IN -i ncm0` chain for the USB NCM link. When the AA TCP
listener exists it needs its own accept rule on the AP interface, not a hole in
the global chain.

**What this means for us.** On the head unit the Bluetooth stack is the vendor
`vbtd`, so AA7 belongs to the bridge (the Pi), not to the unit: there we own
BlueZ, the 5 GHz AP (`wifi1b`'s static `wpa_supplicant` + our DHCP server already
produce the SSID/PSK/BSSID we must announce here) and the TCP listener. Our own
wire format for the five RFCOMM stages is a small bounded codec on top of
`aa_proto` — the protobuf bodies are two tiny messages, so this is a day of work
once the transport exists, not a research project. The expensive part is
BlueZ/SDP plumbing, and it lives outside the head unit.

## 5b-2. What the owner's dongle already proves, and what is actually missing

Owner fact (2026-11-24): Android Auto **already works in this car** through a
wired/wireless adapter — a dongle presents itself as the phone and the head unit
projects it. What does **not** work is the two things this project exists for:
the **cluster/HUD turn-by-turn** and the **EV energy model** in Maps. That
reorders the whole plan, and mostly cancels its most expensive part:

- The head unit as an AA **receiver** is proven working. Nothing in this package
  needs to decode H.264, own an ivi surface, or fight the Weston watchdog: the
  vendor stack already renders AA (§5e-2's video problem is a *receiver* problem,
  and we are not building a receiver any more).
- What the dongle cannot know is the car's state, because it only pipes frames:
  it opens no SENSOR channel of its own and it has no cluster path. So the missing
  role is a **protocol-aware middle**, not a renderer.
- The middle is cheap by design if it stays at the message level: forward every
  channel verbatim, **drop the head unit's SENSOR request and answer it
  ourselves** from `battery`'s I-CAN decode (`aa_sensor` already builds that
  message), and **extract the NAVIGATION channel** for the cluster (`aa_nav`,
  AA5). Video and audio are never touched, because they are never understood.
- The roles are the ones the checkpoints already implement: toward the phone the
  bridge is the head unit (host/TLS client, `aa_session`), toward the car it is
  the phone (accessory, `aa_aoap`'s AOA responder + a TLS **server** half, which
  is the one genuinely new piece).

So the shortest useful result is **EV + cluster through a message-level
pass-through bridge**, not a new receiver. The host-only `aa_bridge_runtime` now
composes the phone-facing `aa_session`, car-facing `aa_mirror_session`,
`aa_bridge_router`, and feature bridge. Its scripted-peer test verifies
video/audio/NAVIGATION forwarding, local request-gated EV SENSOR updates, and
NAVIGATION-to-HUD queue outputs. `aa_vehicle_status` remains the Battery
`/status` provider seam. This is a protocol-core milestone only: no physical
USB/AOA or wireless transport adapter, no production TLS provisioning, no MICOM
sender, and no on-car validation. The dongle's existing projection is untouched;
the bridge needs an actual in-path transport before these messages can affect the
phone or cluster.

## 5c. The AA entry on the WiFi page, and why it is not an AP toggle

The WiFi app already has a CarPlay tab: the access point's SSID, key, band and
channel, then a transport block (iAP2, mDNS, ready) and a start button. The
Android Auto analogue looks the same but is *not* a mode of its own:

- the access point is the same 5 GHz AP the CarPlay mode brings up, so a second
  "Start AA AP" toggle would create a second radio owner for one radio — and that
  AP cannot come from ConnMan's tether call at all (§5b): `rejected=1` on every
  attempt, so the AP owner is a static `wpa_supplicant` + DHCP, the `wifi1b` way;
- what AA adds is a Bluetooth handshake *before* the phone joins — an SDP record
  with the AA UUID, the HFP AG profile and an RFCOMM listener. On this unit the
  Bluetooth stack is the vendor's \`vbtd\`, so those profiles cannot be
  registered there. A toggle that cannot complete the handshake would look like
  a feature and do nothing;
- therefore the AA entry is a **status entry**, fed by \`aa_daemon\` on
  127.0.0.1:8095, showing what is really true: the AP readback that has been
  pinned (\\`/ap-check\\`), the four transport links (Bluetooth bootstrap, TCP
  listener, TLS, session) and a one-line reason. Today every link reports
  stopped and the reason says a bridge board is required;
- the session button exists, is visible and is disabled on purpose. When a
  bridge board supplies the Bluetooth side, the same block lights up link by
  link without a page redesign.

The WiFi app now ships that entry itself: `WifiPage.qml` gained a fourth tab
("Android Auto") with the AP start button and the measured verdict, and
`wifi_daemon` answers `GET /aa/check` with `{ap:{...}, bt:{bluez, vbtd},
verdict}` (commit `8744dec`). The earlier snippet in this package was removed so
there is one UI, not two; `aa_daemon` keeps only what that tab cannot do
(validating a readback against the bootstrap rules and pinning it).

An older copy of that block lived at `packages/aa/daemon/wifipage-debug.snippet.qml`
next to the daemon it reads, not in the WiFi package: the WiFi app only hosts it,
and the AA core stays a separate, mergeable unit.

**The verdict vocabulary is now out of date, and this document owns it.** The
page colours the row on `aa-wireless-possible`, and the daemon derives the
verdict from `bluetoothd` presence — which §5b has since shown is the wrong
signal: BlueZ is not needed, the vendor stack exports `SDP_CreateRecord` and
`RFCOMM_CreateConnection`, and "bridge required" is no longer the honest reason.
The contract the page and the daemon should share:

```json
{"ok":true,
 "ap":{"state":0,"ready":true,"ssid":"…","ip":"…","band":5,"channel":36},
 "bt":{"bluez":false,"vbtd":true,"sdp_api":true,"rfcomm_api":true},
 "configured_ssid":"…",
 "verdict":"aa-wireless-possible"}
```

| Field | Meaning | Source |
|---|---|---|
| `ap.ready` | AP up **and** DHCP running (today: `ap.state == AP_READY && tether == 1`) | `ap_probe` |
| `bt.bluez` | kept for compatibility; **not** a blocker any more | `command -v bluetoothd` |
| `bt.vbtd` | the vendor stack is running | `pidof vbtd` |
| `bt.sdp_api`, `bt.rfcomm_api` | the vendor stack **exports** the calls the bootstrap needs (`dlsym` can only find defined symbols) | `packages/aa/probes/vbtd_api.c` → `/rw_data/aa/bt_api.json`, measured once at install and cached like `hwinfo.txt`; a plain string search is not enough — an *imported* name also lives in `.dynstr` |

Two rules that keep that file honest: the probe target is
`readlink -f /proc/$(pidof vbtd)/exe` — the object actually loaded, not a
hardcoded path, because `dlsym(RTLD_DEFAULT, …)` searches that process's scope —
and **the WiFi stage is its only writer**. This package has no installer yet, so
two writers would only guarantee a stale answer; the AA side supplies the binary,
the WiFi stage runs it and publishes the JSON.
| `verdict` | `aa-wireless-possible` (AP ready **and** a BT path) · `aa-wireless-needs-ap` · `aa-wireless-bt-vendor-api` (AP ready, no BlueZ but `vbtd`+SDP/RFCOMM exports → the shim route) · `aa-wireless-bt-missing` | derived |

Two UI rules that follow: "BlueZ API absent" must not be painted as a warning
(it is expected and irrelevant), and the AA entry must not infer AA-ness from the
SSID text — `apSsid === "SCOURGE-AA"` breaks the moment the owner renames the
access point, which he already has; use the config flag or the AP readback.

## 5d. Build baseline for the unit

The deployment lesson came from Battery, not from this package: a glibc-static
binary died with `SIGILL` (`code=dumped, signal=ILL`) on the unit's Atom-class
CPU, because the static glibc start-up used ISA extensions the CPU lacks. The
unit-side build is therefore musl (`musl-gcc`), `-march=x86-64 -mtune=generic`,
`-static-pie` — `make target-aa_daemon` in `packages/aa` does exactly that, and
the host build stays for tests only. Nothing here may assume a newer baseline
than that, which is also why the engine avoids float-heavy or vectorised paths.

## 5e. Where the AA stack runs: on the unit (decided)

Owner decision (2026-11-23): the target is the **on-unit route** — the head unit
speaks AA to the phone itself, with nothing extra plugged into the car. The
bridge board (§5e-3 below) stays as a fallback that reuses the same core, not as
the plan.

> **Superseded by §5b-2 (2026-11-24).** The owner's dongle already makes the
> head unit a working AA *receiver*, and the two missing features (cluster
> turn-by-turn, EV in Maps) need a device that knows the car, not a second
> receiver. So the on-unit route is no longer the plan: the plan is a
> message-level pass-through bridge, and everything below about decoding video
> on the unit is recorded history rather than a task. The reason it moved from §3's "research corner" to the plan is that
the expensive half turned out to be already done:

| What the on-unit route was missing | State now |
|---|---|
| a way to be pairable/discoverable without BlueZ | **solved** — vendor CommonAPI `v2::org::bluez::Adapter` on the session bus, reversed with Ghidra (§5b) |
| the HFP AG presence the phone insists on before wireless setup starts | **not established; live mismatch observed (2026-12-07)** — the connected HU service reports local UUID `0x111E` (HF), while the phone reports remote `0x111F` (AG); this does not establish a HU-side AG profile |
| an SDP record and RFCOMM listener of our own | **solved in principle** — the unit loads no Bluetooth module at all and `vbtd` is the stack on `/dev/ttyS0`, but that stack *exports* `SDP_CreateRecord`, `SDP_AddAttribute`, `SDP_AddServiceClassIdList` and `RFCOMM_CreateConnection`, and our existing `LD_PRELOAD` shim already runs inside it (§5b) |
| a real TLS provider | **open** — no crypto in this tree yet; either the unit's own libssl or a TLS built into the musl-static binary |
| rendering the phone's video | **open, and the biggest item, but now measured** — no decoder is linked into the projection app at all; the platform has VA-API + the Intel i965 driver but only as glibc libraries. See §5e-2 for the two-process shape this forces |

What on-unit costs that the bridge did not: a bridge forwards the session and
lets the stock projection app decode; on the unit **we** are the projection app,
so a video track (decode, ivi surface, input) joins the checkpoints, and the
unit's hard safety rule applies to us — never crash Weston, because its death
triggers the MICOM watchdog reset of the whole head unit
(`docs/ui/deployment-modes.md:249`).

**The measurement that decides whether this is cheap or expensive** — run it in
the car, as root, before writing another line of the Bluetooth side:

```
make target-bt-owner     # musl, baseline ISA, static-pie (§5d)
./bt_owner.target
```

| Output | Meaning |
|---|---|
| `sdp=ours-possible rfcomm8=ours-possible` | we own the bootstrap: the vendor stack is only pairing, and the Bluetooth half of this route is software we already have |
| `vendor-owned` on either socket | that socket needs the vendor ABI (`vbtd`), and the honest options are finding that API or the bridge board |
| `kernel-unavailable` | On the stock 4.1.27-abl image the module tree has no `bluetooth`/`l2cap`/`rfcomm` modules, so `modprobe` cannot fix this kernel-socket probe. This is distinct from the vendor `vbtd` SDP/RFCOMM API route (§5b), which must be checked separately. |
| `permission-denied` | run as root; on the unit we are |

The probe also sweeps RFCOMM channels 1–14, so if channel 8 is taken the output
says which channels are free instead of only that one is not.

### 5e-2. The video path on the unit: one sink process, measured end to end

Ghidra + rootfs dependency analysis of `AppProjection` (2026-11-23, done offline
by the "Repó értékfelmérés" tab) settles how video works there — and it is not
in-process:

| Question | Answer |
|---|---|
| Does the projection app decode H.264 itself? | **No.** Its `NEEDED` list has no `libavcodec`, `libOMX*`, `libva*`, `libmfx` or `v4l2`; `libAirPlay.so` contains no `h264`/`avcodec`/`OMX` string either. Decoding belongs to a vendor media/pipeline service and the app only receives the surface |
| What does the projection app depend on? | `libivi-window-manager-api.so.1`, `libImageProvider.so.1`, `libpersistence_client_library.so.7`, `libCarPlayAppFramework.so`, `libIQAirPlay*`, Qt5 {Quick,Gui,DBus,Qml,Core}, `libusb-1.0`, `libudev`, `libdlt` |
| Is a hardware decoder available at all? | **Yes, as glibc libraries**: `libva` + `libva-drm/egl/wayland`, the Intel CM runtime `libigfxcmrt64`, and the drivers `i965_dri.so` + `i965_drv_video.so` |
| How does the app place its window? | Through `libivi-window-manager-api`: `ivi_window_manager_interface`, `iwm_request_move_layer`, `iwm_set_surface_to_top_order_within_layer`. No `wl_drm`, no `zwp_linux_dmabuf`, no NV12/I420 string in the app |
| Is there a zero-copy path anywhere in the vendor stack? | **No.** `AppProjection`, `libImageProvider`, `libCarPlayAppFramework`, `libAirPlay` and `libCarPlayMediaFramework` contain no `eglCreateImageKHR`, `EGL_EXT_image_dma_buf_import`, `eglCreateStreamKHR`, `gralloc`, `ashmem`, `binder` or `ion` symbol or string; `libImageProvider` is image *generation* (`qrcodegen`, Qt5 Quick, `libGLESv2`), not frame intake |
| Then what does the vendor stack receive? | **Encoded bytes.** `libCarPlayMediaFramework.so` exports `OSStatus ScreenStreamProcessData(ScreenStreamRef, const uint8_t *, size_t, uint64_t, CFLDictionaryRef, ScreenStreamCompletion_f, void *)` — a compressed H.264 stream, not pixels |
| Is the decoder stack usable on this rootfs? | **Yes, proven by tooling, with one path quirk**: `usr/bin/vainfo` exists beside the vendor VA test tools (`avcenc`, `h264encode`, `mpeg2vaenc`, `mpeg2vldemo`, `jpegenc`, `loadjpeg`). On the unit `vainfo` reports VA-API **0.99.0** and then fails: it opens `/usr/lib/media-libva/dri/i965_drv_video.so` and `va_openDriver()` returns -1 — the vendor's driver path, not `/usr/lib/dri`. So the helper must set `LIBVA_DRIVERS_PATH`/`LIBVA_DRIVER_NAME` (and `XDG_RUNTIME_DIR`), not assume the stock layout |
| What actually decodes video? | **GStreamer**, not a private codec: `ldd` on `AppProjection` pulls `libgstreamer-1.0`, `libgstapp`, `libgstvideo`, `libgstbase`, and `/usr/lib/gstreamer-1.0` ships a full element set. The running media stack is `playerengine` + `mediamanager` (`/app/bin`), and the vendor already drives VA-API from the shell: `AppEarlyCamera … h264 -vaapi -hw -uyvy` |
| Is there real TLS on the image? | **Yes**: `libssl.so.1.0.2` (462 KiB) + `libcrypto.so.1.0.2` (in `/lib`) — OpenSSL 1.0.2, glibc, so the same two-process rule applies, but the "no TLS provider exists" blocker is now only a packaging question |
| Is a USB device controller present? | **Yes**: `/sys/class/udc` lists `dwc3.2.auto` (with a `bind` node), so gadget role is wired |
| Can the same port be the **host** (what wired AA needs)? | **Yes, in the update flow it already is**: docs/01's rig is `HU USB host ──► dwc2 gadget`, and every SCOURGE stick run is the unit reading a mass-storage device. The port is therefore dual-role: host for USB media/updates, device for CarPlay (`g_iap2`/`usb_f_iap2` hold the UDC). What is unproven is switching it *at runtime* while the vendor projection app lives |
| Which vendor binary must be probed? | `/app/bin/vbtd` is a **symlink to `/tmp/vbtd`** whose md5 equals `vbtd-51`'s (`be8406c8…`); `vbtd-63` differs (`fc8b7922…`). So the exports live in `vbtd-51`, and `readlink -f /proc/<pid>/exe` names the loaded object exactly |
| Can the platform import a dmabuf as an EGL image? | **Yes.** `/usr/lib/libEGL.so.1` carries `EGL_EXT_image_dma_buf_import`, `EGL_KHR_image`/`_base`/`_pixmap`, `EGL_ANDROID_image_native_buffer` and `EGL_WL_bind_wayland_display` (`libGLESv2` has none of these — EGL owns the path) |
| Can the compositor take a dmabuf from a client? | **Yes: `zwp_linux_dmabuf_v1`, version 1.** Weston is **1.10.0** with `drm-backend` + `gl-renderer`; the `linux_dmabuf_buffer`/`bind_linux_dmabuf` names are internal helpers, and the drm-backend carries the full v1 error set (`ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_{ALREADY_USED,INCOMPLETE,INVALID_DIMENSIONS,INVALID_FORMAT,OUT_OF_BOUNDS}`). No Wayland headers exist on the rootfs (`usr/include/wayland*` is empty), so the interface is bound by hand at v1 weights — no later plane-offset fields, and no third-party XML in this repo |
| What window layer and input does our client get? | Layer: `/etc/xdg/weston/weston_1920.ini` sets `shell=ivi-shell.so`, `backend=ias-backend.so`, `ivi-module=ivi-window-manager.so,ivi-controller.so`, `application-layer-id=4000`, `base-layer-id=1000`. Input: `ivi-input-controller.so` is **not** loaded, so pointer/keyboard focus is not automatic — `ivi_input_set_accept_focus` needs that module, and loading it edits the watchdog-protected Weston config. Open decision |
| What does the decoder emit? | `NV12` (and `I420`) — `i965_drv_video.so` references `VA_FOURCC_NV12`, `gen7_pp_nv12_*` and `get_image_i420`, which is exactly the layout dmabuf/EGL import wants |
| Can VA-API hand a decoded surface out as a dmabuf? | **Yes, through the old API.** `libva.so.1.3903.0` (2017 vintage) exposes `vaAcquireBufferHandle` and does **not** have `vaExportSurfaceHandle` — the handle→fd route is the one that works here |

The zero-copy chain is therefore **alive on this platform**, whole:
`vaAcquireBufferHandle` (decoded surface → drm buffer handle → fd) →
`EGL_EXT_image_dma_buf_import` or `wl_linux_dmabuf` v1 → Weston 1.10's
`gl-renderer` `dmabuf_image_create`. Two consequences, both structural:

1. **The decoder cannot live in our binary, and it should not be a separate
   decoder hop either.** VA-API and the i965 driver are glibc `.so` files while
   this package's unit build is musl static-pie (§5d), so the video side is a
   **second process** — but that process is the *sink*, not a broker: it is the
   Wayland client. It owns the `wl_surface`, the ivi surface and the input
   events, decodes with VA-API, and imports its own frames. The musl daemon keeps
   the protocol (bootstrap, TCP, TLS, session, sensor/EV) and forwards H.264
   access units over a UNIX socket; **no dmabuf fd crosses a process boundary**,
   which is why `SCM_RIGHTS` is not part of the design. This is not a new
   mechanism in this repo: `packages/wifi1b/scripts/build_carplay_native.py`
   already builds such a binary against the owner's rootfs glibc 2.25 and refuses
   any imported GLIBC symbol above 2.25.
2. **The protocol choice is forced by the compositor, not chosen.** Weston 1.10
   offers `wl_linux_dmabuf` v1, an unstable interface whose client binding we
   write by hand (the same way the Bluetooth sockets are hand-declared — no
   third-party XML is vendored into this repo); `wl_drm` +
   `EGL_WL_bind_wayland_display` is the alternative if the v1 binding proves
   awkward. `zwp_linux_dmabuf_v1` simply does not exist on this image, so no
   amount of client-side work makes the modern interface appear.

**Wired AA is a shorter road than this section implies**, and the measurement above
changed its standing. Wired AA wants the head unit to be the USB **host** and the
TLS **client**, with the phone as the accessory and TLS server — which is exactly
the role `aa_session` already implements; the AOA request table in `aa_aoap` is
the sequence, only the host-side sender is missing. Going wired removes the three
most expensive wireless-only pieces outright: the vendor SDP/RFCOMM shim (§5b),
the 5 GHz AP + DHCP, and the RFCOMM five-stage bootstrap. What it adds instead:
a cable, a runtime USB role switch (stop the iAP2 gadget and CarPlay projection
while AA is up), and a real TLS provider (libssl 1.0.2 is on the image). Video
stays the common cost either way.

What is still open on this track: the **input path** — whether a new ivi surface
receives pointer/keyboard focus directly or only through the vendor
`hmi-controller`/`ias-shell` layers (that decides how AA touch/key events get
back to the phone) — and the `vainfo` profile list, which decides which H.264
profile the phone may use. The `wl_shm` copy path stays as the fallback that
costs CPU on an Atom-class part.

### 5e-3. The fallback: the bridge board

If the probe says `vendor-owned`, the board is not a preference but a
requirement list read off the measured unit — route B (pass-through) needs no
video decode, so a board forwards the session instead of rendering it:

| Requirement | Why it is a requirement, not a nicety | Disqualifies |
|---|---|---|
| 5 GHz AP | the phone only joins 5 GHz for wireless AA, and the bootstrap announces the AP's band; the unit's own AP is `band 5` | single-band 2.4 GHz boards |
| USB **device**/gadget port | the head unit is the USB **host**; the bridge must enumerate as an AOAP accessory (AA6) | boards with a power-only or single-role USB port |
| Own Bluetooth + recent BlueZ with `--compat` | the AA UUID record, HFP AG and RFCOMM ch 8 live there (§5b) | any board expected to reuse the unit's `vbtd` |
| ~3 A peak at 5 V | the car's data port does not deliver Pi-class current | powering from the port alone |

| Board | 5 GHz | USB gadget | Verdict |
|---|---|---|---|
| Raspberry Pi 4B, 2 GB | yes | yes (`dwc2` on the USB-C port) | **Recommended** — it is the reference hardware of the guide the protocol facts come from, so the BlueZ/SDP behaviour matches what §5b pins |
| Pi Zero 2 W | **no**, 2.4 GHz only | yes | Out: cannot host the AP the phone requires |
| Pi 5 | yes | USB-C is power-only; gadget mode on the RP1 ports is unproven | Only after a bench test |
| Orange Pi Zero 3 class | yes | kernel-dependent | Cost fallback |
| Reflashing an existing AA/CP dongle | — | — | Out: signed firmware, and the one in use works |

Power: USB-C splitter (data + PD) or 12 V→5 V from the fuse box; heat and space
in the glovebox are the practical limits, not the CPU.

**What is still open in the fallback:** which board is at hand and how it will be
powered. Everything else — band, gadget role, BlueZ ownership — is fixed by the
measurements above. This is no longer the plan: it is what we buy if
`bt_owner` reports `vendor-owned`.

## 5f. The Bluetooth codec half (BB1, BB2)

The AA9c shim calls into a stack; what it needed first was the part of that stack
that is *ours*, and that part needs no hardware, no vendor ABI and no phone:
RFCOMM framing plus the head-unit side of the multiplexer (`aa_rfcomm`), and the
SDP record and responder that make a phone find us at all (`aa_sdp`). Both are
done and tested offline.

**`aa_btboot` was re-checked against BB3 while this section was written.** The
codec now carries two numberings: the guide's (fields from 1, success 0 — the
default and what the vectors in this tree pin) and the APK-derived one (fields
from 2, success 12). The phone's start response decides which one the session
uses; `aa_btboot_set_field_offset` pins it when a test must force a variant.
Both directions are covered by fixed vectors (`001000011209…18a829` for the
APK start request, `200c` for its success answer).

**`aa_rfcomm` (BB1).** Frame layout `[address][control][length 1-2][info][FCS]`,
the GSM CRC-8 FCS (polynomial 0x07, initial 0xFF, transmitted as the one's
complement, receiver residue 0xCF), SABM/UA/DM/DISC/UIH, the multiplexer commands
PN/MSC and a non-supported-command answer for the rest, credit-based flow, and a
resynchroniser that survives a garbage byte instead of stalling the stream. Two
things it deliberately does not guess:

- whether a multiplexer *response* clears the C/R bit of the command octet
  (`mcc_echo_cr` flips it) — the specification says clear, captures of vendor
  stacks sometimes echo;
- the byte order of the PN max-frame-size field (Bluedroid writes big-endian, the
  Linux kernel little-endian). The parser reads both and takes the plausible
  reading; the reply uses the order the phone used.

The FCS is anchored on two frames that appear in every RFCOMM trace — the SABM
`03 3F 01 1C` and its UA `03 73 01 D7` — so a silent off-by-one in the CRC table
cannot hide behind a self-consistent round-trip.

**`aa_sdp` (BB2).** The record carries the 128-bit AA UUID *alone* (a second SPP
UUID breaks the phone's filter), L2CAP PSM 3, the RFCOMM channel we chose (8,
matching `RFCOMM_CreateConnection` in the vendor stack), the browse group, the
language base, the profile descriptor list with version 0x0100, and the service
name "Android Auto". The responder answers ServiceSearchRequest,
ServiceAttributeRequest and ServiceSearchAttributeRequest — the last one being
what `createRfcommSocketToServiceRecord` actually sends — and turns an
unparseable or unsupported PDU into an ErrorResponse instead of silence.

Named doubt: the search-attribute response nests the attribute list one sequence
deeper than the single-attribute response. That follows the specification's
`attributeLists` (a sequence of lists); a capture of a real head unit would
confirm it in one line.

**What is left on the unit** is therefore narrow: the AA9c shim has to do three
things and nothing else — create the record with `SDP_CreateRecord` and
`SDP_AddAttribute` (the bytes come from `aa_sdp_build_aa_record`), accept the
RFCOMM connection with `RFCOMM_CreateConnection`, and pump the socket bytes
through `aa_rfcomm_server_consume` into `aa_btboot`/`aa_wireless`. No protocol
knowledge is needed in the C++ side of the shim.

**Measured status of the hardware side (2026-11-25, from the Repó értékfelmérés
tab's on-unit run).**

- SSH works: port 2222, user `car`, reachable on the station address the WiFi
  app reports for `wlan0` — so the car loop-test no longer needs a pendrive. The
  AP-side address is untested because the 5 GHz AP does not come up.
- A 2.4 GHz AP *does* come up (the `static` path reports `state=2 role=1`); the
  `tether` path stays refused by the vendor (`rejected=1`).
- **Manual ch149 beaconing is verified; the integrated AA AP is not.** The
  2026-11-25 direct vendor test proved the radio can beacon on ch149 when
  explicitly primed (`wl down; wl ap 1; wl chanspec 149/20; wl up` ->
  `Chanspec set to 0xd095`); ch36–48 is absent from this firmware's table.
  The daemon default is 149 and keeps `vendor_channel_prime()`/Bad Channel
  fallback. But the latest 2026-11-27 RIGIMG NVRAM trial did **not** bring the
  integrated static AP up: status `restored-no-5ghz`; daemon requested ch149 at
  5745 MHz, vendor `wl country HU` returned/read back HU/0, then the 8-second
  apply worker timed out; `ap_active=false`, `ap_interface=false`, AP DHCP did
  not start and there were zero leases. NVRAM was restored at the end.
  The regdomain remains a separate unresolved blocker: regd sends `HU\0`, but
  `NL80211_CMD_SET_REG` still returns `EINVAL`; cfg80211 stays `00`, and
  `regd --explain` reports no advertised 5 GHz channel with usable power. The
  NUL fix alone did not solve this; netlink attributes/rules/flags need work.
  Station-side DHCP D/O/R/A succeeded, but that says nothing about AP DHCP,
  because the AP never completed. So the earlier statement that the AA AP
  "currently relies on the primed-chanspec path" was too strong: only the
  manual radio test is proven, not the daemon's end-to-end AA AP path.
  Consequence: 2.4 GHz still cannot stand in for wireless AA, and the current
  stage has no usable 5 GHz AA AP until this apply/regdomain failure is fixed.
- Bluetooth stays the vendor stack (`vbtd` on `/dev/ttyS0`, patchram, no BlueZ,
  no `/dev/rfcomm*`), which is exactly why the codecs above are written against
  the wire rather than against a local Bluetooth API.

## 5g. The two probes that need no phone

Both vehicle-facing features can be exercised before any of the Bluetooth or
5 GHz work lands, because neither needs a live session:

**EV / battery (AA4).** `aa_dump ev-model` prints the exact
`SensorEventIndication` body the head unit would send, and it now takes the
vehicle numbers as arguments, so the car's own readouts can be fed straight in:

```sh
aa_dump ev-model soc=505 cap=80000 range=300000 charge=150000 discharge=150000 regen=1
```

When the Battery daemon is already publishing from the Battery tab, its status
object carries the live SoC.  Pack capacity is not there yet, so a status-only
translation cannot build the EV model until a real capacity source lands:

```sh
curl -s http://127.0.0.1:8088/status | aa_dump status
```

The status path needs `ev_valid` and `ev_soc_permille`; an old daemon without
`ev_soc_permille` falls back to `soc_valid` + `soc_pct`. Absent EV data is
refused instead of being replaced by zeros.  Current Battery builds publish
`ev_capacity_wh = -1` on purpose: the factory `AppPHEVModel.batCapacity` is a
0–20 charge-level glyph step, not kWh.  For a **verified** vehicle profile the
session daemon therefore falls back to the profile pack capacity
(`ioniq5-2021-lr-rwd`: 72600 Wh usable) when the daemon publishes no real
capacity; a daemon-supplied capacity always wins.  Without a verified profile
the status path still refuses instead of inventing one.  Remaining range is
published too (`ev_range_m` from the factory `display_DTE`, converted to
metres by BatteryPage), which lets the sensor encoder derive the driving
consumption rate (Wh/km) instead of omitting it.  Max charge/discharge power
and regen stay unknown (the `ev-model` form can still set them for a probe).

That is the probe for the "state of charge does not appear in Maps" question: run
it on the unit with the values `BatteryPage` shows, hand the bytes to a phone
session (or decode them with `protoc` against `tests/proto/aa_differential.proto`)
and compare against what Maps displays.  It also makes the two known traps
checkable in one line: `min_usable_capacity` must carry the *live* energy (Maps
reads it as the current value, not as a floor), and the consumption rate is Wh
per km derived from the car's remaining range.

**Turn-by-turn (AA5).** `aa_nav` decodes what the phone sends, and the same
`aa_dump` binary turns a capture into readable fields:

```sh
aa_dump nav-turn 0a0e496e74657273746174652035204e1008180228c2033001
# road_name=Interstate 5 N
# maneuver=8(turn_normal_right)
# side=2(right)
# distance_meters=450
# unit=1(m)
aa_dump nav-state 0801        # state=1(active)
```

All `aa_dump nav-*` modes read raw bytes from argv or stdin, so a captured
navigation payload can be decoded without Python or network utilities on the
unit. The shipped diagnostic is a **static musl binary**: `make target-aa-dump`
builds `aa_dump.target`, which the WiFi stage copies to
`/rw_data/wifi/bin/aa_dump.target` with `io_copy` and an executable label.
The static glibc fallback was unsafe: this exact probe SIGILL'd on the Atom HU
even with `-march=x86-64`, and `readelf -n` showed x86-64-v2/v3/v4
requirements. The Makefile now discovers the fetched cross compiler at
`work/x86_64-linux-musl-cross/bin/musl-gcc` (or PATH `musl-gcc`) and refuses
the host-glibc fallback. The 2026-11-27 RIGIMG run copied the binary but logged
"aa_dump diagnostic staged (not executed)"; the musl binary itself has host
smoke coverage, but **no on-car execution yet**. Its modes only parse/encode
bytes and write stdout; they do not send MICOM/CAN data. The 0x8006 decoder is
partial (first turn/road/destination); 0x8007 distance/ETA is decoded, while
lanes, icons and further-step lookahead remain unsupported. Actual cluster writes
stay behind the parked-car gate (gate 4).

**How a fresh capture is produced.** `aa_probe` is opt-in on the stick: it runs
only when a file named `aa_probe` (or `aa_probe_full`) sits in the stick's root
before the plug-in. Without the marker a stick run leaves the previous
`aa_probe.txt` untouched, which is deliberate - the dump is 16 407 lines from
several runs.

The two markers are not a superset relation for our purposes: `aa_probe` already
carries a bounded **ABI landmark** section (the `AppProjection` pid, exe and
cmdline, the `/proc/<pid>/maps` lines for `AppProjection`,
`liblinux-head-unit` and `libImageProvider`, then `base(<module>)` taken from the **first file-backed
mapping at offset 0** - not the first `r-xp`, which sits a page higher and would
shift every RVA by 0x1000), and that is exactly what §5h's RVAs need. `aa_probe_full`
adds the `libva`/IGFX/`i965`/ImageProvider sweep - the video-decoder question of
AA10, not the Bluetooth or cluster work. Two constraints: the landmark section
needs a **running** `AppProjection` (otherwise it says so in one line), and the
base is only meaningful while the session we want to hook is actually up. The
binary pin (`8f0096bc…60e3`) is checked by the hash section independently of the
marker.

**Honest limits.** The maneuver enum names cover the values the reference spells
out; the roundabout and ferry sub-values are answered as "roundabout"/"ferry"
because their individual numbering is not established here, and
`TurnSide` has exactly one measured pairing (2 = right) with 0/1 inferred.
`ManeuverType` and `TurnSide` are both marked unverified in the reference, so an
icon mapped from them is a WIP until the car shows it.

## 5h. What the Gen5W cluster/wireless research pins (external cross-reference)

Source: <https://github.com/MurzzZ/gen5w_l-s5w_l>, revision 3, 2026-11-26
(`docs/PLAN.en.md`, `docs/IMPLEMENTATION.en.md`). Same platform family (Gen5W
Linux, 4.1.27, glibc 2.25, Qt 5.4.1, ConnMan 1.29, wpa_supplicant 2.5) and -
decisive for us - **the same factory build**: their `AppProjection` fingerprint
is `8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3`, identical
to the pin in `docs/wireless-carplay/PROGRESS.md:65` and in
`packages/wifi1s` cp_oem_receiver. So their module-relative addresses describe
*our* binaries, not a neighbour model. Read it as evidence of what is reachable,
not as code to copy: their archive ships documentation only, and every stage
below still needs its own car-side proof.

**1. The cluster path is MICOM CAN, not a cluster API.** They send three frames
through the vendor D-Bus client - the same call our own
`packages/battery/docs/MICOM_WHITELIST.md` already documents:
`com.lge.car.micom` / `/Can` / `com.lge.car.micom.can` / `SetCANMicomRecv`
(and `SetCANTPMicomRecv` for the transported text), envelope
`[id hi][id lo][len][data...]`.

| id | carries | layout as they decoded it |
|---|---|---|
| 0x115 | maneuver + distance | byte0 maneuver type, byte3 direction, bytes4-5 whole distance, high nibble of byte6 unit, low nibble of byte7 decimal tenth |
| 0x123 | approach bar | `00 00 00 00 FF FF 00 LL`, near mode `ceil(100 * m / 400)` min 1, far mode disables the bar |
| 0x1E7 | destination page | byte0 unit + decimal tenth, bytes1-2 ETA hh:mm, byte3 = 00, bytes4-5 whole distance, byte6 = 09, byte7 = 00 |
| TP 0x49B | text | F0 = street (`F0` + text), F4 = destination (`F4 00` + text), UTF-16LE, needs the transport method for long text |

Near/far switches at 400 m (a tested adaptation, not a firmware constant).
Clear is type `08` with byte7 = `F0`. Their maneuver table gives both the near
and far type byte and the direction byte per maneuver - the piece our AA5
checkpoint was missing. And the sender matters as much as the bytes: the micom
service **whitelists the caller basename** (`AppHomeScreen`, `TmsRemoteApp`,
`micommanager_userspace`, `CANService`), which is exactly why our Battery package
already ships a helper called `CANService`; their "copy of the factory D-Bus
client at sender/AppEngineerMode" is the same trick.



**Implemented offline (no sender).** The receive side is now in
`packages/aa/src/aa_nav.c`: `aa_nav_decode_notification` extracts only the pinned
0x8006 fields (first step's 1→1→1 maneuver, road from 1→2→1 with 1→4→1
fallback, first destination's 2→1 name). Lanes, icon payloads, ETA and later-step
lookahead remain unparsed; this is deliberately not a complete
`NavigationNotification` schema. The capture tool exposes it as
`aa_dump nav-notification <hex>`.

The cluster byte builder is `packages/aa/src/aa_cluster.c`. All normal CAN
messages use the documented 11-byte envelope
`[ID high][ID low][DLC=8][8 data bytes]`:

| AA maneuver | near type (<400 m) | far type (≥400 m) | direction |
|---|---:|---:|---:|
| 5 slight left | 0D | 47 | 2A |
| 7 left | 0D | 46 | 24 |
| 9 sharp left | 0D | 45 | 1E |
| 6 slight right | 0D | 42 | 06 |
| 8 right | 0D | 43 | 0C |
| 10 sharp right | 0D | 44 | 12 |
| 11 left U-turn | 1F | 48 | 24 |
| 25 left fork | 19 | AE | 24 |
| 26 right fork | 19 | AD | 0C |
| 36 straight | 0D | 41 | 00 |

Other maneuvers return `AA_CLUSTER_ERR_UNSUPPORTED` rather than borrowing a
nearby arrow. Distances ≤900 m stay in whole metres; >900 m use kilometres
rounded to a tenth. Destination distances use the separate >1000 m threshold;
ETA must be a valid local `HH:mm` string or the encoder refuses the frame. The
0x123 bar uses the measured near-mode ceiling formula and is disabled at 400 m.
Clear is encoded as type 08 / last byte F0.

aa_cluster_encode_text produces only the 0x049B application payload:
street starts with F0, destination with F4 00, followed by validated UTF-16LE.
It does not segment or invoke SetCANTPMicomRecv; the evidence names the
transport method but does not pin its TP packetization. aa_bridge now queues
those bytes from the decrypted session observer alongside measured CAN frames.
The queue is host-tested, not a sender: nothing calls MICOM, CANService, D-Bus,
the network or a car, and all transmission stays behind the parked-car gate until
separately implemented and validated.

**2. The AA navigation metadata comes from the factory process, not from TLS.**
They attach a module inside the running `AppProjection` and hook two guarded
call sites: `CAndroidAutoMain::initOptionalServices` and
`NavigationStatusEndpoint::routeMessage` (RVA `0x29CB80` vtable, CAAPCtrl
`0x14B9C0`). Two warnings that change our own plan:

- **A general `LD_PRELOAD` of a replaced binary was a dead end** for them - the
  SMACK security context changes and factory projection fails; disabling SMACK
  to hide it is explicitly called out as wrong. Keep the factory process and
  attach in-process (their loader uses ptrace; the module must obey the C++/Qt
  ABI of that build).
- Content only: no video inspection, no CAN sniffing - the structured endpoint
  is the source, and displaying AA video does not prove the endpoint is
  enabled. They also patch the advertised AA protocol version 1.5 -> 1.6 in
  `libreceiver-lib.so` memory; that is build-specific and reversible, not a
  recommendation.

**3. Their observed AA field map corroborates and extends `aa_nav`**
(Appendix C; "checked decoder map, not an official schema"):

| message | fields |
|---|---|
| 0x8003 | 1 = 1 means navigation active |
| 0x8004 | 1 step text, 2/3 side (1 = L, 2 = R) and the normalized class |
| 0x8005 | 1 meters to step, 2 optional time - **and `-1` means absent, so the message must not be dropped** |
| 0x8006 | 1->1->1 maneuver type, 1->2->1 street (or 1->4->1), 2->1 destination name |
| 0x8007 | 1->1->1 meters to next step, 2->1->1 destination meters, 2->2 local HH:mm, 2->3 remaining seconds |

Two things follow for us: our `aa_nav` side names were wrong before this
(1 = left, 2 = right - they confirm it, and it is now fixed), and the rich
messages 0x8006/0x8007 carry what a cluster needs, which is why a minimal HUD
cannot stop at 0x8004 alone. Their bug report is a design rule: a `-1` optional
time must not discard the valid distance beside it.

**4. Wireless AA through the factory receiver** - the strategic finding. The
factory libraries already contain `RfcommManager`, `DeviceManager`, a TCP server
and the Wi-Fi parameter handling, so the vendor stack does the WPP exchange and
the AA session itself. They only bridge real Bluetooth SPP (UUID
`4de17a00-52cb-11e6-bdf4-0800200c9a66`) into
`DeviceManager::startBluetoothConnection` over a PTY plus private Unix sockets,
with `VBTSppManager::SendData` for the outgoing direction. Consequences:

- our `aa_sdp`/`aa_rfcomm`/`aa_btboot` codecs are **not** on that shipping path
  (the vendor speaks WPP); they stay valuable as the standalone route and as
  the decoder for captures, which is what `aa_dump` already does;
- their sequence rule matches ours: **the head unit sends first** - waiting for
  the phone's first payload deadlocks;
- `DeviceManager+0x74` is the device type (2 idle, 0 USB, 1 wireless) and
  `+0x70` is something else - restoring the wrong one breaks reconnection;
- cold start after boot needs a queued `CAAPCtrl::onStartAAPInterface` through
  native Qt (metaObject sits in the first vtable slot; a wrong index crashed
  projection). Their acceptance marker is a **new session after cold boot
  without USB first**.

**5. Wi-Fi role handling, from the same build.** ConnMan tethering via
`TetheringIdentifier`, `TetheringPassphrase`, `Frequency`, `MaxSta`, `Tethering`,
and in *their* build `Frequency=int32:36` meant **channel 36**, not 36 MHz (they
ran 5 GHz, `MaxSta=3`).

That is **not** measured on our unit and must not be conflated with what we do
have: our own tether probe used `connmanctl tether wifi on <ssid> <psk> --frequency
5180` (megahertz, per the tool's own help) and the recorded
`TetheringFrequency` property, and every one of those requests came back
`rc=0 rejected=1` (§5c). So on this unit today there are two open questions, not
one: whether our ConnMan accepts a channel number at all, and whether the vendor
refusal covers the property path or only the CLI. Neither matters for the
shipping path — the AP comes from our own supplicant, not from ConnMan — but a
future tether patch must not copy `36` as "channel" without measuring it here.

`AppSetup` switches Wi-Fi off on a `Tethering=true` event; they skip one call in
`WifiMonitor::techPropertyChanged` (RVA `0x3B021B`, bytes `E8 50 C0 48 00`).
Restoration order: end the session, tethering off, radio off, restore the AppSetup
patch, radio on, reconnect the saved service. Losing SSH on the old home-network
address while the AP mode is active is called out as expected behaviour - not a
reason to restart the network stack.

One more measured detail from the same area, now settled in code. The DHCP
client used to install the leased router as the default route the way the
udhcpc script it replaced did, which can take the modem's route with it. Two
measurements, from two tabs, on the same tree:

- the client's `neti_default_route()` sends `SIOCADDRT` **without a metric**, and
  the kernel refuses a second metric-less default route with `EEXIST`, so an
  existing route on another interface is *not* replaced - but a state where no
  default route existed yet (cellular down) did end up pointing at the lease's
  router;
- the client now keeps what exists: default behaviour installs the lease router
  **only when no default route is present**, `--default-route` forces an attempt
  and `--no-default-route` never touches it, and the outcome is reported as
  `route=installed|kept-existing|skipped|failed` in the lease file and on stdout
  (commits `d5ba6b6`, `946029a`).  `EEXIST` is reported as `kept-existing`, not
  as a failure: with a metric-less `SIOCADDRT` the client **cannot** replace an
  existing default route, it can only try to add one.  `failed` is reserved for
  real errors (`EPERM`, `ENETUNREACH`), so the car log distinguishes "the modem
  won" from "the call broke".

The Wi-Fi daemon then logs which interface owns the default route after every
lease - `default route stays on <iface> (modem path intact)` or
`no default route at all (cellular down?)` (commit `6d4e7e7`) - so the car run
leaves evidence instead of an assumption. With that default the daemon needs no
route flag in either mode; an AP/AA session should pass `--no-default-route`
only if we ever want to forbid the box from taking internet through the phone.

**6. The hard warning for our Bluetooth plan: they must not restart `vbtd`.**
Restarting it disrupted `BluetoothHMI`/controller state; repeated failed
connections produced `SDP - no spare CCB for orig` and HFP/A2DP failures -
resource exhaustion, not a recoverable hiccup. This is a direct argument against
the `LD_PRELOAD`-and-restart variant of AA9c and in favour of attaching to the
already running process.

**The ABI check against the live unit (2026-11-26 12:44 UTC probe).**
`AppProjection` was running (pid 3281) and its sha256 was the pinned
`8f0096bc…60e3`, so the landmarks above are the right build. Its first
file-backed mapping at offset 0 was

```
7dfda0b000-7dfdc3c000 r-xp 00000000 … /app/bin/AppProjection
```

which puts the load base at `0x7dfda0b000`, and therefore
`CAAPCtrl::onStartAAPInterface` at `0x7dfdb569c0` and the CAAPCtrl vtable at
`0x7dfde3dad8`. The latest probe printed these three file-backed mappings:

```
7dfda0b000-7dfdc3c000 r-xp 00000000 … /app/bin/AppProjection
7dfde3c000-7dfde41000 r--p 00231000 … /app/bin/AppProjection
7dfde41000-7dfde42000 rw-p 00236000 … /app/bin/AppProjection
```

The function address is inside the first mapping; the vtable is in the second
(read-only) mapping at offset `0x1ad8` from its start (file offset `0x232ad8`).
That is normal ELF segment layout: the second mapping's virtual address is
`base + 0x431000` while its file offset is `0x231000`. This **confirms** the
vtable address is mapped, and also shows why checking only the first mapping
would be wrong. A guarded attachment must check the target against *any*
file-backed mapping of the pinned module, not merely require `address > base`.
The offset-zero mapping is `r-xp` here; that is where this run's base comes
from. ASLR changes the absolute value each boot - stable facts are the RVA and
the freshly measured base, never the sum. The summary `base(<module>)` line was
not printed in this run; the value was computed from the raw offset-zero line.

**All three module mappings are now verified from a live SSH read** (2026-11-26
13:05 UTC, pid 3281; source: `out/aa_probe/aa_probe_live_maps.txt`). The full
per-module mappings and bases are:

| module | base (offset 0) | mapped segments |
|---|---:|---|
| `AppProjection` | `0x7dfda0b000` | `r-xp` offset 0; `r--p` file offset `0x231000`; `rw-p` file offset `0x236000` |
| `liblinux-head-unit.so` | `0x7f2673575000` | `r-xp` offset 0; `---p` `0x9c000`; `r--p` `0x9b000`; `rw-p` `0x9f000` |
| `libImageProvider.so.1.0.0` | `0x7f2672cde000` | `r-xp` offset 0; `---p` `0x29000`; `r--p` `0x28000`; `rw-p` `0x2a000` |

The landmarks are in their mapped segments: AppProjection RVA `0x14B9C0` ->
`0x7dfdb569c0`; AppProjection vtable RVA `0x432AD8` -> `0x7dfde3dad8`
(second read-only mapping, file offset `0x232AD8`); `liblinux-head-unit.so`
RVA `0x29CB80` -> `0x7f2673811b80` (read-only, file offset `0x9CB80`), and
RVA `0x29FCA8` -> `0x7f2673814ca8` (read/write, file offset `0x9FCA8`).

**The report failure and the parser fix are both resolved at the read-only test level.**
The earlier `aa_probe_latest.txt` said all three modules "not mapped" because
BusyBox awk crashed with `free(): invalid pointer`. The Repó tab replaced that
lookup with `grep -F` + `cut` and ran the exact read-only mapping block
(`run_stuff.sh` lines 271–301) over SSH as user `car` on port `2222`: **exit 0**,
all three bases and every mapping row printed on the head unit's BusyBox. That
confirms the parser itself works on-device. The later 15:01 RIGIMG run is not a complete confirmation: its `aa_probe.txt`
block stops after 106 lines at the video-decoder section; it has no ABI mapping
lines or session-bus check, and `aa_probe_full` was not on the stick. The run did
report `aa_dump diagnostic staged (not executed)`. The current bundle is
`MODE=wifi`, remount verification was clean, and the stick is now detached. The
live mapping table above remains from the separate SSH read-only check. The
correct access is account `car`, port `2222` (a `root@22` probe timed out).

**Process is not session.** A prior probe reported `no android_auto on the session
bus` after 3 seconds. The 2026-11-27 15:01 probe block did not include a bus
check, so it neither confirms nor refutes a session in that run. The live
`AppProjection` process and module mappings are not themselves proof of an AA
session; cold-boot-without-USB acceptance remains open.

Consequence for AA9c: the guarded attachment has a validated address pair to
check against on this build, and the check must fail closed when either the hash
or the base is off.

**What this research does not give us:** state of charge in Maps (they only read
navigation), any WPP field numbering (the vendor does WPP, so they never needed
it), or EV energy model work. Our own AA4/BB3 questions stay open.

## 6. Gates

1. Frame and session round-trips against fixed external vectors; malformed
   lengths, flag misuse, fragmentation, interleaving and buffer bounds.
2. State machines survive out-of-order, duplicate and late messages, transport
   loss, cancellation and reconnect with generation-bound teardown.
3. Features: EV data only ever reflects real vehicle state (never synthesized),
   and a missing value stays missing instead of being invented.
4. Cluster/HUD delivery is gated behind an on-car test with the owner present;
   no writes to the cluster while the car is moving.
5. The stock USB path, modem routing, shared micom helper, Battery, Tweaks and
   approved Reboot behaviour stay untouched.
6. Everything that is not car-validated is marked WIP wherever it appears.

## 7. Preserved boundaries

Inherited from `docs/wireless-carplay/PROGRESS.md` and `AGENTS.md`: owner
hardware only, no OEM binaries or credentials in Git, exact hash gates for any
firmware-specific byte change, no global radio or Bluetooth replacement, no
authentication bypass, no guessed ABI, first-action cleanup stays first, and
the `wifi1b` C1-reviewed index is not disturbed by this work.

## 8. Next action

The order changed twice: §5e made the unit the receiver, §5b-2 removed the
receiver from the job entirely. What is left is a pass-through middle, and the
first deliverables need **no hardware at all**:

1. **AA5 — navigation out** (`aa_nav`): subscribe to the NAVIGATION channel,
   extract the turn-by-turn events, and push them down the cluster path the
   car already accepts (`com.mnsoft.navi.canservice`, the `0x4E8`/`0x4CC`
   frames `packages/battery` already injects). No hardware: our scripted phone
   can drive the channel. This is the HUD half of the owner's missing features.
2. **The sensor-injection path**: the middle must answer the head unit's SENSOR
   request itself instead of forwarding it, from `battery`'s I-CAN decode
   (`aa_sensor` builds that message today). Testable the same way: a scripted
   head unit asks, we answer with a live state of charge. This is the EV half.
3. **The pass-through core**: forward every other channel verbatim (no video or
   audio understanding), which also means the only *new* protocol piece is the
   **TLS server** half toward the car (§5b-2).
4. Deferred until the middle exists: AA9c (the vendor SDP/RFCOMM shim) and
   AA7-unit, which are only needed if the phone link is wireless. The bridge
   board (§5e-3) is the hardware fallback for the middle.

Role map to keep in mind (from the same reference commit): wired AA puts the
head unit in the USB-host *and* TLS-client role (SSL_set_connect_state) with the
phone as accessory and TLS server; wireless AA keeps those TLS roles and only
swaps the pipe, with the phone dialling the endpoint the head unit announces
over RFCOMM. Our `aa_session` is the head-unit role — the useful half for the
wireless side and for tests — and the mirror is the half that talks to the car.

Open follow-ups (on-unit): the discovery response advertises sensor, navigation and input
only, so the phone will not open video or audio against this checkpoint; their
focus requests are counted as ignored. The navigation channel number 9 is a
local assignment declared in the descriptor, not a protocol constant. The TLS
seam takes a provider from the transport; until AA6/AA7 exist, the only provider
is the deterministic test one, which is not a cipher. Two EV items are still
open: the discovery response does not yet declare the electric fuel type or EV
connector list (the phone currently relies on sensor type 23 alone), and no
capture proves the VEM is enough for arrival estimates on this car — the battery
figures come from Battery's I-CAN decode, which is validated on the car, but the
Maps side is not.
