# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# GNU make predefines CC=cc, so "?=" never fired and every daemon was linked
# against the host glibc - which on a rolling distro is x86-64-v3 and SIGILLs on
# the head unit's Atom-class CPU. Override only make's built-in default.
# Hard-pin the compiler for the recipe: make's built-in CC and any exported CC
# both produced a glibc -static binary, which faults on the head unit's CPU.
# Look for the repo's cross toolchain FIRST: packages/battery/scripts/build_payload.sh
# resets PATH to /bin:/sbin:/usr/bin:/usr/sbin before it calls make, so a bare
# "command -v musl-gcc" found nothing there and every new binary was silently
# built against the host glibc (1.1 MB, x86-64-v3, SIGILL on the head unit).
MUSL_CC := $(firstword $(wildcard $(CURDIR)/../../../work/x86_64-linux-musl-cross/bin/musl-gcc) $(shell command -v musl-gcc 2>/dev/null) cc)
# Baseline ISA on purpose: the head unit is an Atom-class x86-64 with SSE4.2 but
# no AVX/BMI2, and a build whose code assumes more dies with SIGILL (exit 132) at
# startup - which is exactly what every daemon did on 2026-11-22. Keep -march at
# the x86-64 baseline and tune generic; put host-only tuning in EXTRA_CFLAGS.
CFLAGS := -O2 -Wall -Wextra -Werror -march=x86-64 -mtune=generic $(EXTRA_CFLAGS)
LDFLAGS ?= -static

all: battery_daemon can_sniff can_uds micom_tap

battery_daemon: battery_daemon.c
	$(MUSL_CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

# Passive I-CAN aggregator: the "is the pack BMS even on this bus?" tool.  It
# never transmits; the installer ships it dormant and runs it only when the
# stick carries the can_probe marker.
can_sniff: can_sniff.c
	$(MUSL_CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

# Userspace ISO-TP + guarded UDS probe (kernel 4.1.27 has no CAN_ISOTP).  Ships
# dormant: only the uds_probe marker transmits, and only read-only services.
can_uds: can_uds.c
	$(MUSL_CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

# Passive micom-UART sniffer (docs/34): read-only, decodes the cluster/HUD wire
# forms.  Ships dormant; the hud_tap marker is what runs it.
micom_tap: micom_tap.c
	$(MUSL_CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

clean:
	rm -f battery_daemon can_sniff can_uds micom_tap

.PHONY: all clean
