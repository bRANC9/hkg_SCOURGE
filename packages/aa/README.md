# AA core

The Android Auto side of the projection work: one protocol core, two
transports. Wired (USB AOAP) and wireless (Bluetooth bootstrap, 5 GHz AP, then
TLS over TCP) share the same frame layer, protobuf message set and channels, so
anything implemented above the transport — EV energy data, navigation
turn-by-turn, video, input — only has to be written once.

**Status: research-quality, host-tested source plus a dormant compose payload. A hash-gated WIP bundle builder, reversible HU test deploy, and VBTD-restart SPP keepalive now exist; no complete wireless-AA phone session or rendered AA display is validated.**

For the owner-firmware build, cross-repository hash comparison, experimental HU install/status/restore flow, and current blockers, see [Wireless AA WIP deployment](../../docs/39-wireless-aa-deployment.md). The runtime installer requires explicit WIP confirmation, does not persist across reboot by default, and can opt into a reboot autostart unit (see that doc).

External-owner field report (same EU 260128 build, 2026-12-05): vendor `ListenSPP` opened a dynamic RFCOMM channel (3 on that car); the phone exchanged WPP, joined the AP and started AA, then failed at TCP/TLS 5288 because no listener was active. This does not validate our fixed-channel-8 shim or `aa_sessiond`. See [the report](https://github.com/Fidel10/ioniq5-gen5w-car-tweaks/commit/45a7a891cbf5e52750ac474f36404b1699fc3701).

The phone-side [WPP reference](https://github.com/mrmees/open-android-auto/blob/main/docs/channels/wifi-projection.md) documents newer messages 4/5/11. `aa_btboot` now has host-tested codec-only helpers for those messages, but the runtime adapter still uses legacy IDs 1/2/3/6/7; modern setup/token sequencing is not enabled. Our `aa_sessiond` is an AAP-framed session runner, not a WPP raw-TLS TCP listener: it sends `SSL_HANDSHAKE` records inside AAP control frames. WPP requires TLS on TCP first, then AA framing. A separate `aa_wpp_tls_socket` primitive is now host-tested for phone-as-TLS-server/HU-as-TLS-client, but it is not integrated into a 5288 listener, AA session, or renderer. Do not treat its host TLS tests as a 5288 WPP interoperability test.

OpenSSL TLS client/server providers, the phone-facing `aa_sessiond` runner and
the car-facing `aa_mirror_session` wrapper are host-tested against fake peers.
The bridge core is transport-neutral so AOA-USB and wireless-TCP adapters can use
the same session/router behavior. AOA USB is not implemented yet; host tests only
prove forwarding of non-control channels already opened on both session legs.
TLS identities are always caller-supplied; strict mode also requires a CA and peer
name. No credentials are generated or included by default. Tests use disposable
certificates. A pinned OpenSSL 3.5.10 static-musl target build is available. The
Bluetooth shim can start it after WPP endpoint readiness only when the target binary
and external identity files exist; neither is deployed/phone-tested on the HU.
The debug daemon is not installed or activated. The `aa` compose package builds
the target-ABI `libaa_bootstrap.so` and installs it under `/rw_data/aa/bt/`
without arming it or restarting vbtd. There is no deployed production bridge or car validation. `aa_sessiond` reads
`/rw_data/battery/status.json` only when `--vehicle-profile` names a registered
vehicle and `--profile-verified` is explicitly supplied; unset, unknown or
unverified profiles suppress EV output. The only current profile is
`ioniq5-2021-lr-rwd` (2021 Ioniq 5 Long Range RWD). Profile identity is separate
from live SoC/capacity and never invents pack telemetry. Missing/stale `ev_valid`
clears the snapshot; range, charge/discharge limits and regen remain unknown. aa_session also exposes
decrypted NAVIGATION messages to aa_bridge, which queues measured cluster CAN
frames / TP text payloads, but no sender is wired. Tests are host-side proofs only,
not on-car validation.

## TLS identity without phone modification

OpenAuto is built on AASDK. The [AA-Bridge provenance note](https://github.com/alimorgaan/AA-Bridge/blob/main/app/src/main/assets/aa/PROVENANCE.md)
identifies `headunit.crt`/`headunit.key` as the publicly distributed AASDK head-unit
identity: a JVC Kenwood leaf certificate under the Google Automotive Link chain.
Presenting it does not install anything on the phone or change its trust store; it
means the phone sees the HU as JVC Kenwood. Its public availability is not a
guarantee of continued Google acceptance, and the private key must not be
committed to this repository or published in a release.

`aa_sessiond` keeps strict phone chain and hostname verification by default. The
explicit `--aasdk-compat` option mirrors the AASDK interop behavior: it still
presents the caller-supplied HU certificate/key, but skips verification of the
phone server certificate and omits SNI. This weakens server authentication; use
only on the paired, password-protected AA WLAN. On the HU, this policy is gated by
an explicit empty `aa_aasdk_compat` marker at the USB root; the installer creates
`/rw_data/aa/AASDK_COMPAT`. Without the marker, the shim does not start the session
daemon. The phone-role TLS provider remains strict. Example compatibility launch
(host/debug only):

```sh
aa_sessiond --aasdk-compat --cert /rw_data/aa/tls/headunit.crt --key /rw_data/aa/tls/headunit.key --bind 127.0.0.1
```

To fetch the public AASDK identity yourself, run `sh packages/aa/scripts/fetch_aasdk_identity.sh`.
It verifies the upstream Git blob hashes, the published leaf fingerprint and the
certificate/key match, then writes a private copy under `work/aa-aasdk-identity`.
It refuses to overwrite an existing destination. Build a private USB payload with:
`AA_INCLUDE_SESSIOND=1 AA_TLS_IDENTITY_DIR=work/aa-aasdk-identity sh packages/aa/scripts/build_payload.sh work/aa-aasdk-usb`.
The default build still contains no credentials; the key is never added to source.
To enable the compatibility mode, put an empty `aa_aasdk_compat` marker at the
stick root. No private payload has been deployed on the HU or tested with a real
phone.

## Why this exists

`docs/22-aa-core.md` carries the reasoning. In short:

- The head unit's stock Android Auto is wired-only and vendor-owned
  (`AppProjection`); the repo previously touched nothing but its D-Bus
  play-enable signal (`packages/tweaks/src/tweaks_daemon.c`).
- A transparent wireless-AA dongle cannot deliver the two features owners ask
  for: navigation turn-by-turn to the cluster/HUD, and battery state of charge
  to Google Maps. Both need a party inside the AA session, because both are
  messages the phone only receives from the head unit.
- The OEM projection stack on this unit speaks wired AA only, so the shared
  core is the only place where one implementation serves both transports.

## Layout

| Path | Contents |
|---|---|
| `src/aa_wire.h`, `src/aa_wire.c` | Frame codec: header/size parsing, fragmentation, bounded reassembly, strict validation. No allocation, no I/O, no logging. |
| `src/aa_channels.h`, `src/aa_channels.c` | Channel IDs, control message IDs, feature names. |
| `src/aa_proto.h`, `src/aa_proto.c` | Protobuf wire codec: varints, length-delimited fields, skipping, UTF-8 strings, nested-message writer that fails closed. |
| `src/aa_control.h`, `src/aa_control.c` | Control-channel state machine: version negotiation, auth complete, service discovery (sensor, navigation and input channels), channel open, ping, shutdown. Clock-free and transport-agnostic. |
| `src/aa_tls.h`, `src/aa_tls.c` | TLS seam: a memory-BIO-style provider contract, handshake sequencing, round and size bounds, and the establishment gate on encrypt/decrypt. No cryptography, no key material. |
| `src/aa_aoap.h`, `src/aa_aoap.c` | AOA accessory-mode responder: the vendor control requests a head-unit host sends (protocol query, six identification strings, START), the string table, the START gate and the descriptor values a platform layer needs. |
| `src/aa_sensor.h`, `src/aa_sensor.c` | Sensor channel: repeated channel open, start handshake, the five simple value events and the EV energy model toward the phone. Encodes only the model fields with real-car evidence. |
| `transport/aa_tcp.c`, `transport/aa_tcp.h` | The wireless pipe: listener, accept, and a byte pump between a socket and the session (queued frames leave before the first read). The engine stays socket-free. |
| `transport/aa_tls_openssl.c`, `transport/aa_tls_openssl.h` | TLS 1.2 client and phone-role server providers using memory BIOs. The client defaults to explicit CA + peer-name verification; opt-in AASDK compatibility presents caller-supplied cert/key while skipping phone-server verification/SNI. Host-tested only. |
| `scripts/build_payload.sh`, `scripts/build_sessiond_target.sh`, `scripts/run_stuff.sh`, `scripts/run_stuff_restore.sh`, `scripts/aa-vbtd-wrapper.sh`, `scripts/aa-disarm.sh`, `scripts/aa-arm-now.sh`, `scripts/aa-popup-choice.sh` | The `aa` compose payload: builds and installs the target-ABI `libaa_bootstrap.so` dormant under `/rw_data/aa/bt/`; `AA_INCLUDE_SESSIOND=1` also builds and stages static target `aa_sessiond`; the installer copies it dormant, and the Bluetooth shim launches it only after WPP endpoint readiness when `aa_aasdk_compat` and the external identity exist; restore stops it by PID and removes the binary while preserving TLS files; `aa_arm` patches the vendor boot script for a trial boot, with wrapper/watchdog fallback and automatic disarm after two failed boots; `aa_reboot` arms immediately and only asks for a reboot on failure; `aa_select` patches the **AppProjection app screen itself** (`/app/share/AppProjection/qml/main.qml`). Unit DLT showed AppProjection asserting its dim/SSOSD state while SystemPopup had `rowCount=0` and sent no notification. The app overlay appears only while AppProjection is shown, offers Android Auto / CarPlay, and POSTs `/ap/start` only after a button tap. The generic USB and AA-init SystemPopup QML remain untouched. Backups are byte-exact and md5-rotated after firmware changes; `revert` refuses to overwrite a file with no patch marker. The stage reports `popup_surface=phone_projection_app`. Restore removes the patch. |
| `tools/aa/aa_bootstrap.c`, `src/aa_btboot.c` | On RFCOMM open, send WPP StartRequest to the fixed AA endpoint and request the existing local `/ap/start?method=static&purpose=aa` route if no endpoint exists; wait for WiFi daemon endpoint publication before replying with SSID/key/BSSID. Fake VBTD + fake WiFi API test passes. The real radio/AP is not proven. |
| `daemon/aa_daemon.c` | Debug daemon: `/status`, `/ap-check` (validates an AP readback with the bootstrap rules and pins it) and `/saved`. The WiFi app ships its own Android Auto tab (`/aa/check` in `wifi_daemon`, commit `8744dec`), so this daemon carries no page snippet any more: what it adds is the validation and the pinned AP readback. |
| `daemon/aa_session_daemon.c` | Host-tested TCP/TLS runner; strict mode requires CA, peer name and client identity, while `--aasdk-compat` requires the caller-supplied HU identity and skips phone-server verification. The target shim binds the AP endpoint and launches it before sending WifiInfoResponse, only when the optional binary, external TLS identity and explicit `aa_aasdk_compat` marker are installed. Battery EV output still requires a registered `--vehicle-profile` and explicit `--profile-verified`. No HU/phone test yet. |
| `src/aa_wireless.h`, `src/aa_wireless.c` | The wireless path as one object: AP readback in, bootstrap packets out, and once the phone joins the AP a live head-unit-role session. No sockets, no Bluetooth, no clocks — a transport only moves bytes. |
| `src/aa_mirror.h`, `src/aa_mirror.c` | Phone-role protocol state machine: answers the version request, sends discovery, opens wanted channels, starts the EV sensor and reports the energy model it receives. |
| `src/aa_mirror_session.h`, `src/aa_mirror_session.c` | Car-facing phone-role protocol wrapper: AAP framing, TLS-server handshake, encrypted mirror replies and decrypted channel observers. No USB/AOA I/O. |
| `src/aa_bridge_router.h`, `src/aa_bridge_router.c` | Transport-neutral opened-channel router between session objects. AOA-USB and wireless-TCP adapters can use the same routing policy; SENSOR stays local and NAVIGATION remains observable. No control negotiation or CAN/MICOM sender. |
| `src/aa_rfcomm.h`, `src/aa_rfcomm.c` | RFCOMM (GSM 07.10) frame layer and the head-unit multiplexer: framing, the GSM CRC-8 FCS, SABM/UA/DM/DISC/UIH, the PN and MSC commands a phone sends, credit-based flow, and a one-byte-at-a-time resynchroniser. This is the transport `aa_btboot` runs on. |
| `src/aa_sdp.h`, `src/aa_sdp.c` | SDP: the service record that makes a phone find us (the AA UUID alone, L2CAP PSM 3, our RFCOMM channel) and a responder for the three request kinds a phone sends. Without this record there is no wireless session at all. |
| `src/aa_nav.h`, `src/aa_nav.c` | NAVIGATION capture decoders: 0x8003 state, 0x8004 flat turn, 0x8005 legacy distance/time (preserving distance when time is -1), 0x8006 first-step maneuver/road and first destination name, 0x8007 step/final-destination distance, local ETA and remaining seconds. The 0x8006 decoder is intentionally partial; lanes, icons and lookahead are not decoded. |
| `src/aa_cluster.h`, `src/aa_cluster.c` | Pure byte builders for measured Gen5W MICOM envelope frames 0x115/0x123/0x1E7 and the UTF-16LE 0x049B text application payload. No D-Bus, CAN, MICOM or TP segmentation/sending. Actual writes remain parked-car gated. |
| `src/aa_bridge.h`, `src/aa_bridge.c` | Host-only session observer: decrypted NAVIGATION events become a bounded queue of those cluster outputs; Battery-owned aa_sensor_vehicle snapshots go through the existing session EV SENSOR encoder. No sender or Battery I/O. |
| `src/aa_vehicle_status.h`, `src/aa_vehicle_status.c` | Flat Battery `/status` → `aa_sensor_vehicle` seam: reads validated EV SoC (with legacy `soc_pct` fallback) and pack capacity, refuses missing/invalid EV data, and leaves range/powers/regen unknown. `aa_sessiond` uses it only after profile gating. |
| `src/aa_vehicle_profile.h`, `src/aa_vehicle_profile.c` | Separate static identity registry (currently only 2021 Ioniq 5 Long Range RWD); publishing also requires an explicit verified-profile flag. Live telemetry is never stored in the profile. |
| `src/aa_session.h`, `src/aa_session.c` | Session glue: frames in, frames out. Decodes frames, decrypts encrypted payloads, drives `aa_control` and `aa_sensor`, encrypts everything that leaves after the handshake, and queues complete frames for a transport. Exposes decrypted NAVIGATION and generic opened-channel relay hooks. |
| `tests/aa_wire_test.c` | Fixed external byte vectors, round-trips, byte-at-a-time streaming, malformed corpus, deterministic pseudo-random round-trips. |
| `tests/aa_proto_test.c` | Varint vectors and errors, field iteration and skipping, UTF-8 and string bounds, nested writer including its overflow mode. |
| `tests/aa_control_test.c` | The happy path to READY, fixed message vectors, channel-open accept/refuse, ping echo, shutdown, and the error policy. |
| `tests/aa_tls_test.c` | Provider contract and guards: establishment gate, handshake rounds, blob bound, provider errors, `take()` buffer handling. |
| `tests/aa_tls_openssl_test.c`, `tests/test_tls_openssl.py` | Fake-phone TLS 1.2 integration: strict chain/name rejection, AASDK-compatible no-SNI handshake, HU client-identity validation, encrypted request/reply and wrong-CA/hostname refusal. Ephemeral cert/key are generated and deleted in a temporary directory. |
| `tests/test_session_daemon.py` | Full loopback integration with a Python TLS MemoryBIO phone: version negotiation, TLS 1.2, discovery, sensor open/start, initial EV SoC/capacity push, updated Battery snapshot push, READY state, and clean peer close. Test credentials/status file live only in a temporary directory. |
| `tests/aa_nav_test.c` | Fixed vectors for 0x8003/0x8004/0x8005/0x8006/0x8007, including 0x8006 road fallback, unknown fields and truncated nested-message refusal, plus the -1 optional-time regression. |
| `tests/aa_cluster_test.c` | Exact 11-byte frames for supported maneuvers, near/far and 400 m boundary, bar ceiling, destination/ETA, UTF-16LE (including surrogate pairs), invalid UTF-8, unsupported maneuvers and missing ETA. |
| `tests/aa_rfcomm_test.c` | Both canonical frames, the GSM FCS and its residue, one- and two-octet lengths, the whole phone-side handshake (SABM, PN, SABM N, MSC), credit flow, byte-at-a-time feeding, DM/NSC refusals and resynchronisation after noise. |
| `tests/aa_sdp_test.c` | The AA UUID, the record checked field by field against real-record encodings, and all three request kinds including the foreign-UUID and unknown-handle answers. |
| `tests/aa_sensor_test.c` | Repeated channel open, start handshake, value-event vectors, range gates and the EV model parsed back field by field. |
| `tests/aa_vehicle_status_test.c` | The Battery status seam: published EV SoC/capacity, legacy SoC fallback, missing EV data, missing SoC, capacity overflow/bounds, malformed input and empty input. |
| `tests/aa_vehicle_profile_test.c` | Exact 2021 Ioniq 5 LR RWD identity lookup; unsupported IDs and known-but-unverified profiles are EV-denied. |
| `tests/aa_aoap_test.c` | The exact host request sequence, the stored string table, START gating and the refusal paths. |
| `tests/test_tcp.py` | A scripted phone over a real loopback socket: version, handshake, auth, discovery, sensor open and start, ending in `state=ready`, `ev=yes`. |
| `tests/test_daemon.py` | Starts the daemon on an ephemeral port, checks `/status`, a good `/ap-check` (pins and saves), a lowercase BSSID and a public address refused, and that the saved endpoint survives a restart. |
| `tests/aa_wireless_test.c` | The full path with the real Wifi1b numbers: readback, five RFCOMM stages, then version → handshake → auth → discovery → sensor → EV push. |
| `tests/aa_ap_test.c` | A Wifi1b-shaped readback through the codec into the first packet, and every refusal the seam must make. |
| `tests/aa_mirror_test.c` | The phone-side conversation with head-unit messages generated by the head-unit code, a refused channel, a sensor-only unit and the EV read-back. |
| `tests/aa_mirror_session_test.c` | Host-only framed phone-role flow: version, TLS server handshake, discovery, channel opens, EV event and decrypted NAVIGATION callback; strict and ASan/UBSan. |
| `tests/aa_bridge_router_test.c` | Fake-TLS routing checks for already-open audio/video/NAVIGATION channels in both directions, local SENSOR handling, unopened-channel refusal and NAVIGATION observer preservation. |
| `tests/aa_btboot_test.c` | Framing vectors in both readings, BSSID canonical text, credential and address validation, the full handshake, refusal and out-of-order paths. |
| `tests/aa_session_test.c` | A scripted phone through version, handshake, auth, discovery, channel open, ping, shutdown, EV SENSOR injection and encrypted NAVIGATION-to-cluster queueing, plus early-encryption, flood, oversized-handshake, partial-frame and foreign-channel paths. |
| `tests/proto/aa_differential.proto`, `tests/aa_dump.c` | Second opinion from the official protobuf tooling: `protoc` decodes what our encoders produced, and our decoder parses what `protoc` encoded, so the two independent statements of the same wire facts are cross-checked. |
| `probes/bt_owner.c` | Diagnostic for the kernel Bluetooth path: whether our process could bind the SDP (L2CAP PSM 1) and AA RFCOMM (channel 8) sockets. On the measured unit the answer is *unavailable* — no kernel Bluetooth stack exists at all (`docs/22` §5b), the vendor daemon is the stack — so this now records the errno and the adapter/module evidence; the real route is the vendor's exported SDP/RFCOMM API via `tools/bttap` |
| `probes/vbtd_api.c` | (shipped by the WiFi stage as `combo/aa/vbtd_api.target`, writes `/rw_data/aa/bt_api.json`) Reads an ELF's `.dynsym` and answers whether the vendor Bluetooth stack **exports** `SDP_CreateRecord`, `SDP_AddServiceClassIdList`, `SDP_AddAttribute` and `RFCOMM_CreateConnection` — the condition for `dlsym` to find them from inside `vbtd` (`docs/22` §5b). Writes `{"sdp_api":…,"rfcomm_api":…}` for the WiFi status JSON; a string search cannot distinguish an export from an import |
| `tests/test_aa.py` | Builds and runs every program (strict, then ASan/UBSan), runs the `protoc` cross-check and enforces the source policy: SPDX, no allocation/sockets/threads/I-O, no protobuf runtime or TLS library, no reference-library code. |

## Building for the head unit

The host build here is for tests only. Anything shipped to the unit must be
built with musl and a baseline ISA: a glibc-static binary died with SIGILL
(`code=dumped, signal=ILL`) on the unit's Atom-class CPU on 2026-11-22, which is
why Battery moved to `musl-gcc -march=x86-64 -mtune=generic` as well.

```sh
sh scripts/00_fetch_third_party.sh      # once, fetches musl
cd packages/aa && make target-aa_daemon # -> aa_daemon.target (static-pie)
```

## Run

```sh
sh -c 'cd packages/aa && make check'
```

## Not implemented yet

A real TLS provider (a transport checkpoint supplies one backed by a library),
a complete navigation session state machine, the video/input channel state
machines, and the wireless bootstrap. The receive-side navigation decoders and
offline cluster byte encoders exist but are not wired to a live session or sender.
The route decided in `docs/22-aa-core.md` §5e is the **on-unit** one, so the
next steps are the `bt_owner` probe, the video question and then the bootstrap on
the unit; the phone-role mirror and the bulk frame pipe only matter on the bridge
fallback. Video and audio channels are deliberately not advertised
by the discovery response yet, and the discovery response does not yet declare
the electric fuel type or EV connector list. See the checkpoint list in
`docs/22-aa-core.md`.
