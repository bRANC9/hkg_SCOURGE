#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Bootstrap entry point for payload runners that execute an arbitrary root
# script (SINON runs payload.sh from the USB root; usb2root embeds shell in its
# poc.sh payload and runs it as AppEngineerMode).  Delegate to the SCOURGE
# installer of the USB tree.  The App Store daemon does not use this file: it
# runs run_stuff.sh from the extracted tree directly.
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ -z "${USB_DIR:-}" ]; then
    if [ -f "$HERE/run_stuff.sh" ] && [ -d "$HERE/payload" ]; then
        USB_DIR=$HERE
    else
        # The script was copied elsewhere (usb2root keeps it in /rw_data/om):
        # find the mounted stick.  The vendor automounter mounts it at
        # /media/usb (etc/usb-automount.conf [mount] usb=).
        for d in /media/usb /tmp/media/usb /mnt/usb /media/*; do
            if [ -f "$d/run_stuff.sh" ] && [ -d "$d/payload" ]; then USB_DIR=$d; break; fi
        done
    fi
fi
if [ -z "${USB_DIR:-}" ]; then
    echo "payload.sh: no SCOURGE USB tree found (plug the stick in first)" >&2
    exit 1
fi
export USB_DIR
cd "$USB_DIR" || exit 1
exec sh ./run_stuff.sh
