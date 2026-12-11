SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
SPDX-License-Identifier: AGPL-3.0-only

SCOURGE — Android Auto Bluetooth bootstrap (dormant/trial)
=====================================================

By default this stick stage installs only the shim:

  /rw_data/aa/bt/libaa_bootstrap.so

It does NOT restart vbtd, does NOT arm the shim and does NOT touch WiFi or the
stock Bluetooth stack.  The stock stack keeps owning SDP and RFCOMM. The optional
`AA_INCLUDE_SESSIOND=1` build stages the static session daemon but does not start it.
To use the public AASDK identity privately, build with `AA_TLS_IDENTITY_DIR` pointing
to a local `headunit.crt`/`headunit.key` directory; those files are not in the repo
or default payload.

AASDK TLS identity and compatibility (private opt-in)
------------------------------------------------------
Run `sh packages/aa/scripts/fetch_aasdk_identity.sh` on the build host; it writes
verified `headunit.crt`/`headunit.key` files under `work/aa-aasdk-identity` and
refuses to overwrite that directory. Build the private USB payload with
`AA_INCLUDE_SESSIOND=1 AA_TLS_IDENTITY_DIR=work/aa-aasdk-identity sh packages/aa/scripts/build_payload.sh work/aa-aasdk-usb`.
Place an empty `aa_aasdk_compat` file at the stick root to explicitly enable the
reference AASDK client behavior. The installer records `/rw_data/aa/AASDK_COMPAT`;
restore removes it only if this install created it. This disables phone-server
certificate verification, so use only with the paired phone on the protected AA WLAN.
The JVC Kenwood identity is public but identifies the HU as JVC Kenwood; never
commit the private key.

TRIAL ARM (no SSH needed)
-------------------------
**Legacy warning (2026-12-06): do not use `aa_arm` for the next native-ListenSPP test.** It arms this package’s fixed RFCOMM channel-8 shim; the external owner’s field run used vendor `ListenSPP` (dynamic channel 3), and the channel-8 shim was rejected. Keep the existing marker untouched but exclude `aa` from `MODE` until a validated native 5288 path exists.

Put an empty `aa_arm` file at the stick root and run the stick again only for the legacy channel-8 experiment. The stage
backs up /etc/setup_bt_patchram.sh and patches it so the next boot starts vbtd
through the AA wrapper.  The wrapper falls back to the vendor vbtd and restores
the original boot script if vbtd does not stay alive; after two failed boots it
disarms automatically.

Add an empty `aa_reboot` file next to `aa_arm` to arm immediately: the AA stage
consumes the marker (`aa_reboot.done`), restarts vbtd through the wrapper, and
checks whether the shim survived.  On success there is no reboot (only a short
BT drop); on failure it leaves a request and the combo master reboots after
every stage and diagnostic.  Leaving the stick in cannot create a boot loop.

Add an empty `aa_select` file to patch the factory SystemPopup USB dialog into a
common **Wireless Projection** chooser: Android Auto and CarPlay buttons, plus
the `BT: … · AP: …` line.  The patch is backed up and reverted by restore.
Restore stops/removes the session daemon, removes the shim, helpers, popup patch and
boot-script patch, and preserves the external TLS identity.

Activation environment (manual, parked only):

  AA_BOOTSTRAP_RUN=1
  AA_BOOTSTRAP_ENDPOINT=/rw_data/wifi/aa_endpoint.conf
  AA_BOOTSTRAP_LOG=/rw_data/aa/aa_bootstrap.log
  LD_PRELOAD=/rw_data/aa/bt/libaa_bootstrap.so

The legacy shim requests the WiFi daemon `/ap/start?method=static&purpose=aa` route and waits for the endpoint. Its optional `aa_sessiond` is an AAP-framed host-tested runner, not a WPP raw-TLS 5288 endpoint. A separate raw-TLS socket primitive is host-tested but not deployed or session-integrated. The external owner’s field test used the vendor `ListenSPP` path and stopped at 5288; it does not validate this shim. Keep `aa` out of MODE for the next field test until the native gate or a real WPP transport is proven. The current probe is read-only: `sh /media/usb/aa_wireless_probe.sh /media/usb/aa_wireless.txt`.

Restore: copy run_stuff_restore.sh over run_stuff.sh on the stick and plug it in.
The restore removes the shim, the helpers and the ARMED/tries state, and restores
the backed-up /etc/setup_bt_patchram.sh; it leaves the running vbtd/WiFi alone.
