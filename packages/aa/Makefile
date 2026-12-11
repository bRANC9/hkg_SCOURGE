# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# The AA core is a library, not a daemon yet: only the transport-agnostic
# frame layer exists, so `make` builds objects and `make check` runs the
# standalone tests (normal build plus ASan/UBSan).
CC ?= gcc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror -pedantic -Wshadow

# Building for the head unit is not the host build.
#
# Measured on the unit (2026-11-22): a glibc-static binary died with SIGILL
# (code=dumped, signal=ILL) on the Atom-class CPU, because the static glibc
# start-up used ISA extensions the unit does not have.  Battery hit it first and
# moved to musl-gcc with -march=x86-64 -mtune=generic; anything we ship there
# follows the same rule.  musl is fetched by scripts/00_fetch_third_party.sh, so
# on a plain dev host this target simply says it is unavailable.
AA_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
TARGET_MUSL_CC := $(AA_DIR)/../../work/x86_64-linux-musl-cross/bin/musl-gcc
TARGET_CC := $(shell command -v musl-gcc 2>/dev/null || { test -x "$(TARGET_MUSL_CC)" && printf '%s' "$(TARGET_MUSL_CC)"; })
TARGET_FLAGS ?= -O2 -std=c11 -march=x86-64 -mtune=generic -static-pie -Wall -Wextra
AA_NATIVE_TARGET_OUT ?= .
OBJS = aa_wire.o aa_channels.o aa_proto.o aa_control.o aa_tls.o aa_sensor.o aa_session.o aa_wpp_stream.o aa_wpp_fifo.o aa_vbtd_spp_fifo.o aa_vbtd_spp_bootstrap.o aa_hfp_ag.o aa_spp_rx_event.o aa_hfp_ag_bridge.o \
	aa_aoap.o aa_btboot.o aa_mirror.o aa_mirror_session.o aa_ap.o aa_wireless.o aa_rfcomm.o aa_sdp.o aa_nav.o aa_cluster.o aa_bridge.o \
	aa_bridge_router.o aa_bridge_runtime.o aa_vehicle_profile.o aa_vehicle_status.o

BUILD_ID = $(shell python3 ../wifi1b/scripts/build_id.py 2>/dev/null || echo dev)

TRANSPORT_OBJS = aa_tcp.o aa_tls_openssl.o

all: $(OBJS) $(TRANSPORT_OBJS)

aa_wire.o: src/aa_wire.c src/aa_wire.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_wire.c

aa_channels.o: src/aa_channels.c src/aa_channels.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_channels.c

aa_proto.o: src/aa_proto.c src/aa_proto.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_proto.c

aa_control.o: src/aa_control.c src/aa_control.h src/aa_channels.h src/aa_proto.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_control.c

aa_tls.o: src/aa_tls.c src/aa_tls.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_tls.c

aa_sensor.o: src/aa_sensor.c src/aa_sensor.h src/aa_channels.h src/aa_proto.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_sensor.c

aa_session.o: src/aa_session.c src/aa_session.h src/aa_control.h src/aa_sensor.h src/aa_tls.h \
	src/aa_wire.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_session.c

aa_aoap.o: src/aa_aoap.c src/aa_aoap.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_aoap.c

aa_btboot.o: src/aa_btboot.c src/aa_btboot.h src/aa_proto.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_btboot.c

aa_hfp_ag.o: src/aa_hfp_ag.c src/aa_hfp_ag.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_hfp_ag.c

aa_spp_rx_event.o: transport/aa_spp_rx_event.c transport/aa_spp_rx_event.h
	$(CC) $(CFLAGS) -c -o $@ transport/aa_spp_rx_event.c

aa_hfp_ag_bridge.o: transport/aa_hfp_ag_bridge.c transport/aa_hfp_ag_bridge.h transport/aa_spp_rx_event.h src/aa_hfp_ag.h
	$(CC) $(CFLAGS) -c -o $@ transport/aa_hfp_ag_bridge.c

aa_wpp_stream.o: transport/aa_wpp_stream.c transport/aa_wpp_stream.h src/aa_btboot.h
	$(CC) $(CFLAGS) -c -o $@ transport/aa_wpp_stream.c

aa_wpp_fifo.o: transport/aa_wpp_fifo.c transport/aa_wpp_fifo.h transport/aa_wpp_stream.h src/aa_btboot.h
	$(CC) $(CFLAGS) -c -o $@ transport/aa_wpp_fifo.c

aa_vbtd_spp_fifo.o: transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_fifo.h
	$(CC) $(CFLAGS) -c -o $@ transport/aa_vbtd_spp_fifo.c

aa_vbtd_spp_bootstrap.o: transport/aa_vbtd_spp_bootstrap.c transport/aa_vbtd_spp_bootstrap.h transport/aa_vbtd_spp_fifo.h transport/aa_wpp_stream.h src/aa_btboot.h
	$(CC) $(CFLAGS) -c -o $@ transport/aa_vbtd_spp_bootstrap.c

aa_hfp_ag_test: src/aa_hfp_ag.c src/aa_hfp_ag.h tests/aa_hfp_ag_test.c
	$(CC) $(CFLAGS) -o $@ src/aa_hfp_ag.c tests/aa_hfp_ag_test.c

aa_hfp_ag_bridge_test: src/aa_hfp_ag.c src/aa_hfp_ag.h transport/aa_spp_rx_event.c transport/aa_spp_rx_event.h transport/aa_hfp_ag_bridge.c transport/aa_hfp_ag_bridge.h tests/aa_hfp_ag_bridge_test.c
	$(CC) $(CFLAGS) -o $@ src/aa_hfp_ag.c transport/aa_spp_rx_event.c transport/aa_hfp_ag_bridge.c tests/aa_hfp_ag_bridge_test.c


aa_wpp_stream_test: transport/aa_wpp_stream.c transport/aa_wpp_stream.h tests/aa_wpp_stream_test.c src/aa_btboot.h
	$(CC) $(CFLAGS) -o $@ transport/aa_wpp_stream.c tests/aa_wpp_stream_test.c

aa_wpp_fifo_test: transport/aa_wpp_stream.c transport/aa_wpp_stream.h transport/aa_wpp_fifo.c transport/aa_wpp_fifo.h src/aa_btboot.c src/aa_btboot.h src/aa_proto.c src/aa_proto.h tests/aa_wpp_fifo_test.c
	$(CC) $(CFLAGS) -o $@ transport/aa_wpp_stream.c transport/aa_wpp_fifo.c src/aa_btboot.c src/aa_proto.c tests/aa_wpp_fifo_test.c

aa_vbtd_spp_fifo_test: transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_fifo.h tests/aa_vbtd_spp_fifo_test.c
	$(CC) $(CFLAGS) -o $@ transport/aa_vbtd_spp_fifo.c tests/aa_vbtd_spp_fifo_test.c

aa_vbtd_spp_bootstrap_test: transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_fifo.h transport/aa_vbtd_spp_bootstrap.c transport/aa_vbtd_spp_bootstrap.h transport/aa_wpp_stream.c transport/aa_wpp_stream.h src/aa_btboot.c src/aa_btboot.h src/aa_proto.c src/aa_proto.h tests/aa_vbtd_spp_bootstrap_test.c
	$(CC) $(CFLAGS) -o $@ transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_bootstrap.c transport/aa_wpp_stream.c src/aa_btboot.c src/aa_proto.c tests/aa_vbtd_spp_bootstrap_test.c

aa_vbtd_spp_daemon: daemon/aa_vbtd_spp_daemon.c transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_bootstrap.c transport/aa_wpp_stream.c src/aa_ap.c src/aa_btboot.c src/aa_proto.c daemon/aa_event_log.h
	$(CC) $(CFLAGS) -o $@ daemon/aa_vbtd_spp_daemon.c src/aa_ap.c src/aa_btboot.c src/aa_proto.c transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_bootstrap.c transport/aa_wpp_stream.c

aa_native_relay: daemon/aa_native_relay.c daemon/aa_event_log.h
	$(CC) $(CFLAGS) -o $@ daemon/aa_native_relay.c

aa_vbtd_spp_daemon_test: tests/aa_vbtd_spp_daemon_test.c daemon/aa_vbtd_spp_daemon.c src/aa_ap.c src/aa_btboot.c src/aa_proto.c transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_bootstrap.c transport/aa_wpp_stream.c daemon/aa_event_log.h
	$(CC) $(CFLAGS) -o $@ tests/aa_vbtd_spp_daemon_test.c src/aa_ap.c src/aa_btboot.c src/aa_proto.c transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_bootstrap.c transport/aa_wpp_stream.c

aa_mirror.o: src/aa_mirror.c src/aa_mirror.h src/aa_proto.h src/aa_channels.h src/aa_sensor.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_mirror.c

aa_mirror_session.o: src/aa_mirror_session.c src/aa_mirror_session.h src/aa_mirror.h \
	src/aa_tls.h src/aa_wire.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_mirror_session.c

aa_ap.o: src/aa_ap.c src/aa_ap.h src/aa_btboot.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_ap.c

aa_wireless.o: src/aa_wireless.c src/aa_wireless.h src/aa_ap.h src/aa_btboot.h src/aa_session.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_wireless.c

aa_rfcomm.o: src/aa_rfcomm.c src/aa_rfcomm.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_rfcomm.c

aa_sdp.o: src/aa_sdp.c src/aa_sdp.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_sdp.c

aa_nav.o: src/aa_nav.c src/aa_nav.h src/aa_channels.h src/aa_proto.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_nav.c

aa_cluster.o: src/aa_cluster.c src/aa_cluster.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_cluster.c

aa_bridge.o: src/aa_bridge.c src/aa_bridge.h src/aa_session.h src/aa_nav.h src/aa_cluster.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_bridge.c

aa_bridge_router.o: src/aa_bridge_router.c src/aa_bridge_router.h src/aa_session.h src/aa_mirror_session.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_bridge_router.c

aa_bridge_runtime.o: src/aa_bridge_runtime.c src/aa_bridge_runtime.h src/aa_bridge_router.h src/aa_bridge.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_bridge_runtime.c

aa_vehicle_profile.o: src/aa_vehicle_profile.c src/aa_vehicle_profile.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_vehicle_profile.c

aa_vehicle_status.o: src/aa_vehicle_status.c src/aa_vehicle_status.h src/aa_sensor.h
	$(CC) $(CFLAGS) -c -o $@ src/aa_vehicle_status.c

# The debug daemon is the only target that owns a socket; it is not installed
# by anything yet.
aa_daemon: daemon/aa_daemon.c $(OBJS)
	$(CC) $(CFLAGS) -DAA_DAEMON_BUILD_ID='"$(BUILD_ID)"' -o $@ daemon/aa_daemon.c \
		aa_ap.o aa_btboot.o aa_proto.o

aa_sessiond: daemon/aa_session_daemon.c $(OBJS) $(TRANSPORT_OBJS)
	$(CC) $(CFLAGS) $(shell pkg-config --cflags openssl 2>/dev/null) -o $@ \
		daemon/aa_session_daemon.c $(OBJS) $(TRANSPORT_OBJS) \
		$(shell pkg-config --libs openssl 2>/dev/null)

# Direct WPP/TLS probe, deliberately excluded from all/target/install.
aa_wpp_tls_probe: daemon/aa_wpp_tls_probe.c aa_btboot.o aa_proto.o aa_wpp_stream.o aa_wpp_fifo.o aa_tls_openssl.o
	$(CC) $(CFLAGS) $(shell pkg-config --cflags openssl 2>/dev/null) -o $@ \
		daemon/aa_wpp_tls_probe.c aa_btboot.o aa_proto.o aa_wpp_stream.o aa_wpp_fifo.o aa_tls_openssl.o \
		$(shell pkg-config --libs openssl 2>/dev/null)

aa_tcp.o: transport/aa_tcp.c transport/aa_tcp.h src/aa_session.h
	$(CC) $(CFLAGS) -c -o $@ transport/aa_tcp.c

aa_tls_openssl.o: transport/aa_tls_openssl.c transport/aa_tls_openssl.h src/aa_tls.h
	$(CC) $(CFLAGS) $(shell pkg-config --cflags openssl 2>/dev/null) -c -o $@ transport/aa_tls_openssl.c

# The deployable binary for the unit: musl, baseline ISA, static-pie.
target-aa_daemon:
	@if [ -z "$(TARGET_CC)" ]; then \
		echo "musl-gcc not found: run scripts/00_fetch_third_party.sh first"; exit 1; \
	fi
	$(TARGET_CC) $(TARGET_FLAGS) -DAA_DAEMON_BUILD_ID='"$(BUILD_ID)"' \
		-o aa_daemon.target daemon/aa_daemon.c src/aa_ap.c src/aa_btboot.c src/aa_proto.c

# The on-unit probe is a static, baseline-ISA binary. The static glibc fallback
# is unsafe on this Atom unit: the 2026-11-26 on-car smoke of aa_dump.target
# SIGILL'd, and readelf -n showed x86-64-v2/v3/v4 requirements despite
# -march=x86-64. Prefer an installed musl-gcc; also discover our workspace's
# fetched cross compiler at work/x86_64-linux-musl-cross/bin/musl-gcc. If neither
# exists, fail rather than emit an untested host-libc executable.
AA_DUMP_SRCS = tests/aa_dump.c src/aa_wire.c src/aa_channels.c src/aa_proto.c \
	src/aa_control.c src/aa_sensor.c src/aa_nav.c src/aa_vehicle_status.c

target-aa-dump:
	@if [ -z "$(TARGET_CC)" ]; then \
		echo "musl-gcc not found: fetch the cross toolchain; refusing unsafe glibc fallback"; exit 1; \
	fi
	@echo "building with $(TARGET_CC)"
	$(TARGET_CC) $(TARGET_FLAGS) -o aa_dump.target $(AA_DUMP_SRCS)

# The one measurement the on-unit route depends on: whether our process can own
# the SDP (L2CAP PSM 1) and AA RFCOMM (channel 8) sockets, or the vendor daemon
# does.  Everything else on that route is software we already have.
bt-owner: probes/bt_owner.c
	$(CC) $(CFLAGS) -o $@ probes/bt_owner.c

target-bt-owner:
	@if [ -z "$(TARGET_CC)" ]; then \
		echo "musl-gcc not found: run scripts/00_fetch_third_party.sh first"; exit 1; \
	fi
	$(TARGET_CC) $(TARGET_FLAGS) -o bt_owner.target probes/bt_owner.c

# Which binary exports the AA-critical symbols, without nm on the unit: the
# vendor daemons are ELF files, so their .dynsym is readable directly.
vbtd-api: probes/vbtd_api.c
	$(CC) $(CFLAGS) -o $@ probes/vbtd_api.c

target-vbtd-api:
	@if [ -z "$(TARGET_CC)" ]; then \
		echo "musl-gcc not found: run scripts/00_fetch_third_party.sh first"; exit 1; \
	fi
	$(TARGET_CC) $(TARGET_FLAGS) -o vbtd_api.target probes/vbtd_api.c

# The LD_PRELOAD bootstrap is glibc-linked on purpose: it must resolve the
# vendor stack's own libc/libdl, so it is built against the target rootfs.
target-aa-bootstrap:
	python3 ../../tools/aa/build_target.py \
		--rootfs "$${SCOURGE_ROOTFS:-../../work/rootfs}" --out libaa_bootstrap.so

# Separate deployable TLS session daemon: baseline x86-64 musl + pinned static OpenSSL.
target-aa-sessiond:
	TARGET_CC="$(TARGET_CC)" sh scripts/build_sessiond_target.sh aa_sessiond.target

# Native wireless-AA runtime binaries: static-musl, baseline x86-64 only.
target-aa-vbtd-spp-daemon:
	@if [ -z "$(TARGET_CC)" ]; then \
		echo "musl-gcc not found: fetch the cross toolchain; refusing unsafe glibc fallback"; exit 1; \
	fi
	mkdir -p "$(AA_NATIVE_TARGET_OUT)"
	$(TARGET_CC) $(TARGET_FLAGS) -o "$(AA_NATIVE_TARGET_OUT)/aa_vbtd_spp_daemon.target" \
		daemon/aa_vbtd_spp_daemon.c src/aa_ap.c src/aa_btboot.c src/aa_proto.c \
		transport/aa_vbtd_spp_fifo.c transport/aa_vbtd_spp_bootstrap.c transport/aa_wpp_stream.c

# Phone-facing relay to the vendor AppProjection listener; no payload logging.
target-aa-native-relay:
	@if [ -z "$(TARGET_CC)" ]; then \
		echo "musl-gcc not found: fetch the cross toolchain; refusing unsafe glibc fallback"; exit 1; \
	fi
	mkdir -p "$(AA_NATIVE_TARGET_OUT)"
	$(TARGET_CC) $(TARGET_FLAGS) -o "$(AA_NATIVE_TARGET_OUT)/aa_native_relay.target" daemon/aa_native_relay.c

bt-owner-selftest:
	$(CC) $(CFLAGS) -DAA_BT_OWNER_SELFTEST -o bt_owner.selftest probes/bt_owner.c
	./bt_owner.selftest

tls-openssl-check:
	python3 tests/test_tls_openssl.py

check: bt-owner-selftest aa_hfp_ag_test aa_hfp_ag_bridge_test aa_wpp_stream_test aa_wpp_fifo_test aa_vbtd_spp_fifo_test aa_vbtd_spp_bootstrap_test aa_vbtd_spp_daemon aa_vbtd_spp_daemon_test aa_native_relay
	./aa_hfp_ag_test
	./aa_hfp_ag_bridge_test
	./aa_wpp_stream_test
	./aa_wpp_fifo_test
	./aa_vbtd_spp_fifo_test
	./aa_vbtd_spp_bootstrap_test
	./aa_vbtd_spp_daemon_test
	python3 tests/test_native_relay.py
	python3 tests/test_aa.py
	python3 tests/test_package.py
	python3 tests/test_wireless_bundle.py
	$(MAKE) tls-openssl-check
	python3 tests/test_session_daemon.py
	python3 tests/test_wpp_tls_probe.py

native-candidates:
	bash ../../scripts/00_fetch_third_party.sh --only native-aa
	bash scripts/build_native_candidates.sh

clean:
	rm -f $(OBJS) $(TRANSPORT_OBJS) aa_daemon aa_sessiond aa_daemon.target aa_sessiond.target aa_vbtd_spp_daemon.target aa_native_relay.target aa_hfp_ag_test aa_hfp_ag_bridge_test aa_wpp_stream_test aa_wpp_fifo_test aa_vbtd_spp_fifo_test aa_vbtd_spp_bootstrap_test aa_vbtd_spp_daemon aa_vbtd_spp_daemon_test aa_native_relay aa_wpp_tls_probe \
		bt-owner bt_owner.target bt_owner.selftest \
		vbtd-api vbtd_api.target aa_dump.target libaa_bootstrap.so

.PHONY: all check clean target-aa_daemon bt-owner target-bt-owner bt-owner-selftest aa_hfp_ag_test aa_hfp_ag_bridge_test aa_wpp_stream_test aa_wpp_fifo_test aa_vbtd_spp_fifo_test aa_vbtd_spp_bootstrap_test \
	aa_vbtd_spp_daemon aa_vbtd_spp_daemon_test aa_native_relay native-candidates target-vbtd-api vbtd-api target-aa-dump target-aa-bootstrap target-aa-sessiond target-aa-vbtd-spp-daemon target-aa-native-relay tls-openssl-check
