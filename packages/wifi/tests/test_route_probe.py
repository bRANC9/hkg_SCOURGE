#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Contract tests for the SSH-invoked AA route probe; no HU/D-Bus is touched."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
INSTALLER = ROOT / "scripts" / "run_stuff.sh"
BUILDER = ROOT / "scripts" / "build_payload.sh"
PROBE = ROOT / "scripts" / "aa_route_probe.sh"


def test_helper_is_shipped_and_staged_but_not_auto_run():
    installer = INSTALLER.read_text(errors="replace")
    builder = BUILDER.read_text(errors="replace")
    assert PROBE.is_file()
    assert 'cp scripts/aa_route_probe.sh "$OUT/payload/bin/aa_route_probe.sh"' in builder
    assert '"$OUT/payload/bin/aa_route_probe.sh"' in builder
    assert 'io_copy "$PAYLOAD/bin/aa_route_probe.sh" "$RW_DIR/bin/aa_route_probe.sh"' in installer
    assert 'AA route probe staged for SSH' in installer
    assert 'aa_route_probe() {' not in installer
    assert 'aa_route_probe ||' not in installer
    assert 'aa_route_probe.txt' not in installer


def test_manual_probe_is_bounded_read_only_and_privacy_filtered():
    probe = PROBE.read_text(errors="replace")
    for required in (
        "id -u", "/etc/version.txt", "/app/bin/AppProjection",
        "/app/bin/iAP2Service-2.0", "/app/lib/liblinux-head-unit.so",
        "DBUS_SESSION_BUS_ADDRESS", "dbus-monitor --system",
        "dbus-monitor --session", "sleep 12", "ask_navi_route_guide_application",
        "set_navi_route_guide_application", "navi_route_guide_application",
        "/rw_data/aa/aa_route_probe.txt",
    ):
        assert required in probe, required
    assert "SetCANMicomRecv" not in probe
    assert "LD_PRELOAD" not in probe
    assert "message bodies and route destinations are omitted" in probe


if __name__ == "__main__":
    test_helper_is_shipped_and_staged_but_not_auto_run()
    test_manual_probe_is_bounded_read_only_and_privacy_filtered()
    print("PASS: AA route probe is SSH-only, bounded and read-only")
