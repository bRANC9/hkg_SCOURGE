SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
SPDX-License-Identifier: AGPL-3.0-only

SCOURGE — Android Auto Bluetooth bootstrap (dormant/trial)
=====================================================

By default this stick stage installs only the shim:

  /rw_data/aa/bt/libaa_bootstrap.so

It does NOT restart vbtd, does NOT arm the shim and does NOT touch WiFi or the
stock Bluetooth stack.  The stock stack keeps owning SDP and RFCOMM.

TRIAL ARM (no SSH needed)
-------------------------
Put an empty `aa_arm` file at the stick root and run the stick again.  The stage
backs up /etc/setup_bt_patchram.sh and patches it so the next boot starts vbtd
through the AA wrapper.  The wrapper falls back to the vendor vbtd and restores
the original boot script if vbtd does not stay alive; after two failed boots it
disarms automatically.

Add an empty `aa_reboot` file next to `aa_arm` to arm immediately: the AA stage
consumes the marker (`aa_reboot.done`), restarts vbtd through the wrapper, and
checks whether the shim survived.  On success there is no reboot (only a short
BT drop); on failure it leaves a request and the combo master reboots after
every stage and diagnostic.  Leaving the stick in cannot create a boot loop.
Restore removes the shim, helpers and boot-script patch.

Activation environment (manual, parked only):

  AA_BOOTSTRAP_RUN=1
  AA_BOOTSTRAP_ENDPOINT=/rw_data/wifi/aa_endpoint.conf
  AA_BOOTSTRAP_LOG=/rw_data/aa/aa_bootstrap.log
  LD_PRELOAD=/rw_data/aa/bt/libaa_bootstrap.so

The endpoint file is produced by the WiFi daemon only while its Android Auto AP
role is up.  The shim logs and refuses if a vendor symbol is missing; it never
replaces the vendor profiles.

Restore: copy run_stuff_restore.sh over run_stuff.sh on the stick and plug it in.
The restore removes the shim, the helpers and the ARMED/tries state, and restores
the backed-up /etc/setup_bt_patchram.sh; it leaves the running vbtd/WiFi alone.
