# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
#
# Host-side tooling for the wireless Android Auto Bluetooth bootstrap.
#
#   make -C tools/aa check     # build the fake + adapter and run the exchange test
#   make -C tools/aa clean
#
# The car artifacts are built by the WiFi package (packages/wifi/scripts/build_payload.sh):
# libbttap.so is the passive UART tap, and this adapter is not shipped until the
# vendor ABI has been confirmed on the unit.
CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter
AA := ../../packages/aa/src
HU_ROOTFS ?= ../../work/rootfs
HU_LIB := $(HU_ROOTFS)/lib
HU_OBSERVER ?= ../../work/aa-native-wifi-callback-observer.so

.PHONY: check clean target-native-wifi-observer

check:
	python3 tests/test_bootstrap.py
	python3 tests/test_native_wifi_observer.py
	python3 tests/test_native_wifi_observer_launch.py

# Build a passive, target-glibc probe for a later controlled runtime capture.
# This does not install or stage the observer on the head unit.
target-native-wifi-observer: native_wifi_callback_observer.c
	$(CC) -O2 -std=c11 -Wall -Wextra -Werror -fPIC -c -o "$(HU_OBSERVER).o" $<
	$(CC) -nostdlib -shared -Wl,-z,relro,-z,now,-z,noexecstack \
		-L "$(HU_LIB)" -Wl,-rpath-link,"$(HU_LIB)" -Wl,--no-as-needed \
		-o "$(HU_OBSERVER)" "$(HU_OBSERVER).o" -l:libdl-2.25.so -l:libc-2.25.so

# The two shared objects, built the same way the test builds them so a broken
# build is visible without running the suite.
libvbtd_fake.so: fake_vbtd.c vbtd_abi.h $(AA)/aa_btboot.c $(AA)/aa_proto.c
	$(CC) $(CFLAGS) -fPIC -shared -pthread -o $@ fake_vbtd.c $(AA)/aa_btboot.c $(AA)/aa_proto.c

libaa_bootstrap.so: aa_bootstrap.c vbtd_abi.h $(AA)/aa_btboot.c $(AA)/aa_proto.c $(AA)/aa_ap.c $(AA)/aa_hfp_ag.c
	$(CC) $(CFLAGS) -fPIC -shared -pthread -o $@ aa_bootstrap.c $(AA)/aa_btboot.c $(AA)/aa_proto.c $(AA)/aa_ap.c $(AA)/aa_hfp_ag.c -ldl

clean:
	rm -f libvbtd_fake.so libaa_bootstrap.so bootstrap_driver
