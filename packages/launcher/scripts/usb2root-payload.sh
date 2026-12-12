#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# usb2root payload body (CloudPapi/gen5w-s5w_l-usb2root).
#
# usb2root runs the payload() function of poc.sh as root (AppEngineerMode, full
# capabilities); it copies itself to /rw_data/om/boot.sh and re-execs detached.
# Paste this function into poc.sh's payload() section, put the SCOURGE USB tree
# (run_stuff.sh, payload/, manifest.md5, payload.sh) on a stick formatted
# FAT/exFAT, encrypt with encrypt_ter.py and copy VarUpgrade to the stick root.
# The vendor automounter mounts the stick at /media/usb; keep it plugged in
# until run_stuff_result.txt appears there.
payload(){
	if [ -f /media/usb/payload.sh ]; then
		sh /media/usb/payload.sh
	else
		echo "SCOURGE: no payload.sh on /media/usb" >&2
		ls /media/usb >&2
	fi
}
