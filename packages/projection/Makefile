# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
.PHONY: all prepare build test clean
all: build
prepare:
	sh scripts/prepare.sh
build: prepare
	sh scripts/build.sh
test: build
	python3 tests/test_integration.py
clean:
	rm -rf ../../work/projection
