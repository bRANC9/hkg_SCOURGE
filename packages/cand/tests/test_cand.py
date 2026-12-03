#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Host tests for cand (the CAN bus owner) and can_decode (the decode table).

The live path needs a CAN interface, which the host does not have, so the
tests exercise the two things that actually decide whether a page shows a
right or a wrong number:

  1. --replay feeds a frame dump through the real decode + JSON path, so the
     offsets, scales, staleness and "absent is not zero" rules are testable.
  2. a daemon started with --iface none must still answer /health and /can
     with ok=false, and must refuse to transmit.

Run:  python3 -m unittest packages/cand/tests/test_cand.py
"""
import json
import socket
import subprocess
import tempfile
import time
import unittest
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / "packages" / "cand" / "src"
FIXTURES = ROOT / "packages" / "cand" / "tests" / "fixtures"


def build(dest: Path) -> None:
    subprocess.run(
        ["cc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-o", str(dest),
         str(SRC / "cand.c"), str(SRC / "can_decode.c")],
        check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )


class CandReplay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "cand"
        build(cls.bin)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_cand(self, frames: str, *args) -> dict:
        path = Path(self.tmp.name) / "frames.txt"
        path.write_text(frames)
        r = subprocess.run([str(self.bin), "--replay", str(path), *args],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        return json.loads(r.stdout.decode())

    def test_known_frames_decode_to_physical_values(self):
        doc = self.run_cand((FIXTURES / "parked_cable.txt").read_text(), "--at", "460")
        sig = doc["signals"]
        self.assertEqual(sig["batt.soc_pct"]["v"], 62.5)          # 0x7D / 2
        self.assertEqual(sig["batt.min_temp_c"]["v"], -9)         # 0xF7 signed
        self.assertEqual(sig["chrg.cable_state"]["text"], "connected")
        self.assertEqual(sig["chrg.charging_state"]["text"], "charging")
        self.assertEqual(sig["door.charge_state"]["text"], "open")
        self.assertEqual(sig["batt.conditioning"]["raw"], 2)      # (b5 >> 6) & 3
        self.assertEqual(sig["vcu.gear_pos"]["raw"], 2)           # b4 & 0xF

    def test_absent_frame_is_absent_not_zero(self):
        # Only 0x2FC on the bus: every other signal must be missing.
        doc = self.run_cand("@0 2FC 00 00 00 00 00 00 00 64\n", "--at", "50")
        self.assertIn("batt.soc_pct", doc["signals"])
        self.assertNotIn("chrg.charging_state", doc["signals"])
        self.assertNotIn("door.charge_state", doc["signals"])

    def test_truncated_frame_does_not_wipe_the_good_one(self):
        # One 3-byte 0x2FC on the bus must not blank the 8-byte decode.
        doc = self.run_cand("@0 2FC 00 00 F5 00 00 00 00 64\n@10 2FC 00 00\n",
                            "--at", "20")
        self.assertEqual(doc["signals"]["batt.min_temp_c"]["v"], -11)
        self.assertEqual(doc["signals"]["batt.soc_pct"]["v"], 50.0)
        self.assertEqual(doc["frames"]["2FC"]["dlc"], 8)

    def test_staleness_is_reported_per_signal(self):
        frames = "@0 2FC 00 00 05 00 00 00 00 64\n@1200 3AA 00 00 00 00 0A 00 00 00\n"
        doc = self.run_cand(frames, "--at", "1500", "--stale-ms", "1000")
        self.assertTrue(doc["signals"]["batt.soc_pct"]["stale"])
        self.assertFalse(doc["signals"]["door.charge_state"]["stale"])
        self.assertGreaterEqual(doc["signals"]["batt.soc_pct"]["age_ms"], 1500)

    def test_idmap_names_known_frames_and_marks_the_rest_unknown(self):
        doc = self.run_cand("@0 2FC 00 00 05 00 00 00 00 64\n@10 7E4 02 10 03\n",
                            "--mode", "ids")
        rows = {row["id"]: row for row in doc["frames"]}
        self.assertTrue(rows["2FC"]["decoded"])
        self.assertIn("BMS_10", rows["2FC"]["name"])
        self.assertFalse(rows["7E4"]["decoded"])
        self.assertEqual(rows["7E4"]["name"], "UNKNOWN")
        self.assertEqual(doc["unknown"], 1)

    def test_external_dbc_rows_are_candidate_guesses(self):
        frames = (
            "@0 435 00 00 00 00 00 00 00 2A\n"
            "@10 65 00 00 00 00 00 34 12 00\n"
            "@20 7CE 00 00 00 00 00 00 00 00\n"
        )
        doc = self.run_cand(frames, "--at", "30")
        speed = doc["signals"]["candidate.speed_kph_435"]
        self.assertEqual(speed["v"], 42)
        self.assertTrue(speed["guess"])
        self.assertIn("DBC", speed["src"])
        brake = doc["signals"]["candidate.brake_pedal_raw"]
        self.assertEqual(brake["raw"], 0x1234)
        self.assertTrue(brake["guess"])
        # The public DBC's dashboard odometer layout is out of bounds for DLC8;
        # keep this named frame raw and never invent a numeric km value.
        self.assertNotIn("veh.odometer_km", doc["signals"])
        self.assertIn("DASHBOARD Odometer", doc["frames"]["7CE"]["name"])

    def test_unvalidated_odometer_stays_raw_not_a_physical_value(self):
        # The old guessed uint32 layout displayed 603,979,776 km on a car whose
        # cluster showed 175,679 km. Until a paired raw capture validates the
        # offset/order/scale, show the frame bytes but do not claim a number.
        doc = self.run_cand("@0 226 01 02 03 04 05 06 07 08\n", "--at", "0")
        self.assertNotIn("veh.odometer_km", doc["signals"])
        self.assertEqual(doc["frames"]["226"]["data"], "01 02 03 04 05 06 07 08")

    def test_schema_is_the_contract_the_pages_read(self):
        doc = self.run_cand("", "--mode", "schema")
        names = [s["name"] for s in doc["signals"]]
        self.assertEqual(len(names), len(set(names)), "signal keys must be unique")
        frames = {f["id"] for f in doc["frames"]}
        for sig in doc["signals"]:
            self.assertIn(sig["frame"], frames, sig["name"])
        # The on-car layouts the battery daemon already acts on are not guesses.
        by_name = {s["name"]: s for s in doc["signals"]}
        self.assertFalse(by_name["batt.min_temp_c"]["guess"])
        self.assertFalse(by_name["batt.soc_pct"]["guess"])
        self.assertTrue(by_name["veh.speed_kph"]["guess"])

    def test_replay_is_deterministic(self):
        text = (FIXTURES / "parked_cable.txt").read_text()
        first = subprocess.run([str(self.bin), "--replay",
                                str(FIXTURES / "parked_cable.txt"), "--at", "460"],
                               stdout=subprocess.PIPE, check=True).stdout
        second = subprocess.run([str(self.bin), "--replay",
                                 str(FIXTURES / "parked_cable.txt"), "--at", "460"],
                                stdout=subprocess.PIPE, check=True).stdout
        self.assertEqual(first, second)
        self.assertGreater(len(text), 0)

    def test_usage_error_is_not_a_silent_success(self):
        r = subprocess.run([str(self.bin), "--nonsense"],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(r.returncode, 2)
        self.assertIn(b"usage:", r.stderr)


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class CandHttp(unittest.TestCase):
    """The daemon must degrade honestly with no bus, and never transmit."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "cand"
        build(cls.bin)
        cls.port = free_port()
        cls.base = f"http://127.0.0.1:{cls.port}"
        cls.status_file = Path(cls.tmp.name) / "can.json"
        cls.proc = subprocess.Popen(
            [str(cls.bin), "--iface", "none", "--port", str(cls.port),
             "--status-file", str(cls.status_file)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        deadline = time.time() + 10
        while time.time() < deadline:
            try:
                with urllib.request.urlopen(cls.base + "/health", timeout=1) as r:
                    if r.status == 200:
                        return
            except Exception:
                time.sleep(0.05)
        cls.proc.kill()
        raise AssertionError("cand never answered /health")

    @classmethod
    def tearDownClass(cls):
        cls.proc.terminate()
        try:
            cls.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            cls.proc.kill()
        cls.tmp.cleanup()

    def get(self, path):
        with urllib.request.urlopen(self.base + path, timeout=2) as r:
            return json.loads(r.read().decode())

    def test_health_and_empty_snapshot(self):
        self.assertTrue(self.get("/health")["ok"])
        doc = self.get("/can")
        self.assertFalse(doc["ok"])              # no frames = not ok
        self.assertEqual(doc["frames_total"], 0)
        self.assertEqual(doc["signals"], {})
        self.assertTrue(self.get("/status")["rx_only"])

    def test_transmit_is_off_by_default(self):
        req = urllib.request.Request(self.base + "/can/tx?id=0C7&data=01",
                                     data=b"1", method="POST")
        with self.assertRaises(urllib.error.HTTPError) as ctx:
            urllib.request.urlopen(req, timeout=2)
        self.assertEqual(ctx.exception.code, 403)
        body = json.loads(ctx.exception.read().decode())
        self.assertIn("transmit disabled", body["error"])
        self.assertTrue(self.get("/status")["tx"]["enabled"] is False)

    def test_only_the_gateway_write_path_is_served(self):
        req = urllib.request.Request(self.base + "/start", data=b"1",
                                     method="POST")
        with self.assertRaises(urllib.error.HTTPError) as ctx:
            urllib.request.urlopen(req, timeout=2)
        self.assertEqual(ctx.exception.code, 405)
        body = json.loads(ctx.exception.read().decode())
        self.assertIn("/can/tx", body["error"])

    def test_schema_and_ids_still_answer(self):
        self.assertTrue(self.get("/can/schema")["signals"])
        self.assertEqual(self.get("/can/ids")["ids"], 0)

    def test_status_file_exists_for_the_qml_fallback(self):
        deadline = time.time() + 3
        while time.time() < deadline and not self.status_file.exists():
            time.sleep(0.1)
        self.assertTrue(self.status_file.exists())


class PortCollision(unittest.TestCase):
    """cand shipped on 8091, which the Tweaks daemon owns.

    On the car that is not a cosmetic clash: cand could not bind, its HTTP
    surface never came up, and the service went into a restart loop while the
    UI was loading.  A port is a cross-package contract here, so it is checked
    instead of documented.
    """

    def daemon_ports(self):
        import re
        ports = {}
        for src in sorted((ROOT / "packages").glob("*/src/*.c")):
            text = src.read_text(errors="replace")
            for m in re.finditer(r"#define\s+\w*(?:DEFAULT_)?\w*PORT\w*\s+(\d{4})\b", text):
                ports.setdefault(m.group(1), set()).add(src.parts[-3])
        return ports

    def test_no_two_daemons_share_a_default_port(self):
        ports = self.daemon_ports()
        clashes = {p: sorted(v) for p, v in ports.items() if len(v) > 1}
        self.assertFalse(clashes, "default port shared by two packages: %s" % clashes)

    def test_cand_is_on_its_own_port_everywhere(self):
        import re
        cand = re.search(r"#define PORT_DEFAULT (\d+)",
                         (SRC_CAND := ROOT / "packages/cand/src/cand.c").read_text())
        self.assertIsNotNone(cand)
        port = cand.group(1)
        self.assertNotIn("tweaks", self.daemon_ports().get(port, set()),
                         "cand must not take the Tweaks daemon's port")
        for path in (ROOT / "packages/cand/artifacts/systemd/cand.service",
                     ROOT / "packages/cand/artifacts/qml/AppHomeScreen/qml_eco3.0/component/SCanModel.qml",
                     ROOT / "packages/cand/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/CanPage.qml"):
            self.assertIn("port %s" % port if path.suffix == ".service"
                          else "127.0.0.1:%s" % port, path.read_text(), path)
        # the consumer's default has to match, or battery reads a dead port
        self.assertIn("127.0.0.1:%s" % port,
                      (ROOT / "packages/battery/src/battery_daemon.c").read_text())


class CandCrashLoop(unittest.TestCase):
    """A 3-second restart loop is a fault of ours, not of the bus.

    cand must never exit because CAN is missing (it serves an empty map), must
    treat "the port is already served" as nothing-to-do (exit 0, so systemd
    on-failure does not hammer it), and must say why an interface could not be
    opened.  All of that is testable without a CAN device.
    """

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "cand"
        build(cls.bin)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_missing_interface_keeps_serving_and_reports_why(self):
        port = free_port()
        # interface names are capped at IFNAMSIZ-1, so keep the name short
        proc = subprocess.Popen(
            [str(self.bin), "--iface", "candx0", "--port", str(port)],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            base = f"http://127.0.0.1:{port}"
            deadline = time.time() + 10
            doc = None
            while time.time() < deadline:
                try:
                    with urllib.request.urlopen(base + "/status", timeout=2) as r:
                        doc = json.loads(r.read().decode())
                    break
                except Exception:
                    time.sleep(0.05)
            self.assertIsNotNone(doc, "the daemon exited instead of serving an empty bus")
            self.assertFalse(doc["iface_open"])
            self.assertIn("candx0", doc["iface_error"])
            self.assertIsNone(proc.poll(), "cand must not exit when the bus is missing")
        finally:
            proc.terminate()
            proc.wait(timeout=5)

    def test_a_second_copy_exits_zero_instead_of_crashing(self):
        port = free_port()
        first = subprocess.Popen(
            [str(self.bin), "--iface", "none", "--port", str(port)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            self.wait_up(f"http://127.0.0.1:{port}")
            r = subprocess.run(
                [str(self.bin), "--iface", "none", "--port", str(port)],
                capture_output=True, text=True, timeout=30)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("already served", r.stderr)
            # and the first copy is still the one serving
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/health", timeout=2) as h:
                self.assertTrue(json.loads(h.read().decode())["ok"])
        finally:
            first.terminate()
            first.wait(timeout=5)

    def wait_up(self, base):
        deadline = time.time() + 10
        while time.time() < deadline:
            try:
                with urllib.request.urlopen(base + "/health", timeout=1):
                    return
            except Exception:
                time.sleep(0.05)
        raise AssertionError("daemon never answered")

    def test_the_unit_is_not_a_three_second_restart_loop(self):
        unit = (ROOT / "packages" / "cand" / "artifacts" / "systemd" /
                "cand.service").read_text()
        # directives, not prose: the comments explain the old policy by name
        directives = [l.strip() for l in unit.splitlines()
                      if l.strip() and not l.strip().startswith("#")
                      and not l.strip().startswith("[")]
        self.assertIn("Restart=on-failure", directives)
        self.assertIn("RestartSec=10", directives)
        self.assertFalse([d for d in directives if d == "Restart=always"])
        self.assertFalse([d for d in directives if d == "RestartSec=3"])
        # a reader must not configure the bus
        self.assertFalse([d for d in directives if "bitrate" in d])
        self.assertTrue([d for d in directives if "--iface auto" in d])


class CandGateway(unittest.TestCase):
    """--replay --serve: a captured dump behind the live endpoints.

    This is the no-car simulator a page is developed against, and it is also
    how the raw stream and the gated TX path are tested end to end.
    """

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "cand"
        build(cls.bin)
        cls.port = free_port()
        cls.base = f"http://127.0.0.1:{cls.port}"
        # A fake micom helper: records the argv it was exec'd with, which is
        # exactly the array:byte shape the real CANService gets.
        cls.record = Path(cls.tmp.name) / "helper.arg"
        cls.helper = Path(cls.tmp.name) / "CANService"
        cls.helper.write_text("#!/bin/sh\nprintf '%s' \"$1\" > " + str(cls.record) + "\n")
        cls.helper.chmod(0o755)
        cls.proc = subprocess.Popen(
            [str(cls.bin), "--replay", str(FIXTURES / "parked_cable.txt"),
             "--serve", "--port", str(cls.port), "--allow-tx",
             "--tx-helper", str(cls.helper)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        deadline = time.time() + 10
        while time.time() < deadline:
            try:
                with urllib.request.urlopen(cls.base + "/health", timeout=1):
                    return
            except Exception:
                time.sleep(0.05)
        cls.proc.kill()
        raise AssertionError("cand --serve never answered /health")

    @classmethod
    def tearDownClass(cls):
        cls.proc.terminate()
        try:
            cls.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            cls.proc.kill()
        cls.tmp.cleanup()

    def get(self, path):
        with urllib.request.urlopen(self.base + path, timeout=2) as r:
            return json.loads(r.read().decode())

    def get_text(self, path):
        with urllib.request.urlopen(self.base + path, timeout=2) as r:
            return r.read().decode()

    def test_served_snapshot_is_fresh_not_stale(self):
        doc = self.get("/can")
        self.assertTrue(doc["ok"])
        self.assertFalse(doc["signals"]["batt.soc_pct"]["stale"])
        self.assertLess(doc["signals"]["batt.soc_pct"]["age_ms"], 5000)

    def test_raw_stream_carries_a_cursor_and_every_frame(self):
        text = self.get_text("/can/raw.txt?since=0")
        lines = [l for l in text.splitlines() if l and not l.startswith("@")]
        self.assertEqual(len(lines), 7)                    # the fixture's frames
        self.assertIn("@lost 0", text)
        seqs = [int(l.split()[0]) for l in lines]
        self.assertEqual(seqs, sorted(seqs))
        # the cursor makes the next poll lossless
        cursor = int([l for l in text.splitlines() if l.startswith("@seq")][0].split()[1])
        self.assertEqual(cursor, seqs[-1])
        self.assertEqual(self.get_text(f"/can/raw.txt?since={cursor}").strip(),
                         f"@seq {cursor}\n@lost 0")

    def test_cursor_from_a_previous_run_is_reported_lost(self):
        # A restarted gateway must not leave its consumer waiting forever.
        doc = self.get("/can/raw?since=999999")
        self.assertTrue(doc["lost"])
        self.assertEqual(doc["count"], 0)

    def test_raw_stream_filters_by_id(self):
        text = self.get_text("/can/raw.txt?since=0&ids=2FC,326")
        ids = {l.split()[1] for l in text.splitlines() if l and not l.startswith("@")}
        self.assertEqual(ids, {"2FC", "326"})

    def test_raw_lost_flag_when_the_consumer_fell_behind(self):
        frames = "".join(f"@{i * 10} 2FC 00 00 05 00 00 00 00 64\n" for i in range(600))
        path = Path(self.tmp.name) / "flood.txt"
        path.write_text(frames)
        port = free_port()
        proc = subprocess.Popen(
            [str(self.bin), "--replay", str(path), "--serve", "--port", str(port)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            base = f"http://127.0.0.1:{port}"
            deadline = time.time() + 10
            while time.time() < deadline:
                try:
                    with urllib.request.urlopen(base + "/can/raw?since=0", timeout=1) as r:
                        doc = json.loads(r.read().decode())
                    break
                except Exception:
                    time.sleep(0.05)
            self.assertTrue(doc["lost"], "the ring dropped frames but lost=false")
            self.assertEqual(doc["count"], 256)            # capped by RAW_MAX/limit
        finally:
            proc.terminate()
            proc.wait(timeout=5)

    def test_whitelisted_frame_goes_through_the_micom_helper(self):
        req = urllib.request.Request(
            self.base + "/can/tx?id=0C7&data=00,00,00,40,03,00,00,00",
            data=b"", method="POST")
        with urllib.request.urlopen(req, timeout=5) as r:
            body = json.loads(r.read().decode())
        self.assertTrue(body["ok"])
        self.assertEqual(body["tx"]["backend"], "micom")
        self.assertEqual(body["tx"]["dlc"], 8)
        self.assertTrue(self.record.exists())
        # the exact argv the vendor CANService expects
        self.assertEqual(
            self.record.read_text(),
            "array:byte:0x00,0xc7,0x08,0x00,0x00,0x00,0x40,0x03,0x00,0x00,0x00")
        self.assertGreaterEqual(self.get("/status")["tx"]["count"], 1)

    def test_unlisted_id_is_refused(self):
        req = urllib.request.Request(self.base + "/can/tx?id=123&data=01",
                                     data=b"", method="POST")
        with self.assertRaises(urllib.error.HTTPError) as ctx:
            urllib.request.urlopen(req, timeout=2)
        self.assertEqual(ctx.exception.code, 403)
        self.assertIn("whitelist", json.loads(ctx.exception.read().decode())["error"])


if __name__ == "__main__":
    unittest.main()
