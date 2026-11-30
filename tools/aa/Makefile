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

.PHONY: check clean

check:
	python3 tests/test_bootstrap.py

# The two shared objects, built the same way the test builds them so a broken
# build is visible without running the suite.
libvbtd_fake.so: fake_vbtd.c vbtd_abi.h $(AA)/aa_btboot.c $(AA)/aa_proto.c
	$(CC) $(CFLAGS) -fPIC -shared -pthread -o $@ fake_vbtd.c $(AA)/aa_btboot.c $(AA)/aa_proto.c

libaa_bootstrap.so: aa_bootstrap.c vbtd_abi.h $(AA)/aa_btboot.c $(AA)/aa_proto.c $(AA)/aa_ap.c
	$(CC) $(CFLAGS) -fPIC -shared -o $@ aa_bootstrap.c $(AA)/aa_btboot.c $(AA)/aa_proto.c $(AA)/aa_ap.c -ldl

clean:
	rm -f libvbtd_fake.so libaa_bootstrap.so bootstrap_driver
