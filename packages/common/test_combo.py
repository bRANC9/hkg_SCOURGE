#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Real composer/wrapper, stub app stages; never execute vehicle installers.

Also exercises the unchanged-stage skip: a rebuilt bundle must leave packages
whose packaged bytes and installed files/services/UI are all unchanged alone,
and must reinstall the moment anything really differs.
"""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
from qml_layout import HELPERS

PACKAGES = Path(__file__).resolve().parents[1]
UNITS = ("battery-daemon.service", "wifi-daemon.service",
         "tweaks-daemon.service", "wifi1b-daemon.service")
QML = ("HomeScreen/QHMI_HomeScreenMain_Advanced.qml",
       "HomeScreen/QHMI_HomeScreenMain_Wide.qml",
       "HomeScreen/Screen_HomeScreen_AllMenus.qml",
       "HomeScreen/Screen_HomeScreen_Submenu_Setup.qml",
       "component/QCustomizedMenuListAllowEmpty.qml",
       "component/common/Q_ThemeImage.qml")

with tempfile.TemporaryDirectory(prefix="combo-regression-") as d:
    root = Path(d)
    packages = root / "packages"
    packages.mkdir()
    shutil.copyfile(PACKAGES / "compose.sh", packages / "compose.sh")
    (packages / "common").mkdir()
    shutil.copyfile(PACKAGES / "common/check_layout.py", packages / "common/check_layout.py")
    shutil.copyfile(PACKAGES / "common/install_io.sh", packages / "common/install_io.sh")
    shutil.copyfile(PACKAGES / "common/runtime_cleanup.sh", packages / "common/runtime_cleanup.sh")
    # compose.sh stages the boot-timing collector for the unit; its absence here
    # aborted every compose run with "cannot stat common/boot_profile.sh".
    shutil.copyfile(PACKAGES / "common/boot_profile.sh", packages / "common/boot_profile.sh")
    shutil.copyfile(PACKAGES / "common/perf_snapshot.sh", packages / "common/perf_snapshot.sh")
    shutil.copyfile(PACKAGES / "common/combo_master.sh.in", packages / "common/combo_master.sh.in")
    # compose.sh derives the stage order and the dependency check from the registry.
    shutil.copyfile(PACKAGES / "common/components.sh", packages / "common/components.sh")
    bin_dir = root / "bin"
    bin_dir.mkdir()
    for name in ("sleep", "chsmack", "chown", "sync"):
        tool = bin_dir / name
        tool.write_text("#!/bin/sh\nexit 0\n")
        tool.chmod(0o755)
    beep = bin_dir / "dbus-send"
    beep.write_text('#!/bin/sh\nprintf "%s\\n" "$*" >> "$BEEPS"\nexit 0\n')
    beep.chmod(0o755)
    active_units = root / "active-units"
    active_units.write_text("".join(u + "\n" for u in UNITS))
    systemctl = bin_dir / "systemctl"
    systemctl.write_text('''#!/bin/sh
unit=""
for a in "$@"; do case "$a" in --*) ;; *) unit=$a ;; esac; done
grep -qx "$unit" "$ACTIVE_UNITS" 2>/dev/null && exit 0
exit 3
''')
    systemctl.chmod(0o755)
    (root / "runtime/combo/bin").mkdir(parents=True)
    (root / "runtime/combo/bin/dbus-send").symlink_to(beep)

    # Shared home-screen QML fixture (the skip check hashes exactly these).
    qml_dir = root / "qml"
    for name in QML:
        target = qml_dir / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(f"// fixture {name}\n")
    ledger = root / "ledger"

    # Construct minimal fixture payloads with production manifest verification.
    for name in ("battery", "wifi", "tweaks", "wifi1b"):
        out = packages / name / "out/usb"
        (out / "payload").mkdir(parents=True)
        (out / "backup").mkdir()
        (out / "payload/marker").write_text(name)
        (packages / name / "skip.map").write_text(
            f"payload/marker|{root / 'installed' / name / 'file'}\n")
        (packages / name / "skip.services").write_text(f"{name}-daemon.service\n")
        if name == "tweaks":
            qml = out / "payload/qml/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.battery_tile_wifi.qml"
            qml.parent.mkdir(parents=True)
            text = HELPERS
            for page in (1, 2, 3):
                text += "QMenuPageNoDrag{ }\n"
                for index, tile in enumerate(("battery", "wifi", "tweaks", "reboot")):
                    text += f'''{tile.capitalize()}Tile {{
 id: {tile}Tile{page}
  property var slot: root.firstEmptySlot({index})
  visible: slot !== null && slot !== undefined && slot.page === {page - 1}
 x: slot.index
 y: slot.index
 width: k_itemWidth
 height: k_itemHeight
}}
'''
            qml.write_text(text)
        dest = root / "installed" / name / "file"
        script = f'''#!/bin/sh
echo '{name}:MODE' >> "$ORDER"
if [ '{name}:MODE' = 'wifi:install' ]; then
    test -f "$USB_DIR/wifi.txt" || exit 7
fi
if [ '{name}' = wifi ] && [ MODE = install ]; then
    f="$TEST_QML_DIR/HomeScreen/QHMI_HomeScreenMain_Advanced.qml"
    rev="WIFI_REV_$(cat "$USB_DIR/payload/marker")"
    grep -q "$rev" "$f" 2>/dev/null || echo "// $rev" >> "$f"
fi
if [ '{name}' = tweaks ] && [ MODE = install ]; then
    f="$TEST_QML_DIR/HomeScreen/Screen_HomeScreen_AllMenus.qml"
    grep -q 'TWEAKS_MARK' "$f" 2>/dev/null || echo "// TWEAKS_MARK" >> "$f"
fi
if [ MODE = install ]; then
    mkdir -p "{dest.parent}"
    cp -f "$USB_DIR/payload/marker" "{dest}"
fi
status=OK
[ "${{FAIL_STAGE:-}}" != '{name}' ] || status=FAIL
[ "${{REBOOT_STAGE:-}}" != '{name}' ] || status=REBOOT_REQUIRED
[ -z "${{FAIL_EARLY:-}}" ] || exit 9
printf 'STUB_{name}\\nstatus=%s\\n' "$status" > "$USB_DIR/run_stuff_result.txt"
exit 0
'''
        for target, mode in (("run_stuff.sh", "install"), ("run_stuff_restore.sh", "restore")):
            (out / target).write_text(script.replace("MODE", mode))
        (out / "manifest.md5").write_text("".join(
            f"{hashlib.md5(p.read_bytes()).hexdigest()}  {p.relative_to(out)}\n"
            for p in sorted((out / "payload").rglob("*")) if p.is_file()))
    tree = root / "tree"
    tree.mkdir()
    (root / "proc").mkdir()
    (root / "run/wifi1b").mkdir(parents=True)
    (root / "run/wifi").mkdir(parents=True)
    (root / "etc/systemd/system").mkdir(parents=True)
    # The test checks the audible contract (beep lines + the log lines), so the
    # master must not be silenced; the sandbox gets a no-op aplay on COMBO_PATH
    # instead, which keeps the run quiet on a developer laptop without changing
    # what the script does.
    quiet_aplay = bin_dir / "aplay"
    quiet_aplay.write_text("#!/bin/sh\nexit 0\n")
    quiet_aplay.chmod(0o755)
    env = dict(os.environ, SCOURGE_SKIP_BUILD="1", COMBO_RW_DIR=str(root / "runtime/combo"),
               COMBO_RUNTIME_ROOT=str(root / "runtime"), COMBO_PATH=str(bin_dir) + ":/usr/bin:/bin",
               BEEPS=str(root / "beeps"), ORDER=str(root / "order"),
               ACTIVE_UNITS=str(active_units), TEST_QML_DIR=str(qml_dir),
               COMBO_QML_DIR=str(qml_dir), COMBO_LEDGER_DIR=str(ledger),
               COMBO_RUN_DIR=str(root / "run"),
               WIFI1B_SERVICE=str(root / "etc/systemd/system/wifi1b-daemon.service"),
               WIFI_SERVICE=str(root / "etc/systemd/system/wifi-daemon.service"),
               CLEANUP_WIFI_SERVICE=str(root / "etc/systemd/system/wifi-daemon.service"),
               CLEANUP_PROC_ROOT=str(root / "proc"),
               # The stage-skip matrix below predates the persistent already-applied
               # gate; opt out here and cover the gate in its own check after run 1.
               SCOURGE_REAPPLY="1",
               md5sum=shutil.which("md5sum") or "md5sum")
    subprocess.run(["sh", str(packages / "compose.sh"), str(tree), "wifi1b,tweaks,wifi,battery"], env=env, check=True, capture_output=True)
    master_text = (tree / "run_stuff.sh").read_text()
    assert 'STOPS_WIFI_BAKED="1"' in master_text
    # The launcher runs first (app host); its card is re-ensured after the stages.
    assert "ensure_launcher_card" in master_text, "the master lost the launcher card step"
    # A fresh install must restore first (reverse) and only then install.
    assert "clean|reinstall)" in master_text, "the master lost the clean-install mode"
    assert "ledger cleared" in master_text
    assert "launcher_card=status=" in master_text
    # A battery,tweaks-only bundle must leave a working WiFi app alone.
    tree_bt = root / "tree-bt"
    tree_bt.mkdir()
    subprocess.run(["sh", str(packages / "compose.sh"), str(tree_bt), "battery,tweaks"], env=env, check=True, capture_output=True)
    assert 'STOPS_WIFI_BAKED="0"' in (tree_bt / "run_stuff.sh").read_text()
    (tree / "wifi.txt").write_text("ssid=Fixture\npsk=fixture-key\n")
    stick = root / "stick"
    stick.mkdir()
    archive = stick / "appcombo.tar.gz"
    with tarfile.open(archive, "w:gz") as tar:
        for path in tree.iterdir():
            tar.add(path, arcname="./" + path.name)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    cleanup_source = packages / "common/runtime_cleanup.sh"
    cleanup_sha = hashlib.sha256(cleanup_source.read_bytes()).hexdigest()
    helper_text = cleanup_source.read_text()
    wrapper = stick / "run_stuff.sh"
    wrapper.write_text((PACKAGES / "flat_wrapper.sh").read_text()
                       .replace("@TARBALL_SHA256@", digest)
                       .replace("@RUNTIME_CLEANUP_SHA256@", cleanup_sha)
                       .replace("# @RUNTIME_CLEANUP_SHELL@", helper_text))
    assert "@RUNTIME_CLEANUP_SHELL@" not in wrapper.read_text()
    assert f'RUNTIME_CLEANUP_DIGEST="{cleanup_sha}"' in wrapper.read_text()
    assert not (stick / "runtime_cleanup.sh").exists()
    env["USB_DIR"] = str(stick)
    (root / 'runtime/battery').mkdir()
    (root / 'runtime/battery/result.txt').write_text('status=FAIL\nerror=historical\n')
    (root / 'runtime/battery/restore.log').write_text('historical restore\n')
    (root / 'runtime/battery/status.json').write_text('{"ok":true}\n')

    def beep_lines():
        # The fixture dbus-send stub logs EVERY call to its file, including the
        # AppHomeScreen terminate/launch of the single UI restart.  Count only the
        # micom beep method, otherwise a run that restarts the UI looks like an
        # extra beep pair (2026-11-24: 8 instead of 6 on the first run only).
        path = root / "beeps"
        if not path.exists():
            return []
        return [line for line in path.read_text().splitlines()
                if "com.lge.car.micom.audio.SetBeepPlay" in line]

    def run(extra=None):
        before = len(beep_lines())
        result = subprocess.run(["sh", str(wrapper)], env=dict(env, **(extra or {})),
                                capture_output=True, text=True)
        after = beep_lines()
        # One start tone plus the completion pattern: five on success, three on a
        # failure (a failed run must not sound like a good one).
        expected = 6 if result.returncode == 0 else 4
        assert len(after) - before == expected, (len(after) - before, expected, extra)
        combo_log = (stick / "combo.log").read_text()
        assert "beep: 1 tone(s)" in combo_log
        if result.returncode == 0:
            assert "beep: final five-tone completion signal" in combo_log
        else:
            assert "beep: three-tone failure signal" in combo_log
        report = (stick / "run_stuff_result.txt").read_text()
        assert ("completion_beeps=5" if result.returncode == 0
                else "completion_beeps=3") in report, report
        return result

    def order():
        return (root / "order").read_text().splitlines()

    def stage_status(name):
        return (stick / f"{name}_result.txt").read_text()

    # 1. First run: every stage installs.
    assert run().returncode == 0
    assert order() == ["battery:install", "wifi:install", "tweaks:install", "wifi1b:install"]
    for name in ("battery", "wifi", "tweaks", "wifi1b"):
        assert f"STUB_{name}" in stage_status(name)
    assert (stick / "combo.log").exists()
    assert (stick / "combo.log").read_text().count("stage battery exit=0") == 1
    assert "status=OK" in (stick / "wrapper_result.txt").read_text()
    assert 'status=OK' in (stick / 'battery_result.txt').read_text(), 'historical runtime result overwrote current result'
    assert not (stick / 'battery_restore.log').exists()
    assert not (stick / 'battery_status.json').exists()
    # status.json carries cleartext psk/carplay_psk fields; it must never be
    # exported to the stick, even as a runtime snapshot.
    assert not (stick / 'runtime_snapshot_battery_status.json').exists()
    assert 'status=OK' in (stick / 'wifi1b_result.txt').read_text()

    # 2. A left-in stick with the same payload and inputs exits before any stage.
    gate_env = dict(env)
    gate_env.pop("SCOURGE_REAPPLY", None)
    beeps_before_gate = len(beep_lines())
    gate = subprocess.run(["sh", str(wrapper)], env=gate_env, capture_output=True, text=True)
    assert gate.returncode == 0
    assert "status=ALREADY_APPLIED" in (stick / "run_stuff_result.txt").read_text()
    assert len(beep_lines()) == beeps_before_gate, "already-applied run must stay silent"

    # 3. Identical bundle re-run with the test override: every stage is skipped.
    marker_md5 = hashlib.md5((root / "installed/wifi/file").read_bytes()).hexdigest()
    qml_before = {n: (qml_dir / n).read_bytes() for n in QML}
    assert run().returncode == 0
    assert order() == ["battery:install", "wifi:install", "tweaks:install", "wifi1b:install"]
    for name in ("battery", "wifi", "tweaks", "wifi1b"):
        assert "status=SKIPPED" in stage_status(name), (name, stage_status(name))
    assert "status=OK" in (stick / "wrapper_result.txt").read_text()
    assert {n: (qml_dir / n).read_bytes() for n in QML} == qml_before
    assert 'stage_wifi1b=status=SKIPPED' in (stick / 'run_stuff_result.txt').read_text()

    # 3. One corrupted installed file: only that stage reinstalls.
    (root / "installed/battery/file").write_text("corrupted")
    assert run().returncode == 0
    assert order()[-1] == "battery:install"
    assert "status=OK" in stage_status("battery")
    assert "status=SKIPPED" in stage_status("wifi")
    assert hashlib.md5((root / "installed/wifi/file").read_bytes()).hexdigest() == marker_md5

    # 4. A changed WiFi payload: battery stays skipped, the QML layers after
    #    the change are rebuilt (the shared QML changed).
    (packages / "wifi/out/usb/payload/marker").write_text("wifi2")
    (packages / "wifi/out/usb/manifest.md5").write_text("".join(
        f"{hashlib.md5(p.read_bytes()).hexdigest()}  {p.relative_to(packages / 'wifi/out/usb')}\n"
        for p in sorted((packages / "wifi/out/usb/payload").rglob("*")) if p.is_file()))
    # Rebuild the stick archive from the same tree (the changed payload is the
    # package source; the combo tree is staged again by the composer).
    subprocess.run(["sh", str(packages / "compose.sh"), str(tree), "wifi1b,tweaks,wifi,battery"],
                   env=env, check=True, capture_output=True)
    with tarfile.open(archive, "w:gz") as tar:
        for path in tree.iterdir():
            tar.add(path, arcname="./" + path.name)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    wrapper.write_text((PACKAGES / "flat_wrapper.sh").read_text()
                       .replace("@TARBALL_SHA256@", digest)
                       .replace("@RUNTIME_CLEANUP_SHA256@", cleanup_sha)
                       .replace("# @RUNTIME_CLEANUP_SHELL@", helper_text))
    assert "@RUNTIME_CLEANUP_SHELL@" not in wrapper.read_text()
    assert run().returncode == 0
    tail = order()[-3:]
    assert tail[0].startswith("wifi:install"), tail
    assert [n for n in tail[1:]] == ["tweaks:install", "wifi1b:install"], tail
    assert order().count("battery:install") == 2, order()

    # 5. A stopped service forces that stage to reinstall; the rest skip.
    lines = [u for u in active_units.read_text().splitlines() if u != "tweaks-daemon.service"]
    active_units.write_text("".join(u + "\n" for u in lines))
    before = len(order())
    assert run().returncode == 0
    tail = order()[before:]
    assert tail == ["tweaks:install"], tail
    assert "status=OK" in stage_status("tweaks")
    assert "status=SKIPPED" in stage_status("wifi1b")
    active_units.write_text("".join(u + "\n" for u in UNITS))

    # 6. Restore clears the install ledger and runs in reverse order.
    (root / "order").write_text("")
    (stick / "RESTORE").touch()
    assert run().returncode == 0
    assert order() == ["wifi1b:restore", "tweaks:restore", "wifi:restore", "battery:restore"]
    assert not ledger.exists(), "restore must invalidate the install ledger"
    (stick / "RESTORE").unlink()

    # 7. After restore the same bundle must reinstall everything.
    (root / "order").write_text("")
    assert run().returncode == 0
    assert order() == ["battery:install", "wifi:install", "tweaks:install", "wifi1b:install"]

    # A failed restore stage must not block the remaining apps.
    (root / "order").write_text("")
    (stick / "RESTORE").touch()
    failed_restore = run({"FAIL_STAGE": "wifi"})
    assert failed_restore.returncode != 0
    assert order() == ["wifi1b:restore", "tweaks:restore", "wifi:restore", "battery:restore"]
    (stick / "RESTORE").unlink()

    # rc=0 plus status=FAIL must not be called success, and skipping must not
    # mask a stage that actually has to run.
    shutil.rmtree(ledger, ignore_errors=True)
    failed = run({"FAIL_STAGE": "wifi"})
    assert failed.returncode != 0
    assert "status=FAIL" in (stick / "wrapper_result.txt").read_text()
    assert "ui_restart=" in (stick / "run_stuff_result.txt").read_text()
    assert (root / 'order').read_text().splitlines()[-1] == 'wifi:install', 'dependent stage ran after failure'
    # A shared preflight failure must not execute any stage, even a stub.
    shutil.rmtree(ledger, ignore_errors=True)
    before_order = (root / 'order').read_bytes()
    invalid_mounts = root / 'invalid-mounts'
    invalid_mounts.write_text('/dev/root /other ext4 rw 0 0\n')
    before_blocked_beeps = len(beep_lines())
    blocked = subprocess.run(['sh', str(wrapper)], env=dict(env, INSTALL_IO_MOUNTS=str(invalid_mounts)), capture_output=True)
    assert blocked.returncode != 0 and (root / 'order').read_bytes() == before_order
    # A blocked preflight is a failure: three tones, and the result says so.
    assert len(beep_lines()) - before_blocked_beeps == 4
    assert "completion_beeps=3" in (stick / "run_stuff_result.txt").read_text()
    assert 'preflight=status=FAIL error=root_mount_detection' in (stick / 'run_stuff_result.txt').read_text()
    # A stage that dies before writing a result must not leave the previous
    # run's per-stage result looking current on the stick.
    shutil.rmtree(ledger, ignore_errors=True)
    (stick / "wifi_result.txt").write_text('status=OK\n')
    dead = run({"FAIL_EARLY": "wifi"})
    assert dead.returncode != 0
    assert not (stick / "wifi_result.txt").exists()
    assert "status=missing" in (stick / "run_stuff_result.txt").read_text()
    # rc=0 with status=REBOOT_REQUIRED is a successful stage (the WiFi
    # installer reports it when the UI restart is not verified on the spot).
    shutil.rmtree(ledger, ignore_errors=True)
    ok = run({"REBOOT_STAGE": "wifi"})
    assert ok.returncode == 0
    assert "stage_wifi=status=REBOOT_REQUIRED rc=0" in (stick / "run_stuff_result.txt").read_text()
    assert "status=OK" in (stick / "wrapper_result.txt").read_text()
    # A tarball-only replacement is rejected before executing any stage.
    before = (root / "order").read_bytes()
    archive.write_bytes(archive.read_bytes() + b"corrupt")
    assert subprocess.run(["sh", str(wrapper)], env=env, capture_output=True).returncode != 0
    assert (root / "order").read_bytes() == before
print("PASS: real combo/wrapper order, credentials, per-stage results, beeps, reverse restore, false-success rejection, stale-result cleanup, REBOOT_REQUIRED, archive binding, unchanged-stage skip and revalidation")
