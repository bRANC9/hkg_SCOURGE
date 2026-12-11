# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# The head unit is an Atom-class x86-64 baseline CPU; never fall back to the host
# compiler, whose static glibc may contain instructions newer than the HU supports.
MUSL_CC := $(firstword $(wildcard $(CURDIR)/../../../work/x86_64-linux-musl-cross/bin/musl-gcc) $(shell command -v musl-gcc 2>/dev/null))
ifeq ($(strip $(MUSL_CC)),)
$(error musl-gcc is required to build WiFi artifacts for the head unit)
endif
# Baseline ISA on purpose: the head unit is an Atom-class x86-64 with SSE4.2 but
# no AVX/BMI2, and a build whose code assumes more dies with SIGILL (exit 132) at
# startup - which is exactly what every daemon did on 2026-11-22. Keep -march at
# the x86-64 baseline and tune generic; put host-only tuning in EXTRA_CFLAGS.
CFLAGS := -O2 -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -march=x86-64 -mtune=generic $(EXTRA_CFLAGS)
LDFLAGS ?= -static
BUILD_ID = $(shell python3 ../scripts/build_id.py)

all: wifi_daemon regd dhcp_client mdns_adv

wifi_daemon: wifi_daemon.c FORCE
	$(MUSL_CC) $(CFLAGS) -DWIFI_BUILD_ID='"$(BUILD_ID)"' $(LDFLAGS) -o $@ $<

# regd answers the cfg80211 CRDA hint that kernel 4.1 sends and nothing on this
# image answers (see the header of regd.c).  Same compiler and ISA pinning as
# the daemon: it runs on the same Atom-class CPU.
regd: regd.c FORCE
	$(MUSL_CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

# dhcp_client: the unit ships no DHCP client at all (no udhcpc/dhcpcd/dhclient,
# no busybox applet), so client mode could associate and stay unreachable.
dhcp_client: dhcp_client.c ../../common/net_iface.inc FORCE
	$(MUSL_CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

# mdns_adv: <host>.local + _ssh._tcp, because the image has no avahi and
# carplay_mdnsd only advertises CarPlay.
mdns_adv: mdns_adv.c ../../common/net_iface.inc FORCE
	$(MUSL_CC) $(CFLAGS) $(LDFLAGS) -o $@ $<

clean:
	rm -f wifi_daemon regd dhcp_client mdns_adv

FORCE:
.PHONY: all clean FORCE
