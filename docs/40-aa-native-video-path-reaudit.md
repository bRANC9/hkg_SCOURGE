# Native Android Auto / Wi-Fi Projection Path — REA/Ghidra Audit

## Scope and artifact

Read-only analysis with REA/Ghidra 12.2 of `work/rootfs/app/lib/liblinux-head-unit.so` (ELF x86_64, SHA-256 `11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267`). No source files or binaries modified; no deployment or vehicle testing. The workspace search found no AppProjection binary/path under `work/rootfs/app/**`.

Addresses below are Ghidra image addresses. Pseudocode is decompiler output, not original source. Findings are static observations and do not establish runtime execution.

## Observed call/setup path

- `CAndroidAutoInterface::init(unsigned int)` at `0x167c40` logs, calls `CAndroidAutoMain::init(...)`, then `CAndroidAutoMain::run()` if init succeeds.
- Per the review-provided Ghidra findings (not independently re-decompiled in this pass), `CAndroidAutoInterface::setInstanceIWifiProjectionServiceCB` at `0x169c10` delegates to `CAndroidAutoMain::setInstanceIWifiProjectionServiceCB` at `0x1468b0`. That method sets a flag, stores callback state, and calls `DeviceManager::setWifiService(true)`. Its code-reference inventory returned 7 incoming references; this does not prove which runtime path invokes them.
- `CAndroidAutoMain::initOptionalServices(unsigned char*)` at `0x14b1b0` contains the Wi-Fi setup branch guarded by byte `this+0x80835`. If `DeviceManager::getControllerType()` is 1, it obtains `DeviceManager::getWifiInfo()` and copies fields into the main object's Wi-Fi credential storage. It then allocates/stores `LinuxWifiProjectionEndpoint` at `this+0x80138` and calls its init with credentials at `this+0x80640`. A false return logs “Fail to init Wifi Projection”. This establishes a gated init/registration path, not proof of successful session reception.
- `LinuxWifiProjectionEndpoint::init(CarWifiCredentials const&)` body is `0x1272c0–0x12750e`. `0x11fe20` is a thunk to that body. Pseudocode creates callback/shared state, calls `WifiProjectionEndpoint::registerCallbacks(this+0x10)` when present, calls `GalReceiver::registerService(this+8)` when present, assigns/updates local credential fields and copies a vector from the argument. Its return is the GalReceiver registration result (or zero if absent). This body contains no explicit socket/bind/listen/accept, D-Bus, or media-render API call.
- Incoming Ghidra references to `0x1272c0` include the thunk `0x11fe20` and references/table or data locations `0x188ba0`, `0x18b310`, and `0x39e188`; the latter are not by themselves proof of execution or a complete virtual-dispatch graph.

## Connection-info setter and observed handoff

- `CWifiProjectionServiceInterface::setWifiConnectionInfo(string const&, WifiInfo const&)` at `0x16c2f0` checks its main-interface pointer and forwards to `CAndroidAutoMain::setWifiConnectionInfo`.
- Main setter `0x1472b0` logs receipt of RFCOMM socket path and Wi-Fi information; if its `DeviceManager*` at `this+0x80160` is non-null, it calls `DeviceManager::setWifiConnectionInfo(WifiInfo const&)` and `DeviceManager::startBluetoothConnection(string const&)`.
- `DeviceManager::setWifiConnectionInfo` at `0x15ee00` forwards to `RfcommManager::setWifiConnectionInfo` through its member at `this+0x28`. Ghidra resolves the latter to a tiny thunk at `0x120580`; its pseudocode tail-calls another same-named implementation. That implementation has not been resolved here.
- `DeviceManager::startBluetoothConnection(string const&)` at `0x161e10` checks for an RFCOMM manager, obtains device info using the RFCOMM socket path, then calls `RfcommManager::start(path)`. Failure updates Wi-Fi connection failure state. This is evidence for an RFCOMM/Bluetooth connection startup path; it does not demonstrate a Wi-Fi TCP 5288 listener or AA video stream handoff.

## Stream-handoff conclusion

The observed chain reaches callback registration and a GalReceiver service registration, and the connection-info path hands an RFCOMM path plus Wi-Fi info to DeviceManager/RfcommManager. No examined body establishes the downstream D-Bus/socket receive path or the point where video bytes reach the vendor media/renderer chain. Thus it is **not established** that calling `LinuxWifiProjectionEndpoint::init` alone opens a native WPP/video receiver. The supplied functions show setup and registration, but not the complete receive-to-render route. Earlier project knowledge says AppProjection itself does not decode video; vendor media service does, but that is not independently demonstrated by the Ghidra observations in this report.

## WifiInfo layout

The current trace confirms `WifiInfo` is passed by reference through setter functions and that `initOptionalServices` copies multiple values from a returned WifiInfo into stored credentials. It does **not** establish a complete, field-named C++ struct layout (field names, offsets, types, sizes, or packing). No layout should be inferred solely from decompiler local variables or guessed offsets. Exact member accessors/serialization and caller-produced values remain to be examined.

## Open questions / next highest-value work

1. Resolve the concrete non-thunk `RfcommManager::setWifiConnectionInfo` implementation behind thunk `0x120580`; inspect its xrefs and stored-field reads.
2. Follow `WifiProjectionEndpoint::registerCallbacks` callbacks and their consumers, including indirect/vtable targets. Identify any D-Bus or socket service entry, accepted connection, and protocol handling.
3. Trace any TCP server/client/session path from connection startup through video frame parsing to `MediaFrameworkInterface`/`VideoSink` calls. Establish whether the stream is raw WPP, AAP, or another vendor protocol.
4. Identify the protobuf `WifiInfo` producer/accessors and all reads/writes; recover field offsets/types and validate with independent call sites.
5. Locate the AppProjection executable/library in another available image/rootfs and compare its start-gate behavior to this service path.

**Highest-value next question:** which callback/service consumer actually accepts the phone's Wi-Fi projection stream, and where does its video payload enter the vendor media pipeline? This should resolve both whether native reception is opened and the missing transport-to-renderer handoff.

## Confidence and evidence boundary

- **High for observed local behavior:** addresses and pseudocode described above for `0x1272c0`, `0x14b1b0`, `0x16c2f0`, `0x1472b0`, `0x15ee00`, and `0x161e10`; direct Ghidra references for `0x1272c0`.
- **Medium/partial:** callback registration implications and setup-path interpretation; indirect dispatch can hide consumers.
- **Unknown / not proven:** listener protocol, D-Bus path, 5288 behavior in this native library, WifiInfo struct layout, stream-to-renderer path, runtime reachability, and AppProjection binary behavior.
- The 0x169c10/0x1468b0 callback-registration details were provided by the Repo review agent; this report marks them as supplied rather than independently confirmed here.


## Addendum — receiver protocol and AppProjection artifact (2026-12-06)

The matching AppProjection artifact is now available at `work/rootfs/app/bin/AppProjection` (SHA-256 `8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3`, GNU build ID `cc44b1a8260ed34a0a448dfe18f99d4630d337e9`). Its adjacent `liblinux-head-unit.so` is the REA target from this report (SHA-256 `11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267`, GNU build ID `1426a62bcaa73c2cb20fbc7e61a931f3a39997fc`). Static ELF inspection confirms AppProjection has `liblinux-head-unit.so` as a dependency and imports `CAndroidAutoInterface::init(unsigned int)` and its constructor dynamically. Its dynamic imports do **not** include a Wi-Fi projection callback setter. Interposing the imported init symbol is therefore symbol-level feasible; it does not prove that the private-offset setter hook is safe or that registration opens video reception.

The previously missing `libreceiver-lib.so` was analyzed separately (SHA-256 `124796e1c62220f62471d4ea8fb0372fdf90049aca698cd2284c594d26541718`, build ID `1c82d81fba2ccf58ab9b6d53150020078719639c`):

- `WifiProjectionEndpoint::registerCallbacks` at `0x1f00d0` replaces/stores a shared callback object (fields at endpoint offsets `0x40/0x48`). This is registration, not a transport start.
- `WifiProjectionEndpoint::routeMessage` at `0x1f06d0` accepts message `0x8001` only, parses `WifiCredentialsRequest`, and invokes `handleWifiCredentialsRequest`; other message IDs return `0xffffff03`.
- `handleWifiCredentialsRequest` at `0x1f0160` calls a method on the registered callback object to obtain credential data, constructs `WifiCredentialsResponse`, marshals protocol message `0x8002`, then queues it through `MessageRouter::queueOutgoing`. This is a credentials request/response path, not observed video payload handling.
- `GalReceiver::registerService` (`0x1f67e0`) delegates to `MessageRouter::registerService`; `GalReceiver::init` sets up the router/channel manager and service registrations; `GalReceiver::start` calls `Controller::start`, which sends a protocol version request. Those bodies show protocol plumbing, not a TCP socket or renderer handoff.

**Updated conclusion:** the native Wi-Fi projection endpoint is proven to register a protocol service that answers a credentials request. The examined route does not establish a phone-to-head-unit video stream, TCP/5288 listener, or media-renderer handoff. Next REA work: trace the callback implementation supplied by `LinuxWifiProjectionEndpoint::init`, the concrete `RfcommManager::setWifiConnectionInfo` implementation and startup, and any separate WPP/TCP server path.


## Addendum — TCP startup and video sink boundary (2026-12-06)

Further Ghidra observations in the same `liblinux-head-unit.so` build:

- `RfcommManager::handleStartRequest(string const&)` at `0x127f30` dispatches a callback through `mDeviceManagerCallback` vtable slot offset `+0x70`. The exact dynamic target/signature is not yet resolved.
- `DeviceManager::startTcpConnection(path)` at `0x15f3f0` requires a matching device record and `mWifiService != 0`; it creates a `TcpServer`, calls `RfcommManager::getWifiConnectionInfo()`, sets device state, then calls `TcpServer::start(address, port)`. The two start arguments are taken from the copied Wi-Fi info, but their field identities/values are not recovered.
- `TcpServer::openSession` at `0x141520` creates an IPv4/SOCK_STREAM socket, binds to the supplied address and port, then listens with backlog 128. `TcpServer::start` at `0x141c50` launches the accept thread after successful bind/listen. `TcpServer::run` at `0x1428f0` selects and accepts clients, stores accepted descriptors, and dispatches callbacks through owner vtable offsets `+0x40` or `+0x58`; the observed body does not read client payload bytes. No `5288` literal was found in the defined-string search; that is not proof no immediate constant exists.
- The video sink callback `VideoSinkCallbacksBase::dataAvailableCallback` at `0x1308f0` forwards callback frames to external `MediaFrameworkInterface::queueMediaFrame` (thunk callsite about `0x13093a`) and acknowledges them through `MediaSinkBase::ackFrames`. `playbackStartCallback` at `0x130980` calls external `MediaFrameworkInterface::startPlay`; `sourceVideoConfigCallback` at `0x133f50` chooses a supported resolution, sends a marshal event, and applies properties via external `MediaFrameworkInterface::setMediaProperty`. These establish a sink-to-media-framework boundary, not the incoming network-to-sink path.
- The incoming references to the `queueMediaFrame` thunk (`0x120690`) are from audio/video sink callbacks in this ELF; no incoming edge from `TcpServer` or the previously examined RFCOMM path was observed. This is a bounded Ghidra reference result, not proof of no indirect/runtime linkage.

**Updated status:** a native TCP listener and a separate video sink/media callback boundary are both present in the vendor stack. Their transport-to-renderer connection, actual listener port and protocol, and runtime reachability are still unproven. Do not equate this generic IPv4 listener with raw WPP/TLS 5288 without the missing callback/port/dataflow evidence.


## Addendum — callback slot and wireless request semantics (2026-12-06)

- `DeviceManager::start()` at `0x163050` constructs a small `DeviceManagerCallback` object (vtable at `0x39d020`) and passes it to `RfcommManager::RfcommManager(IDeviceManagerCallback*)` at `0x1292e0`. This resolves the callback object used by `RfcommManager`; it is not the `CAndroidAutoMain` vtable.
- At the observed vtable address, slot offset `+0x70` points to `DeviceManagerCallback::handleWifiConnectStatus` (`0x160590`). It looks up the device by RFCOMM path, marks Wi-Fi connection failure on false, and notifies the main callback/event channel on status. This callback is **not** `startTcpConnection`.
- `DeviceManagerCallback::handleWifiStartRequest` (`0x1613f0`) updates connection info and sends a Wi-Fi start response/request through `DeviceManager`; it does not call the TCP listener in this body. `handleWifiConnectRequest` (`0x161900`) processes status codes such as NO_COMPATIBLE_VERSION / WIFI_DISABLED / WIFI_NOT_YET_STARTED and sends the corresponding Wi-Fi start request/response.
- `VideoSinkCallbacksBase::sourceVideoConfigCallback` (`0x133f50`) selects a supported resolution, updates scaled dimensions, sends a marshal event (message type `0x0b`) to its callback, and calls the external media framework's `setMediaProperty`. This confirms part of the native video sink control path, but not its network source.

The open trace remains: who calls `DeviceManager::startTcpConnection` (vtable/data reference at `0x39e200`), what accepted socket callback targets actually do, and whether a TCP payload is delivered to `VideoSinkCallbacksBase`.


## Addendum — TCP startup caller and accept callbacks (2026-12-06)

- The dynamic import check is reconciled: running `nm -D --undefined-only -C work/rootfs/app/bin/AppProjection` explicitly (not the truncated ordinary `nm -D` display) confirms imports of `CAndroidAutoInterface::init(unsigned int)` and `CAndroidAutoInterface::CAndroidAutoInterface(bool)`; it has no Wi-Fi projection setter import. This makes interposition of the imported methods symbol-level plausible only.
- Incoming call references to `DeviceManager::startTcpConnection` thunk `0x11ff10` are from `DeviceManager::sendStartWifiRequest` (`0x15fe50`) and `DeviceManager::sendStartWifiResponse` (`0x15fc80`). The request path starts the TCP listener first, then calls `RfcommManager::sendStartRequestMessage` on the RFCOMM socket path. It updates device connection info after these calls.
- `TcpServer::run`'s normal accept callback slot `+0x40` maps to `DeviceManagerCallback::handleDeviceStatusChange(bool, DeviceInfo const&)` at `0x162aa0`: that handler adds/updates the connected device, sets the acquired device type, and emits the status event. User-switch slot `+0x58` maps to `DeviceManagerCallback::handleUserSwitch` at `0x15ca60`. TCP status/error callbacks map to `handleTcpConnectionStatus` (`0x15bf50`) and `handleTcpConnectionError` (`0x160ea0`). These bodies update state or emit callbacks; they do not consume frame bytes.
- `TcpServer::findClientSocket(SocketState)` (`0x141920`) has no resolved in-image call site in the Ghidra references examined. No other `work/rootfs/app/lib/*.so` imported this method in the host-side dynamic-symbol scan; AppProjection has no such import either. This is bounded static evidence, not proof against dlsym or indirect runtime use.

**Result:** the OEM code demonstrably starts a parameterized IPv4 listener before its RFCOMM start message and tracks accepted clients, but this pass found no reader/consumer connecting those accepted sockets to the video sink. The media sink queue callback remains a separate observed subsystem. The stream-to-renderer handoff is still the gating unknown.


## Addendum — AppProjection startup call site (2026-12-06)

Ghidra 12.2 was opened on the matching `AppProjection` binary (SHA-256 `8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3`). `CAAPCtrlBase::initProjection()` at `0x18cf20` is the call site for imported `CAndroidAutoInterface::init(unsigned int)` (PLT thunk `0x116ef0`, import `EXTERNAL:0x11a`). The surrounding flow sets system info, performs other setup/callback registration, and then calls init with a value derived from its `SystemInfo`; success sets its initialized flag. In this observed call site there is no call to a Wi-Fi projection callback setter.

This confirms a specific, existing init call where a marker-gated preload could attempt registration before the original init, but does **not** make the private-offset hook runtime-safe; version/build-ID checks and target-runtime validation are still required.


## Addendum — Wi-Fi credentials and network start ordering (2026-12-06)

- `WifiProjectionCallbacks::onWifiCredentialsRequest(CarWifiCredentialsStruct*)` at `0x127510` is the concrete callback behind the registered Wi-Fi credentials service. It writes security type from the main object at offset `+0x58` and supported-channel vector from `+0x60` into the credentials response structure; the decompiler's two string assignments are not sufficient to name/identify all string source fields.
- `DeviceManagerCallback::handleWifiConnectionInfo(WifiInfo const&)` at `0x15ee60` forwards the received info to `DeviceManager::setWifiConnectionInfo`, which stores it through `RfcommManager::setWifiConnectionInfo`. The producer of this callback and its runtime reachability remain unresolved.
- Exact assembly around `DeviceManager::startTcpConnection` shows `TcpServer::start` receives the output WifiInfo string at stack offset `+0x28` and integer at `+0x48`; the corresponding `RfcommManager::getWifiConnectionInfo` copy offsets are second string at `+0x28` and second integer at `+0x48`. This identifies the consumed struct offsets, not their semantic field names or values.
- `DeviceManager::sendStartWifiRequest` (`0x15fe50`) checks the stored Wi-Fi fields, starts TcpServer via `startTcpConnection`, then sends `RfcommManager::sendStartRequestMessage` over the RFCOMM socket path. This proves listener-start ordering before the RFCOMM start message; it does not prove which protocol the TCP peer sends.

**Remaining gating evidence:** identify who supplies `handleWifiConnectionInfo`, recover WifiInfo member semantics/values, and show a consumer for accepted TCP payload bytes that reaches the video sink.


## Read-only vehicle runtime snapshot (2026-12-06)

With the user's permission, an SSH read-only status check observed Linux `4.1.27-abl`; `AppProjection`, `wifi_daemon`, and `BluetoothHMI` were running. The listener table did **not** contain TCP port `5288` at the observation time. No phone-driven Wireless AA attempt was confirmed during this snapshot, so this is not evidence that the listener fails to start on a connection event. No vehicle files, processes, services, or configuration were changed.

A follow-up read-only established-socket count showed exactly one active TCP session—the SSH management connection—so there was no active phone TCP session to observe at that time. The listener snapshot is therefore a no-phone baseline only.


## Host-suite result (2026-12-06)

`make -C packages/aa check` passed, including the AA core suite, loopback TCP transport, OpenSSL TLS fake-peer tests, package/restore checks, and `aa_sessiond` fake-phone AAP/TLS startup. The dedicated native hook ABI/import check also passes (`python3 tools/aa/tests/test_native_wifi_hook.py`, 2 tests). These do not exercise a raw WPP/TLS 5288 listener, a live phone connection, or video frames from the vendor TCP accept path; they are not the full host end-to-end gate for plan step 5.

Plan gate: **step 4 remains in progress; step 5 is partial (host suites pass, raw WPP/video E2E missing); step 6 remains blocked pending step 4/5 evidence. No field build was staged.**


## Addendum — static TCP-to-video route now traced (2026-12-06)

The previously open static handoff is now traced across the two vendor libraries:

1. `DeviceManager::sendStartWifiRequest` (`liblinux-head-unit.so:0x15fe50`) and the successful branch of `sendStartWifiResponse` (`0x15fc80`) call `startTcpConnection` before/around the RFCOMM start message. The listener binds the WifiInfo endpoint fields passed as address and port (the second string/int copied into the temporary WifiInfo object: offsets `+0x28` and `+0x48`; semantic field labels and actual values remain unknown).
2. `TcpServer::run` (`0x1428f0`) accepts the peer socket. `DeviceManager::getDeviceInfo` (`0x15de50`) in wireless device type 1 asks `TcpServer::getDeviceInfo` (`0x143290`), which calls `findClientSocket(SocketState::...)` and returns the accepted fd.
3. In `CAndroidAutoMain::init` (`0x14eba0`), device type 1 + a valid client fd constructs `TcpTransport` via `FUN_001573f0` (`0x1573f0`) with the shared GalReceiver state, main callback, and accepted fd; it stores the transport and connects the device. `CAndroidAutoMain::run` (`0x145ff0`) starts GalReceiver and the transport.
4. `TcpTransport::readBytes` (`0x15b380`) reads the client socket. `TransportBase::init` (`0x136ed0`) starts a readahead thread; `ReadaheadThread::run` (`0x1361e0`) calls the transport's virtual `readBytes` and pipes bytes into `TransportBase::read`. The paired writeahead path similarly drains the write pipe into `TcpTransport::writeBytes`.
5. In `libreceiver-lib.so`, `GalReaderThread::run` (`0x1f7c40`) reads GAL transport frames via `Transport::readOrFail`, asks `GalReceiver::getAdditionalBytesToRead` for the payload length, then calls `GalReceiver::queueIncoming` (`0x1f6560`). That copies bytes into an IoBuffer and calls `ChannelManager::queueIncoming` (`0x1ea750`). ChannelManager decodes GAL framing/fragments, assembles messages, and dispatches through `MessageRouter::routeMessage` (`0x1d3200`) by channel to the registered service.
6. `CAndroidAutoMain::init` creates `LinuxVideoSinkBase`; `LinuxVideoSinkBase::init` (`liblinux-head-unit.so:0x133a70`) creates the external `MediaFrameworkInterface`, configures the sink, and registers its `VideoSink` ProtocolEndpoint with GalReceiver on the configured media codec path. `MediaSinkBase::routeMessage` (`libreceiver-lib.so:0x1d44b0`) dispatches video data messages to `VideoSink::handleDataAvailable` (`0x1f19b0`); that invokes the registered Linux sink callback. `VideoSinkCallbacksBase::dataAvailableCallback` (`liblinux-head-unit.so:0x1308f0`) forwards each frame to `MediaFrameworkInterface::queueMediaFrame` and acknowledges it. Playback start goes through `VideoSinkCallbacksBase::playbackStartCallback` (`0x130980`) to external `MediaFrameworkInterface::startPlay`.

**Conclusion:** a static native GAL/TCP transport-to-VideoSink-to-media-frame route is present. This changes the earlier “no handoff found” conclusion. It does **not** prove the phone can reach it in this build/runtime, that the listener uses port 5288, or that its bytes are raw WPP/TLS; the reader expects GAL framing, while the discovered owner report describes raw TLS/TCP 5288. The callback/import gate and WifiInfo producer/fields still need validation. The read-only car snapshot had no active phone TCP session and no 5288 listener, so it neither validates nor disproves the connection-triggered route.


## Addendum — TCP → GAL → VideoSink pipeline established (2026-12-06)

This supersedes the earlier “stream-to-renderer handoff not established” conclusion for the **static code path**. The previously missing middle is visible across `liblinux-head-unit.so` and `libreceiver-lib.so`:

1. In wireless device type 1, `CAndroidAutoMain::init` (`liblinux-head-unit.so:0x14eba0`) calls `DeviceManager::getDeviceInfo` (`0x15de50`). That calls `TcpServer::getDeviceInfo` (`0x143290`), which retrieves an accepted client fd using `findClientSocket` and returns it. Main constructs `TcpTransport` via `FUN_001573f0` (`0x1573f0`) using the shared receiver state, main callback, and that accepted fd, and stores it as the transport.
2. `CAndroidAutoMain::run` (`0x145ff0`) starts both `GalReceiver` and `Transport`. In liblinux, `TransportBase::init` (`0x136ed0`) starts the readahead/writeahead threads. `ReadaheadThread::run` (`0x1361e0`) obtains bytes by virtual dispatch to `TcpTransport::readBytes` (`0x15b380`), which performs `read(accepted_fd, ...)`, then pipes those bytes into `TransportBase::read`. The paired write path feeds outgoing bytes back through `TcpTransport::writeBytes`.
3. In libreceiver, `Transport::start` (`0x1f7900`) starts `GalReaderThread::run` (`0x1f7c40`) and `GalWriterThread`. The reader uses `Transport::readOrFail` (`0x1f7b90`) to read the GAL frame header and payload, asks `GalReceiver::getAdditionalBytesToRead` for payload length, then calls `GalReceiver::queueIncoming` (`0x1f6560`). That copies the frame into an IoBuffer and calls `ChannelManager::queueIncoming` (`0x1ea750`).
4. ChannelManager decodes GAL framing and fragments, assembles complete messages, and routes by channel through `MessageRouter::routeMessage` (`0x1d3200`). CAndroidAutoMain constructs/registers the `LinuxVideoSinkBase`/VideoSink during init. `LinuxVideoSinkBase::init` (liblinux `0x133a70`) creates the external `MediaFrameworkInterface` and registers the VideoSink ProtocolEndpoint with GalReceiver when codec type is 3; `VideoSink::addDiscoveryInfo` (libreceiver `0x1f1ad0`) advertises supported media configurations.
5. For incoming video service messages, `MediaSinkBase::routeMessage` (libreceiver `0x1d44b0`) dispatches the data message to `VideoSink::handleDataAvailable` (`0x1f19b0`). That invokes the sink callback; `VideoSinkCallbacksBase::dataAvailableCallback` (liblinux `0x1308f0`) calls external `MediaFrameworkInterface::queueMediaFrame` and acknowledges the frame. Playback start reaches external `MediaFrameworkInterface::startPlay` through `VideoSinkCallbacksBase::playbackStartCallback` (`0x130980`).

**What is and is not proven:** static code establishes an accepted TCP client fd → GAL-framed transport → ChannelManager/MessageRouter → registered VideoSink → vendor media frame queue path. It does **not** prove the path is reached by the user's current phone/firmware at runtime, identify the actual WifiInfo address/port values, or establish that this wire format is the external owner's raw WPP/TLS 5288 exchange. The native reader expects GAL framing, while the separate repo raw-WPP/TLS path remains unintegrated. The read-only car snapshot had no active phone TCP session and no 5288 listener; it is only a no-phone baseline.


## Hook offset correction and guard test (2026-12-06)

The experiment hook originally used Ghidra-rebased addresses. ELF inspection shows the library is ET_DYN with its first PT_LOAD at virtual address 0; Ghidra maps it at `0x100000`. Therefore the runtime call offsets are the ELF VMAs `CWifiProjectionServiceInterface::CWifiProjectionServiceInterface = 0x6c280` and `CAndroidAutoInterface::setInstanceIWifiProjectionServiceCB = 0x69c10`, not Ghidra's `0x16c280/0x169c10`. The hook source now uses the ELF VMAs, and `tools/aa/tests/test_native_wifi_hook.py` asserts those addresses against `nm -D`. The hook remains experimental and undeployed; these checks confirm symbol/ABI build facts, not runtime safety.


## Addendum — end-to-end static dataflow (2026-12-06)

The full **static** dataflow from the accepted wireless TCP fd to the vendor video sink is now established across both libraries (this supersedes earlier uncertainty about the static handoff):

- In `CAndroidAutoMain::init` (`liblinux-head-unit.so:0x14eba0`), wireless device type 1 calls `DeviceManager::getDeviceInfo` (`0x15de50`). That calls `TcpServer::getDeviceInfo` (`0x143290`), which retrieves an accepted client fd from `findClientSocket`. Main passes that fd, its shared receiver state, and itself into `FUN_001573f0` (the `TcpTransport` constructor path), stores the transport, and connects the device.
- `CAndroidAutoMain::run` (`0x145ff0`) starts `GalReceiver` and the transport. `TransportBase::init` (`0x136ed0`) creates readahead/writeahead pipes and starts both transport threads. `ReadaheadThread::run` (`0x1361e0`) calls the TcpTransport virtual `readBytes` (`0x15b380`) on the accepted socket and pipes bytes into the GAL transport reader; the writer path similarly forwards bytes back to the socket.
- In `libreceiver-lib.so`, `Transport::start` (`0x1f7900`) starts `GalReaderThread::run` (`0x1f7c40`) and `GalWriterThread`. The reader uses `Transport::readOrFail` (`0x1f7b90`), parses GAL framing via `GalReceiver::getAdditionalBytesToRead`, then queues data with `GalReceiver::queueIncoming` (`0x1f6560`). That feeds `ChannelManager::queueIncoming` (`0x1ea750`), which decodes/fragments, assembles messages, and dispatches through `MessageRouter::routeMessage` (`0x1d3200`) to the channel service.
- Main constructs `LinuxVideoSinkBase`; its `init` (liblinux `0x133a70`) creates `MediaFrameworkInterface` and registers its VideoSink ProtocolEndpoint with GalReceiver when codec type is 3. VideoSink discovery is advertised via `VideoSink::addDiscoveryInfo` (libreceiver `0x1f1ad0`).
- `MediaSinkBase::routeMessage` (libreceiver `0x1d44b0`) dispatches video data to `VideoSink::handleDataAvailable` (`0x1f19b0`). That invokes the Linux sink callback; `VideoSinkCallbacksBase::dataAvailableCallback` (liblinux `0x1308f0`) queues the frame using external `MediaFrameworkInterface::queueMediaFrame` and acknowledges it. Playback start reaches `MediaFrameworkInterface::startPlay` through `playbackStartCallback` (`0x130980`).

**Boundary of the result:** the vendor's static GAL/TCP-to-video-sink path exists. We have not proved runtime reachability with this AppProjection build, recovered the producer/semantic labels for every WifiInfo field (especially the listener endpoint at offsets +0x28/+0x48), or connected this GAL framing to the separately observed raw WPP/TLS 5288 exchange. The car SSH sample had no active phone TCP session and no 5288 listener. The callback hook's ABI remains experimental and must not be field-enabled until its callback-object contract and an actual phone session are verified.


## Current plan gate (2026-12-06)

Latest host verification: `make -C packages/aa check` passes (including the suite's loopback TCP test, TLS fake-peer tests, AAP session fake-phone test, and 14 package tests); `python3 tools/aa/tests/test_native_wifi_hook.py` passes 2 checks, including the corrected ELF-VMA offsets and dynamic symbol contract. This validates existing host components and the hook's ABI surface; it is not a native phone/video end-to-end run.

- **Plan 4 — native video integration:** static TCP → GAL → VideoSink path is mapped. Still gated on a proven `IWifiProjectionServiceCB` implementation and WifiInfo producer; hook has `CALLBACK_ABI_CONFIRMED=0`.
- **Plan 5 — host end-to-end:** package/loopback/fake-phone tests pass, but there is no test that drives the vendor GAL transport through its video sink. That E2E is still pending.
- **Plan 6 — safe field build:** blocked until plans 4–5 pass; no payload has been staged or installed.

**First-car-test readiness:** an opt-in, read-only SSH observation can follow only after a validated build and a phone-driven attempt. The last SSH snapshot was idle (no phone TCP session, no 5288 listener).


## Hook safety gate (2026-12-06)

The experiment hook now has `CALLBACK_ABI_CONFIRMED=0`; it remains a pass-through and will not construct/register an `IWifiProjectionServiceCB` object. Reason: `CWifiProjectionServiceInterface`'s constructor only stores a `CAndroidAutoMain*` in its first word and its class has no observed vtable/typeinfo; therefore it is not proven to implement the setter's `IWifiProjectionServiceCB*` contract. The AppProjection imports no Wi-Fi setter and no in-tree implementation of that callback interface was found. Do not remove this gate or field-enable the hook until the callback object's exact layout/call contract is established.


## Remaining activation blocker (2026-12-06)

Although the static TCP/GAL/video path is present, the shipped AppProjection imports callback setters for Android Auto, phone status, notification, and media playback—but not `CAndroidAutoInterface::setInstanceIWifiProjectionServiceCB`. No other application/library in the scanned target app subtree imports that setter or `CWifiProjectionServiceInterface`. The wrapper constructor `CWifiProjectionServiceInterface(CAndroidAutoInterface*)` only stores the main-object pointer; no vtable/typeinfo for that wrapper was observed. Therefore it is not proven to be a valid `IWifiProjectionServiceCB` object.

The experiment hook now compiles with `CALLBACK_ABI_CONFIRMED=0`; it only interposes/passes through the imported init symbol and cannot register the speculative wrapper. This intentional gate prevents a field test from enabling the Wi-Fi endpoint with a potentially invalid callback pointer. Remaining REA requirement: recover the concrete callback ABI/provider and identify how valid WifiInfo (including the endpoint address/port) reaches `DeviceManagerCallback::handleWifiConnectionInfo`.


### Callback-contract trace (2026-12-06)

Additional Ghidra tracing separates two similarly named roles and confirms why the wrapper is not a substitute callback:

- CAndroidAutoMain::setInstanceIWifiProjectionServiceCB (0x1468b0) stores the supplied pointer at *(this + 0x800a8) + 0x70, then calls DeviceManager::setWifiService(pointer != NULL). That method only writes the boolean at DeviceManager + 0x79. This is a registration/gate operation; it does not itself provide the WifiInfo endpoint.
- CWifiProjectionServiceInterface::setWifiConnectionInfo (0x16c2f0) is an ordinary wrapper method. It forwards (socket-path string, WifiInfo const&) to CAndroidAutoMain::setWifiConnectionInfo (0x1472b0). That method forwards the WifiInfo to DeviceManager::setWifiConnectionInfo and asks DeviceManager to start the Bluetooth connection using the socket path. It is an inbound producer-side API, not an implementation of IWifiProjectionServiceCB demonstrated by this binary.
- DeviceManagerCallback::handleWifiConnectionInfo (0x15ee60) simply forwards WifiInfo to DeviceManager::setWifiConnectionInfo; the observed reference at 0x39d0b8 is a vtable entry for that method, not evidence that CWifiProjectionServiceInterface implements it.

This closes the ambiguity between the similarly named classes, but does not recover the callback concrete implementer or any WifiInfo producer. Do not construct or register the wrapper as the callback. Plan 4 remains in progress and fail-closed; implementation is blocked on a proven callback/provider or a separate verified activation API.


### Follow-up: endpoint credentials path vs callback gate (2026-12-06)

A second read-only Ghidra pass clarifies the local credentials path without resolving the external callback blocker:

- `CAndroidAutoInterface::setInstanceIWifiProjectionServiceCB` (`0x169c10`) forwards to `CAndroidAutoMain::setInstanceIWifiProjectionServiceCB` (`0x1468b0`). Procedure search finds only these setter/thunk entries for `IWifiProjectionServiceCB`; no vtable slots, concrete provider, or callback invocation sites were recovered. AppProjection does not import the setter.
- Separately, `CAndroidAutoMain::initOptionalServices` (`0x14b1b0`) for controller type 1 calls `DeviceManager::getWifiInfo` (`0x15eec0`), copies its results into `CarWifiCredentials`, then initializes `LinuxWifiProjectionEndpoint` (`0x1272c0`). Its `WifiProjectionCallbacks::onWifiCredentialsRequest` (`0x127510`) copies credentials/security/vector fields into the request. This is the endpoint credentials callback, not the setter interface `IWifiProjectionServiceCB`. The source/runtime population of `getWifiInfo` fields is still unknown.
- The other direction, `CAndroidAutoMain::setWifiConnectionInfo` (`0x1472b0`), forwards WifiInfo to DeviceManager and a socket path to `DeviceManager::startBluetoothConnection`; DeviceManager forwards WifiInfo to `RfcommManager::setWifiConnectionInfo` (body `0x129250`). The upstream caller of this setter remains unresolved.
- The wrapper `CWifiProjectionServiceInterface` has a null first word replaced by the main pointer in its constructor, not a vptr; its `setWifiConnectionInfo` and `sendCloseBluetoothConnection` methods are command wrappers. This still does not establish a valid `IWifiProjectionServiceCB` object.

**Result:** the local Wi-Fi endpoint credential consumption path is mapped more completely, but it does not bridge the missing callback ABI/provider or upstream WifiInfo producer. Plan 4 remains fail-closed; do not enable the hook or stage a field build from this evidence alone.


## External operational reference: IONIQ 6 wireless CarPlay (2026-12-04 README)

Source checked: https://github.com/LocalPaperAI/ioniq6-carplay README. It reports boot-time wireless CarPlay on the Gen5W 260128 family using BT iAP2 SPP bootstrap, patched vbtd FIFO tap, an AP handoff, and the OEM AppProjection AirPlay receiver at RTSP port 7000. The repository marks media audio as working and phone calls partial; cluster/HUD Apple Maps guidance is reported working, while Waze/Google TBT and several other items remain open. These are upstream project claims, not independently reproduced here.

Potentially reusable for WAA only at the operational level: AP setup/staging, boot/autostart/rollback, preflight/hash gates, recovery discipline, and the general SPP tap mechanics. Do not equate its iAP2 0x5703/0x4301 messages, AirPlay RTSP, or AAC/GStreamer path with Android Auto WPP/TLS/AAP or the vendor GAL VideoSink path. This reference does not prove a local AA listener on 5288, the native callback ABI, or an AA video route.


## Rootfs-wide dynamic-symbol search (2026-12-06)

To look beyond the previously scanned AppProjection subtree, scanned 2,458 ELF files under `work/rootfs` and the extracted firmware rootfs with `nm -D -C`; zero scan errors. The only `IWifiProjectionServiceCB` matches are the two setter functions in `liblinux-head-unit.so`. The only related polymorphic Wi-Fi callback found is a different API: `IWifiProjectionCallbacks` / `WifiProjectionCallbacks` with exported typeinfo/vtable and `onWifiCredentialsRequest(CarWifiCredentialsStruct*)`, registered through `WifiProjectionEndpoint::registerCallbacks` in `libreceiver-lib.so`. This confirms the local credentials callback is not the missing service callback; no dynamic-symbol provider for `IWifiProjectionServiceCB` was found in the scanned ELF set. This scan does not rule out hidden/local symbols, runtime-generated objects, or an external process outside these rootfs trees.


### Full symbol-table pass (2026-12-06)

Repeated the rootfs search using `nm -a -C` (not only dynamic symbols) across the same 2,458 ELF files; there were no scan errors and no symbol-table matches for `IWifiProjectionServiceCB`, `CWifiProjectionServiceInterface`, the setter, or `handleWifiConnectionInfo`. This makes a hidden/local-symbol provider in the recovered ELF set less likely, but does not detect stripped objects, runtime-generated implementations, or another filesystem/process image. No ABI details were inferred from absence.


## Passive setter observer (2026-12-06)

Added `tools/aa/native_wifi_callback_observer.c` as a diagnostic-only LD_PRELOAD interposer for the two callback setters and two WifiInfo setters. It logs only when `/proc/self/exe` ends in `/AppProjection`, writes pointer/caller metadata to `/rw_data/aa-native-wifi-callback-observer.log` with mode 0600 and `O_NOFOLLOW`, then forwards calls unchanged. It never records the socket-path/WifiInfo contents or constructs/registers a callback.

Build with `make -C tools/aa target-native-wifi-observer`; output is `work/aa-native-wifi-callback-observer.so`, linked against extracted HU glibc 2.25. It needs GLIBC up to 2.15 (for `process_vm_readv`) and has no RPATH/RUNPATH. `make -C tools/aa check` tests AppProjection-only logging, private-file output, no credential leakage, and unchanged pass-through.

**Limit:** this only observes calls that resolve through dynamic symbol lookup while the observer is preloaded; AppProjection does not import the setter and the recovered static scan found no provider, so a quiet log proves nothing about indirect/non-preemptible calls. The observer is not callback integration or E2E validation. Do not use global `/etc/ld.so.preload`; use only a reviewed, AppProjection-scoped diagnostic launch.


The observer also uses `process_vm_readv(getpid(), ...)` to attempt a guarded read of the callback object first machine word and reports it as `word0`; failure is reported as `readable=0` without dereferencing in-process or changing the object. This can reveal a candidate vptr, but a word value alone does not establish a C++ vtable contract. Host tests and the vendor-kernel VM test verify the guarded read and file logging on fake objects; target-glibc build passes.


### WifiInfo producer-call observer (2026-12-06)

Extended the passive observer to interpose the two known `setWifiConnectionInfo(path, WifiInfo const&)` entry points (`CAndroidAutoMain` and `CWifiProjectionServiceInterface`). These wrappers log only `self`, reference argument addresses, and caller address; they do not read/log path or WifiInfo contents, avoiding credential disclosure. Fake-provider tests verify all four wrappers forward arguments unchanged and include a sentinel SSID/PSK string to assert the log never contains payload contents. This may identify a dynamic runtime call path if one occurs, but it does not observe direct non-preemptible internal calls and does not establish WifiInfo field layout. The observer remains diagnostic-only and is staged separately from `/combo`, with no autostart.


The caller PC is captured in each interposed entry point and passed to the logger (rather than taking the helper function return address), so runtime logs can be mapped to the calling ELF/code location. The host pass-through test asserts a caller address is emitted for all four symbols.


### Embedded-name/dlsym string pass (2026-12-06)

Scanned the raw bytes of all 2,458 ELF files in both extracted rootfs trees for the callback interface name, exact Itanium-mangled setter names, wrapper class name, and `setWifiConnectionInfo`. Every hit was confined to `liblinux-head-unit.so`; no other ELF contains the names as strings. This also found no obvious string-based `dlsym` consumer/provider outside the defining library. It cannot rule out hashed/generated symbol lookup, symbol names assembled at runtime, or a call from a file/process outside the scanned trees.


## Isolated VM smoke and USB diagnostic staging (2026-12-06)

Booted a disposable GPT/ext4 image from the local decrypted rootfs tree in `tools/vm/launch.py` (vendor 4.1.27 kernel, research `/init`, QEMU/KVM). Run `tools/vm/runs/1796588678784871061`: `verdict=PASS`, `rc=0`, `guest_rc=0`; serial records the observer calls for both callback setters and both WifiInfo setter wrappers, all arguments passed through, then the guest shell completed. A sentinel SSID/PSK was not emitted. This is a preload/OS-startup smoke with fake provider code, not AppProjection, real phone, or vehicle evidence.

The passive observer was staged separately at USB root `/aa-observer-diagnostic-vm-tested/` on the `RIGIMG` volume; no `/combo`, `MODE`, autostart, or install files were changed. SHA-256 `6138a40af5ad63c1bded28416fad3e408a3ea44ddf1624b5d8ce5d009c44a4df` (current observer); the USB also carries `native_wifi_observer_launch.sh` with SHA-256 `81a55f5035e724c057e959fbeafe52be7eb94816bc8cc8ce603462aecd4c3ea1`. Its README explicitly says VM-only and not to enable global preload or load on the vehicle until controlled review.


### AppProjection preload smoke in VM (2026-12-06)

A second disposable QEMU run started the actual `/app/bin/AppProjection` with the observer preloaded and `QT_QPA_PLATFORM=offscreen`. It remained alive for 10 seconds, then the harness sent SIGTERM (process rc 143); the guest command completed with rc 0 and VM verdict PASS (`tools/vm/runs/1796589013235403312`). No observer setter/WifiInfo lines appeared during this idle startup. This only shows that the process can start and stay alive briefly under the research VM; there is no vendor systemd/esinit, display stack, phone, radio, or active Wi-Fi session, so it does not prove callback activity or full system stability.


### Current observer: file log + AppProjection-only VM pass (2026-12-06)

The observer filters setter/WifiInfo records to the `/AppProjection` executable path and writes to `/rw_data/aa-native-wifi-callback-observer.log` (0600, append, no symlink following); on open failure it falls back to stderr. The one-shot launcher also sets `AA_WIFI_OBSERVER_TRACE_LOADS=1`, which logs process executable paths at preload time to show whether the DSO reaches AppProjection. No WifiInfo/string contents are logged. Target `make check` passed and the HU glibc 2.25 build uses at most GLIBC_2.15.

VM run `tools/vm/runs/1796590841477261000` used the vendor 4.1 kernel and disposable research rootfs. A fake executable named `AppProjection` exercised all four wrappers: private log file had 4 records, arguments passed through, no sentinel SSID/PSK text appeared, and guest PASS. The actual `/app/bin/AppProjection` then ran with the observer for 8 seconds, remained alive until test SIGTERM, and produced no callback/WifiInfo records during idle startup. This is not a real phone session or vehicle stability proof.


### Manual guarded launch + live-log support (2026-12-06)

Added `tools/aa/native_wifi_observer_launch.sh` for an explicitly invoked one-shot session. It refuses rootfs/AppProjection/liblinux/observer hash mismatches, refuses to run while `ApplicationLauncher.service` or AppLauncher/AppProjection processes are active, requires a mounted writable `/rw_data`, copies the observer to a fresh temp inode then atomically renames it, and launches `AppLauncher 3` with the original `AppLauncher.sh` environment plus `LD_PRELOAD=/usr/lib/libEGL.so.1:<observer>`. It does not patch AppLauncher.sh, edit `/etc/ld.so.preload`, or change `MODE`/autostart. The owner must start `ApplicationLauncher.service` after the one-shot AppLauncher returns.

The launch sets `AA_WIFI_OBSERVER_TRACE_LOADS=1`: the private log can show which child executable loaded the DSO; setter/WifiInfo records are still restricted to AppProjection and contain only addresses/caller PCs/guarded word0, never Wi-Fi string contents. The fake-rootfs launcher test verifies hash guards, inactive-service requirement, environment, file copy, and refusal on an AppProjection mismatch.

Current QEMU smoke: run `1796592472598551679` recorded the fake AppProjection loaded marker and four pass-through records; the actual AppProjection remained alive in the research VM. A separate `/proc/<pid>/maps` check (`1796592509023836808`) confirmed the observer DSO was mapped into actual AppProjection, with no setter/WifiInfo records during idle. This still does not exercise the vendor ApplicationLauncher/systemd service, phone pairing, radio, or vehicle.

**Live monitoring:** the observer log is `/rw_data/aa-native-wifi-callback-observer.log`. I can inspect it during the session only if an authorized live SSH route is available; none is configured in this workspace. Do not send passwords in chat. Provide the owner-approved host/user/port/access route, or retrieve the pointer-only log after the parked-car test.


### First parked-car observer attempt (2026-12-07)

With owner authorization, `ApplicationLauncher.service` was stopped and the manual one-shot launcher was run over SSH. The standalone `AppLauncher 3` process started, but the owner reported a black display and the phone could not see the HU; no AppProjection process or callback/WifiInfo observer events appeared in the live log. The manual process was stopped, `ApplicationLauncher.service` was started again (reported active), the SSH control session and local monitor were closed, and no global preload or persistent launcher-file change was made. Do not repeat this manual-launch method; first confirm the display recovered, then instrument the normal systemd/AppLauncher service path with a reversible change and VM-test that exact path.


## External on-car WAA evidence: `Fidel10/ioniq5-gen5w-car-tweaks@45a7a89` (2026-12-05)

Fetched commit `45a7a891cbf5e52750ac474f36404b1699fc370`: it adds a 93-line findings document only; it is not an implementation/cookbook. Its owner reports a same-firmware-family Gen5W car test: vendor D-Bus `ListenSPP` publishes the Android Auto UUID and chooses RFCOMM channel 3 (channel 8 received DM); the `vbtd` SPP tap needs `UIPC_Ioctl(RX_READY=8)`; WPP IDs 7/2/6 are observed and the declared length excludes the message ID. Sending `WifiInfoResponse` made the phone join the AP and attempt the HU AP address on port 5288, where no listener existed. The report traces native `setWifiConnectionInfo` → RfcommManager → `startTcpConnection` → TLS `TcpServer`, gated by `mWifiService` and WifiInfo. These are external owner-reported observations, not independently reproduced on this IONIQ 5.

**Local impact:** our `aa_sdp` and `aa_rfcomm_server` code is a standalone codec/server model; `aa_rfcomm_server_reset` has only test callers, and tests use channel 8. The local package does not currently wire this into vendor `vbtd`/`ListenSPP`. Thus the commit is highly relevant and invalidates treating channel 8 as an on-car assumption, but it does not provide the missing IWifiProjectionServiceCB provider/calling contract, prove the WifiInfo upstream source, or complete the native video path. Do not patch the vendor SDP channel to 3 or register a duplicate service without a deliberate transport design; next investigation should follow the vendor-owned ListenSPP/tap route and separately resolve the 5288 listener/activation gate.


### Local WPP framing follow-on (2026-12-07)

The standalone AA core now has a synthetic regression for the externally reported sequence: body-only WPP length, StartResponse id 7/status field 3, empty InfoRequest id 2, local InfoResponse id 3, and ConnectStatus id 6. Added `aa_wpp_stream` to reassemble partial/coalesced WPP packets with an explicit length convention; malformed and oversized frames are rejected. `make -C packages/aa check` passes.

**Boundary:** this is protocol-core/host-test work only. The new stream module has no FIFO/D-Bus/BSA I/O, does not call vendor ListenSPP, and does not issue UIPC_RX_READY=8. It does not implement a phone tap or 5288 server integration. The standalone RFCOMM/SDP modules remain uncalled by production code; channel 3 is not hardcoded into them.


### Host-only direct WPP/TLS probe (2026-12-07)

Added the opt-in `aa_wpp_tls_probe` daemon. It reads body-only WPP frames from caller-supplied RX/TX FIFOs, drives the existing `aa_btboot` state machine, binds a loopback TCP listener by default, then accepts the phone TCP connection and performs direct WPP TLS with `aa_wpp_tls_socket` (HU TLS client; phone TLS server). It logs message IDs, handshake result and plaintext byte counts only; AP credentials and TLS material come from explicit local files and are never logged. The probe is host-only, excluded from `all`, target installers and compose.

`test_wpp_tls_probe.py` drives a synthetic owner-reported WPP sequence through named FIFOs, verifies the advertised endpoint, performs mutual-TLS with ephemeral certificates, sends an opaque test payload, and confirms only its length is reported. `make -C packages/aa check` passes. This tests the raw WPP/TLS transport seam, not `aa_sessiond` (AAP TLS in AAP control messages), not vendor `ListenSPP`, not UIPC_RX_READY, and not the native GAL/VideoSink path.

**Remaining gates:** a real vendor tap must provide the FIFO data and its RX-ready behavior; a vehicle TLS test needs the owner-authorized HU cert/key and a parked-car run; native video still needs the callback/provider and payload-to-GAL/VideoSink integration. No files were staged or installed on the car by this probe.


### LIVI comparison: keep the transport layers separate

Reviewed upstream f-io/LIVI at main commit 2e17ec130f024ec20a5a8a12ff56324b20751f93 (no source copied). Relevant files: [wpp.rs](https://github.com/f-io/LIVI/blob/2e17ec130f024ec20a5a8a12ff56324b20751f93/native/crates/livi-aa/src/wpp.rs), [session.rs](https://github.com/f-io/LIVI/blob/2e17ec130f024ec20a5a8a12ff56324b20751f93/native/crates/livi-aa/src/session.rs), [frame.rs](https://github.com/f-io/LIVI/blob/2e17ec130f024ec20a5a8a12ff56324b20751f93/native/crates/livi-aa/src/frame.rs), and [consts.rs](https://github.com/f-io/LIVI/blob/2e17ec130f024ec20a5a8a12ff56324b20751f93/native/crates/livi-aa-proto/src/consts.rs).

- LIVI's WPP module handles Bluetooth-side wireless setup, including the start request that advertises a TCP endpoint; its current default AA TCP port is 5277.
- The subsequent TCP connection is AAP/GAL, not a raw TLS socket: LIVI sends a plaintext control-channel version request; the TLS handshake is exchanged in plaintext ENCAPSULATED_SSL control messages. Once established, TLS records are carried inside encrypted AA/GAL frames and routed by channel. frame.rs splits multiple TLS records into FIRST/continuation/LAST frames.
- This is distinct from the host-only aa_wpp_tls_probe, which tests the separately reported raw WPP TLS/TCP seam. Do not combine the two by assuming that a raw TLS handshake on the WPP endpoint is followed by GAL frames. The existing aa_sessiond AAP/TLS path is the closer local analogue to LIVI; neither host test proves compatibility with the car's runtime route.
- Applicability: LIVI is a substantial working reference for wireless setup, AAP negotiation, TLS, framing and media handling, but not a drop-in Hyundai binary or proof that the car's listener uses port 5277. Our static HU trace establishes a GAL/TCP-to-VideoSink path; runtime protocol/endpoint compatibility remains unverified. The upstream project is Rust/Slint with GStreamer and its own platform stack. Its GPL-3.0-or-later license and NOTICE attribution condition matter before any code reuse; this review only records behavior and copies no source.
