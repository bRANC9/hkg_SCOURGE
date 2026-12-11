# Laptop-side Bluetooth / AA bootstrap probe

Needs BlueZ and the deprecated SDP/RFCOMM tools:

```sh
sudo pacman -S --needed bluez-deprecated-tools socat
sudo systemctl start bluetooth
```

The head unit must be discoverable/pairable (Settings > Bluetooth, or the WiFi
app's pairing action when it works).  Then:

```sh
tools/bt_aa_scan.sh
tools/bt_aa_scan.sh 28:0F:EB:02:21:8A
tools/aa_wpp_probe.py 28:0F:EB:02:21:8A
```

Expected SDP evidence: the AA UUID `4DE17A00-52CB-11E6-BDF4-0800200C9A66`
and RFCOMM channel 8.  The probe answers WifiStartResponse and requests
WifiInfoResponse; it prints the SSID/key/BSSID the head unit announces.

This is a **bootstrap** test, not a full Android Auto client.  A complete AA
phone role still needs the TLS/session/media/input implementation.
