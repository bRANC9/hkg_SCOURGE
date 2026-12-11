#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Run first-party C behavior tests in private paths, never the vehicle/host /etc."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
daemon_source = (ROOT / "src/wifi_daemon.c").read_text()
installer_source = (ROOT / "scripts/run_stuff.sh").read_text()
assert r'\"ap_clients_known\":%s' in daemon_source
assert r'\"ap_client_list\":\"%s\"' in daemon_source
assert "ready-connman-unavailable" in daemon_source
assert "ready-property-disagreement" not in daemon_source
assert 'if [ "${daemon_verify:-unknown}" != "ok" ] || [ "${SCOURGE_DIAGNOSTICS:-0}" = "1" ]; then' in installer_source
assert 'if [ -n "$_aa_probe_marker" ]; then' in installer_source
with tempfile.TemporaryDirectory(prefix="wifi-regressions-") as temporary:
    root = Path(temporary)
    binary = root / "regressions"
    subprocess.run(["gcc", "-O1", "-g", "-Wall", "-Wextra", "-Wno-unused-function",
                    "-Wno-unused-parameter", "-Wno-format-truncation", "-fsanitize=undefined",
                    f'-DAPP_DIR="{root / "state"}"', f'-DRADIO_OWNER_PATH="{root / "radio"}"', str(ROOT / "tests/test_regressions.c"),
                    '-DAA_WIP_LOG_DIR=APP_DIR', f'-DAA_RADIO_GUARD="{root / "aa-guard"}"', "-o", str(binary)], check=True)
    (root / "connmanctl").symlink_to(binary)
    import shutil
    shutil.copy2(binary, root / "supplicantmanager")
    env = dict(os.environ, PATH=str(root) + ":" + os.environ["PATH"])
    subprocess.run([str(binary)], env=env, check=True, timeout=30)
subprocess.run(["node", str(ROOT / "tests/test_home.js")], check=True, timeout=15)
