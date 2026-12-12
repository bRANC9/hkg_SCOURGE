#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# SINON payload-runner entry point: SINON executes payload.sh from the USB
# root as root (lu.cy/sinon runtime script_runner).  Delegate to the
# SCOURGE installer so the same stick works under SINON boot and plain
# USB install.  The App Store daemon does not use this file: it runs
# run_stuff.sh from the extracted tree directly.
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
[ -n "$USB_DIR" ] || USB_DIR=$HERE
export USB_DIR
cd "$USB_DIR" || exit 1
exec sh ./run_stuff.sh
