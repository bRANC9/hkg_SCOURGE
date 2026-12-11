# Request for sanitized AA/WPP integration facts

Purpose: ask the maintainer of [Fidel10/ioniq5-gen5w-car-tweaks](https://github.com/Fidel10/ioniq5-gen5w-car-tweaks) for the smallest factual details that would let us reproduce the reported Android Auto bootstrap on our own IONIQ 5. This is a question sheet, not a request for code or vehicle data.

## Copyable message

Hi — thank you for documenting the IONIQ 6 Gen5W 260128 Android Auto findings in commit [45a7a891](https://github.com/Fidel10/ioniq5-gen5w-car-tweaks/commit/45a7a891cbf5e52750ac474f36404b1699fc370). We are investigating the related EU IONIQ 5 Gen5W 260128 path. Your on-car results are especially useful because our static analysis has found the vendor TCP/GAL/video path but not yet a safe activation/provider path.

We do **not** need OEM source, firmware binaries, raw dumps, credentials, or copied implementation code. A short answer in your own words, with sensitive values removed, is enough:

1. **Firmware/vehicle scope:** Was the tested unit the IONIQ 6 CE_E.EUR.S5W_L.001.001.260128 build? Which parts of the result did you verify on the car, and which are static/reverse-engineering conclusions?
2. **Vendor SPP registration:** Is ListenSPP on org.bluez.Adapter.Adapter.v2_0_lge1, object /lge1, interface org.bluez.Adapter.Adapter.v2_0 the complete supported way to advertise the AA UUID? What preconditions must be true, and is channel 3 consistently selected by the vendor?
3. **Tap/readiness order:** Could you describe, at a high level, when the vbtd RX/TX tap becomes usable and when UIPC_Ioctl(RX_READY=8) must be sent? We only need the ordering/cadence, not the patch or OEM code.
4. **WPP framing and sequence:** Please confirm the observed length convention (length excludes the message ID) and the message order/IDs around WifiStartResponse, WifiInfoRequest, WifiInfoResponse, and WifiConnectStatus. A sanitized table of IDs, direction, and body lengths is ideal; please omit SSID, PSK, BSSID, MAC, IP, and device identifiers.
5. **AP handoff:** Which WifiInfoResponse fields are required for the phone to join the AP, and what status value means success on the tested phone? Please give field names/encoding only, not real values.
6. **TCP/TLS gate:** After the phone joined the AP, did you observe a TCP SYN to the HU on port 5288? Did a TLS ClientHello arrive? How did you establish that no listener was bound, and was the failure repeatable?
7. **Native activation:** Did the car ever invoke CAndroidAutoMain::setWifiConnectionInfo(path, WifiInfo) or bind the vendor TcpServer? If yes, what public/vendor service event caused it? If no, is there a documented API or supported configuration that supplies the WifiInfo/provider without patching OEM binaries?
8. **Callback/support gate:** Do you know a supported way to make GetSupportWirelessAA() return true or provide IWifiProjectionServiceCB? A yes/no plus the public interface name is enough; please do not send proprietary headers or binaries.

If you have a small **independently authored** test recipe that you are comfortable sharing, please state its license explicitly. We will not copy code into our repository without compatible licensing and clear provenance.

Thanks. We will cite your public findings and keep our own implementation/reverse-engineering separate.

## Sharing and privacy guardrails

- Prefer a public issue or a concise sanitized reply. A private message is not a copyright exception.
- Do not send firmware, vendor libraries, private patches, raw DLT/pcap/UIPC dumps, pairing records, SSH credentials, SSIDs/PSKs, Bluetooth addresses, VINs, or identifiable vehicle logs.
- If a trace is needed, share only a hand-written summary or a newly captured, redacted snippet that you own and are permitted to share; include the firmware family and whether it is directly observed or inferred.
- Do not ask for or accept OEM source/decompilation output. We will independently implement from public protocol facts and our own lawful firmware analysis.

## Why these questions

The commit reports a vendor-owned ListenSPP path (channel 3 on that IONIQ 6), a successful WPP/AP handoff, and a phone attempt to the HU AP address on port 5288 without a listener. It does **not** include an implementation. Our local AA RFCOMM/SDP modules are currently testable standalone layers with no production caller, and our remaining gates are the real vehicle activation/provider and the 5288 TLS/video path. The exact IONIQ 5 versus IONIQ 6 firmware prefix/hardware scope must remain explicit when reusing the findings.
