SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
SPDX-License-Identifier: AGPL-3.0-only

SCOURGE — Android Auto Bluetooth bootstrap (dormant)
=====================================================

This stick stage installs ONE file:

  /rw_data/aa/bt/libaa_bootstrap.so

It does NOT restart vbtd, does NOT arm the shim and does NOT touch WiFi or the
stock Bluetooth stack.  The stock stack keeps owning SDP and RFCOMM until you
explicitly follow docs/30-vbtd-aa-bootstrap.md on a parked car.

Activation environment (manual, parked only):

  AA_BOOTSTRAP_RUN=1
  AA_BOOTSTRAP_ENDPOINT=/rw_data/wifi/aa_endpoint.conf
  AA_BOOTSTRAP_LOG=/rw_data/aa/aa_bootstrap.log
  LD_PRELOAD=/rw_data/aa/bt/libaa_bootstrap.so

The endpoint file is produced by the WiFi daemon only while its Android Auto AP
role is up.  The shim logs and refuses if a vendor symbol is missing; it never
replaces the vendor profiles.

Restore: copy run_stuff_restore.sh over run_stuff.sh on the stick and plug it in.
The restore removes the shim and leaves vbtd/WiFi untouched.
