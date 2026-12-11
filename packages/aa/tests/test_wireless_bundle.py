#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Offline tests for Wireless AA bundle integrity and script syntax."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from tools.aa import build_wireless_bundle as bundle  # noqa: E402


def make_test_bundle(root: Path) -> Path:
    root.mkdir()
    hashes = {}
    for name in bundle.ARTIFACT_NAMES:
        data = ("test artifact: " + name + "\n").encode()
        (root / name).write_bytes(data)
        hashes[name] = hashlib.sha256(data).hexdigest()
    metadata = {"schema": bundle.BUNDLE_SCHEMA, "validation": "WIP_NOT_CAR_VALIDATED", "upstream_source": {"repository": bundle.UPSTREAM_REPOSITORY, "commit": bundle.UPSTREAM_PIN, "local_patch": bundle.LOCAL_PATCH}, "stock_inputs": {relative: {"sha256": digest} for relative, digest in bundle.PINNED_STOCK.items()}, "artifacts": hashes}
    (root / "bundle.json").write_text(json.dumps(metadata), encoding="utf-8")
    included = sorted((*bundle.ARTIFACT_NAMES, "bundle.json"))
    lines = []
    for name in included:
        lines.append(f"{bundle.sha256_file(root / name)}  {name}\n")
    (root / "SHA256SUMS").write_text("".join(lines), encoding="ascii")
    return root


class WirelessBundleTests(unittest.TestCase):
    def test_valid_bundle_verifies(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = make_test_bundle(Path(temp) / "bundle")
            manifest = bundle.verify_bundle(path)
            self.assertEqual(manifest["validation"], "WIP_NOT_CAR_VALIDATED")

    def test_upstream_provenance_mismatch_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = make_test_bundle(Path(temp) / "bundle")
            manifest = json.loads((path / "bundle.json").read_text(encoding="utf-8"))
            manifest["upstream_source"]["commit"] = "0" * 40
            (path / "bundle.json").write_text(json.dumps(manifest), encoding="utf-8")
            with self.assertRaisesRegex(bundle.BundleError, "upstream source provenance"):
                bundle.verify_bundle(path)

    def test_tampered_artifact_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = make_test_bundle(Path(temp) / "bundle")
            with (path / "aa_native_relay.target").open("ab") as stream:
                stream.write(b"tamper")
            with self.assertRaises(bundle.BundleError):
                bundle.verify_bundle(path)

    def test_hash_sum_tampering_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            path = make_test_bundle(Path(temp) / "bundle")
            (path / "SHA256SUMS").write_text("0" * 64 + "  bundle.json\n", encoding="ascii")
            with self.assertRaises(bundle.BundleError):
                bundle.verify_bundle(path)

    def test_stock_rootfs_mismatch_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            rootfs = Path(temp) / "rootfs"
            for relative in bundle.PINNED_STOCK:
                path = rootfs / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b"not the pinned OEM file")
            with self.assertRaisesRegex(bundle.BundleError, "hash gate failed"):
                bundle.stock_hashes(rootfs)

    def test_reference_rootfs_mismatch_fails_before_build(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            stock = Path(temp) / "factory-rootfs"
            reference = Path(temp) / "reference-rootfs"
            stock.mkdir()
            reference.mkdir()
            output = Path(temp) / "bundle"
            with mock.patch.object(bundle, "stock_hashes", side_effect=[{"one": "a"}, {"one": "b"}]):
                with self.assertRaisesRegex(bundle.BundleError, "original-repository reference"):
                    bundle.build_bundle(stock, reference, output)
            self.assertFalse(output.exists())

    def test_artifact_path_traversal_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            with self.assertRaises(bundle.BundleError):
                bundle.safe_artifact_path(Path(temp), "../outside")

    def test_deploy_scripts_parse_without_running(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        keepalive = ROOT / "tools/aa/wireless_aa_keepalive.sh"
        host = ROOT / "tools/aa/deploy_wireless_hu.sh"
        subprocess.run(["sh", "-n", str(runtime)], check=True)
        subprocess.run(["sh", "-n", str(keepalive)], check=True)
        subprocess.run(["bash", "-n", str(host)], check=True)
        keepalive_text = keepalive.read_text(encoding="utf-8")
        self.assertIn("ListenSPP", keepalive_text)
        self.assertIn("--print-reply", keepalive_text)
        self.assertIn("setConnectableAttribute", keepalive_text)
        self.assertIn("scourge-aa-vbtd-spp-test.service", keepalive_text)
        self.assertNotIn("/aa_spp_bridge", keepalive_text)
        subprocess.run([sys.executable, "-m", "py_compile", str(ROOT / "tools/aa/build_wireless_bundle.py")], check=True)
        host_gate = subprocess.run(
            ["bash", str(host), "install", "--host", "localhost", "--user", "root", "--port", "22"],
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(host_gate.returncode, 0)
        self.assertIn("--allow-wip", host_gate.stderr)
        hu_gate = subprocess.run(["sh", str(runtime), "install"], capture_output=True, text=True)
        self.assertNotEqual(hu_gate.returncode, 0)
        self.assertIn("--apply-experimental", hu_gate.stderr)
        runtime_text = runtime.read_text(encoding="utf-8")
        self.assertIn("/run/scourge-aa-keepalive-ready", runtime_text)
        self.assertIn("/tmp/scourge-aa-wpp-status", runtime_text)
        self.assertIn('[ "$ready_pid" = "$registered_pid" ]', runtime_text)
        self.assertEqual(runtime_text.count("wait_spp_ready || fail"), 2)
        self.assertNotRegex(runtime_text, r"systemctl (start|stop|restart) ApplicationLauncher")
        self.assertIn("request.terminate int32:110", runtime_text)
        self.assertIn("request.launch int32:110 string:AppProjection", runtime_text)

    def test_restore_failure_returns_when_called_by_rollback(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = '''
        stop_test_units() { :; }
        service_active() { return 1; }
        read_bus() { return 1; }
        stop_spp_listener() { :; }
        projection_stop() { echo targeted_stop; }
        mount_present() { return 0; }
        systemctl() { return 0; }
        umount() { echo unmount_attempt; return 1; }
        sleep() { :; }
        rm() { echo unexpected_cleanup; }
        restore_runtime || echo restore_failed
        '''
        result = subprocess.run(["sh", "-c", functions + stub, str(runtime), "status"],
                                capture_output=True, text=True, check=True)
        self.assertEqual(result.stdout.splitlines(), ["targeted_stop"] + ["unmount_attempt"] * 5 + ["restore_failed"])
        self.assertIn("candidate library bind mount is busy", result.stderr)

    def test_normal_unmount_retries_a_transient_busy_mount(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = '''
        attempts=0
        mount_present() { return 0; }
        sleep() { [ "$1" = 1 ]; }
        umount() {
            [ "$#" = 1 ] && [ "$1" = "$LIB" ] || exit 99
            attempts=$((attempts+1))
            [ "$attempts" = 2 ]
        }
        unmount_candidate
        echo "attempts=$attempts"
        '''
        result = subprocess.run(["sh", "-c", functions + stub, str(runtime), "status"],
                                capture_output=True, text=True, check=True)
        self.assertEqual(result.stdout.strip(), "attempts=2")

    def test_apphook_summary_uses_trial_offset_and_hides_payload(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "hook.log"
            def record(flags, payload):
                return b"H\x00" + bytes([flags]) + payload.ljust(61, b"\x00")
            previous = b"IEP" + record(0xff, b"prior trial")
            current = b"IEP" + record(1, b"test-private") + record(0x9b, b"test-private") + b"H"
            path.write_bytes(previous + current)
            result = subprocess.run(
                ["sh", "-c", functions + '\nAPPHOOK_LOG=$1; apphook_offset=$2; report_apphook_trial',
                 str(runtime), "status", str(path), str(len(previous))],
                capture_output=True, text=True, check=True,
            )
            self.assertIn("apphook_trial_init=1 enabled=1 patched=1", result.stdout)
            self.assertIn("apphook_trial_calls=2 main_thread=2 past_delay=1 gate_seen=1 start_calls=1 interface_returned=1 incomplete=1 unknown=0", result.stdout)
            self.assertNotIn("test-private", result.stdout + result.stderr)
            self.assertNotIn("prior trial", result.stdout + result.stderr)

    def test_status_distinguishes_stale_boot_from_current(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = '\nSTATE_FILE=$1; current_boot_id() { echo current; }; report_install_state'
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "install.state"
            for marker, expected in ((None, "absent"), ("", "unknown"),
                                     ("current", "current"), ("old", "stale_after_reboot")):
                if marker is not None:
                    path.write_text("state_version=1\n" + (f"boot_id={marker}\n" if marker else ""))
                result = subprocess.run(["sh", "-c", functions + stub, str(runtime), "status", str(path)],
                                        capture_output=True, text=True, check=True)
                lines = ["install_state=absent"] if marker is None else ["install_state=present", "autostart=disabled", f"install_boot={expected}"]
                self.assertEqual(result.stdout.splitlines(), lines)

    def test_listener_wait_accepts_late_start_but_stops_if_projection_exits(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = '''
        probes=0
        tcp_listener() { probes=$((probes+1)); [ "$1" = 149E ] && [ "$probes" -eq 7 ]; }
        pidof() { [ "$1" = AppProjection ] && [ "$probes" -lt "$exit_at" ]; }
        sleep() { :; }
        if wait_projection_listener; then echo ready; else echo stopped; fi
        echo "probes=$probes"
        '''
        for exit_at, expected in ((8, "ready\nprobes=7\n"), (3, "stopped\nprobes=3\n")):
            result = subprocess.run(["sh", "-c", functions + f"\nexit_at={exit_at}\n" + stub,
                                     str(runtime), "status"], capture_output=True, text=True, check=True)
            self.assertEqual(result.stdout, expected)

    def test_startup_wait_lets_the_guard_elapse_and_stops_if_projection_exits(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = '''
        sleeps=0
        pidof() { [ "$1" = AppProjection ] && [ "$sleeps" -lt "$exit_at" ]; }
        sleep() { sleeps=$((sleeps+1)); }
        if wait_projection_startup; then echo ready; else echo stopped; fi
        echo "sleeps=$sleeps"
        '''
        for exit_at, expected in ((99, "ready\nsleeps=7\n"), (3, "stopped\nsleeps=3\n")):
            result = subprocess.run(["sh", "-c", functions + f"\nexit_at={exit_at}\n" + stub,
                                     str(runtime), "status"], capture_output=True, text=True, check=True)
            self.assertEqual(result.stdout, expected)

    def test_runtime_firewall_install_and_cleanup(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        # Do not touch the host firewall or its offline-mode file.
        stub = r'''
        exec 3>&1
        aa_firewall_policy_ok() { :; }
        aa_iptables() {
            printf '%s\n' "$*" >&3
            case "$*" in
                '-A SCOURGE_AA_WIP -i wlan0 -j ACCEPT') [ "$partial" = 0 ];;
                '-C SCOURGE_AA_WIP -i wlan0 -j ACCEPT'|'-C INPUT -p tcp --dport 5277 -j SCOURGE_AA_WIP')
                    [ "$partial" = 0 ];;
            esac
        }
        if [ "$partial" = 1 ]; then
            if aa_firewall_open; then exit 99; fi
        else
            aa_firewall_open
        fi
        aa_firewall_close
        '''
        create = "-N SCOURGE_AA_WIP"
        local = "SCOURGE_AA_WIP -i lo -j ACCEPT"
        wifi = "SCOURGE_AA_WIP -i wlan0 -j ACCEPT"
        jump = "INPUT -p tcp --dport 5277 -j SCOURGE_AA_WIP"
        for partial in (0, 1):
            with self.subTest(partial=partial):
                result = subprocess.run(
                    ["sh", "-c", functions + f"\npartial={partial}\n" + stub,
                     str(runtime), "status"],
                    capture_output=True, text=True, check=True,
                )
                expected = [create, "-A " + local, "-A " + wifi]
                if not partial:
                    expected += ["-I INPUT 1 -p tcp --dport 5277 -j SCOURGE_AA_WIP",
                                 "-C " + jump, "-C " + local, "-C " + wifi]
                expected += ["-S INPUT", "-S SCOURGE_AA_WIP", "-C " + jump]
                if not partial:
                    expected += ["-D " + jump]
                expected += ["-C " + local, "-D " + local, "-C " + wifi]
                if not partial:
                    expected += ["-D " + wifi]
                expected += ["-X SCOURGE_AA_WIP"]
                self.assertEqual(result.stdout.splitlines(), expected)


    def test_autostart_unit_is_written_inside_a_remount_window(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = r'''
        exec 3>&1
        STATE_DIR=$1 BUNDLE_DIR=/rw_data/aa/wireless-aa-bundle
        AUTOSTART_UNIT=$1/autostart.service AUTOSTART_LINK=$1/wants/autostart.service
        root_state=ro
        root_options() { echo "$root_state"; }
        mount() {
            case "$*" in *remount,rw*) root_state=rw;; *remount,ro*) root_state=ro;; esac
            printf 'mount %s\n' "$*" >&3
        }
        sync() { :; }
        systemctl() { printf 'systemctl %s\n' "$*" >&3; return 0; }
        write_autostart_unit
        printf 'final_root=%s\n' "$root_state"
        '''
        with tempfile.TemporaryDirectory() as temp_dir:
            result = subprocess.run(["sh", "-c", functions + stub, str(runtime), "status", temp_dir],
                                    capture_output=True, text=True, check=True)
            self.assertEqual(result.stdout.splitlines(), [
                "mount -o remount,rw /",
                "systemctl daemon-reload",
                "mount -o remount,ro /",
                "systemctl is-enabled scourge-aa-autostart.service",
                "final_root=ro",
            ])
            self.assertTrue((Path(temp_dir) / "autostart.service").exists())
            self.assertEqual((Path(temp_dir) / "wants" / "autostart.service").readlink(),
                             Path(temp_dir) / "autostart.service")

    def test_boot_skips_a_current_state_and_installs_after_a_stale_one(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = r'''
        STATE_FILE=$1 STATE_DIR=$2
        current_boot_id() { echo live; }
        service_active() { return 0; }
        iw() { printf '\ttype AP\n'; }
        sleep() { :; }
        install_runtime() { echo "install_called=$*"; return 1; }
        restore_runtime() { echo restore_called; return 0; }
        read_state() { AUTOSTART_ENABLED=1; }
        if start_boot_runtime; then echo rc=0; else echo rc=$?; fi
        '''
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "install.state"
            for boot, expected in (("live", ["rc=0"]),
                                   ("old", ["install_called=--apply-experimental --enable-autostart",
                                            "restore_called", "rc=1"])):
                path.write_text(f"state_version=1\nboot_id={boot}\n")
                log = Path(temp_dir) / "autostart.log"
                log.unlink(missing_ok=True)
                result = subprocess.run(["sh", "-c", functions + stub, str(runtime), "status",
                                         str(path), temp_dir],
                                        capture_output=True, text=True, check=True)
                self.assertEqual(result.stdout.splitlines(), expected, boot)
                recorded = log.read_text()
                if boot == "live":
                    self.assertIn("boot_runtime_already_installed", recorded)
                else:
                    self.assertIn("boot_failed", recorded)
                    self.assertIn("boot_recovered_stock", recorded)

    def test_state_is_stale_only_across_boots(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = r'''
        STATE_FILE=$1
        current_boot_id() { echo live; }
        if state_is_stale; then echo stale; else echo current; fi
        '''
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "install.state"
            for body, expected in (("state_version=1\nboot_id=live\n", "current\n"),
                                   ("state_version=1\nboot_id=old\n", "stale\n"),
                                   ("state_version=1\n", "current\n")):
                path.write_text(body)
                result = subprocess.run(["sh", "-c", functions + stub, str(runtime), "status", str(path)],
                                        capture_output=True, text=True, check=True)
                self.assertEqual(result.stdout, expected, body)


    def test_projection_start_freezes_only_candidate_process(self) -> None:
        runtime = ROOT / "tools/aa/wireless_hu_runtime.sh"
        functions, _ = runtime.read_text(encoding="utf-8").rsplit('\ncase "$MODE" in\n', 1)
        stub = r'''
        KILL_LOG=$1
        mount_present() { [ "$1" = "$LIB" ] && [ "$CANDIDATE" = 1 ]; }
        projection_request() { :; }
        kill() { printf 'kill %s\n' "$*" >>"$KILL_LOG"; }
        sleep() { :; }
        calls=0
        pidof() {
            calls=$((calls + 1))
            if [ "$calls" -eq 1 ]; then return 1; fi
            printf '4242\n'
        }
        stopped_projection_pid=
        if projection_start; then echo started; else echo failed; fi
        '''
        with tempfile.TemporaryDirectory() as temp_dir:
            kill_log = Path(temp_dir) / "kill.log"
            for candidate, expected in ((1, ["kill -STOP 4242", "kill -CONT 4242"]), (0, [])):
                kill_log.write_text("")
                result = subprocess.run(
                    ["sh", "-c", functions + f"\nCANDIDATE={candidate}\n" + stub,
                     str(runtime), "status", str(kill_log)],
                    capture_output=True, text=True, check=True)
                self.assertEqual(result.stdout, "started\n", (candidate, result.stderr))
                self.assertEqual(kill_log.read_text().splitlines(), expected, candidate)


if __name__ == "__main__":
    unittest.main()
