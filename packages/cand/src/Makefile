# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Same compiler rules as the other packages: the head unit is an Atom-class
# x86-64 without AVX/BMI2 (a host-glibc -static build SIGILLs there), and
# packages/cand/scripts/build_payload.sh resets PATH, so look for the repo's
# cross toolchain first.
MUSL_CC := $(firstword $(wildcard $(CURDIR)/../../../work/x86_64-linux-musl-cross/bin/musl-gcc) $(shell command -v musl-gcc 2>/dev/null) cc)
CFLAGS := -O2 -Wall -Wextra -Werror -std=c11 -march=x86-64 -mtune=generic $(EXTRA_CFLAGS)
LDFLAGS ?= -static

all: cand

cand: cand.c can_decode.c can_decode.h
	$(MUSL_CC) $(CFLAGS) $(LDFLAGS) -o $@ cand.c can_decode.c

# Host build for the replay tests (no -static: the test runner links the
# host libc on purpose, it never runs on the car).
cand-host: cand.c can_decode.c can_decode.h
	cc $(CFLAGS) -static=0 -o $@ cand.c can_decode.c

clean:
	rm -f cand cand-host

.PHONY: all clean
