#!/bin/sh
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# card.sh — re-ensure the launcher's carousel card, nothing else.
#
# The combo master runs this after the last stage.  Reason: battery, wifi and tweaks
# install the shared home-screen file as a whole prebuilt variant, so on a first
# install (no SCOURGE marker in the live file yet) the variant swap legitimately
# replaces the file and the card goes with it.  The launcher itself runs FIRST, so
# it cannot fix that by being last; this step can, and it is idempotent.
set -u
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LAUNCHER_MODE=card
export LAUNCHER_MODE
# Standalone payload keeps run_stuff.sh; a combo stick renames it to stage.sh.
RUN="$HERE/run_stuff.sh"
[ -f "$RUN" ] || RUN="$HERE/stage.sh"
[ -f "$RUN" ] || { echo "card.sh: no installer beside me ($HERE)" >&2; exit 1; }
exec sh "$RUN" "$@"
