#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Host tests for can_uds (userspace ISO-TP + the guarded UDS probe).

The transmit path needs a CAN interface, so the parts that can be proven on the
host are: the ISO-TP framing (--encode), the allow-list gate (--check) and the
receive reassembly (--replay).  Those are exactly the pieces that would put an
ECU into the wrong session if they were wrong.

Run:  python3 -m unittest packages.battery.tests.test_can_uds
"""
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / "packages" / "battery" / "src" / "can_uds.c"


class CanUds(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "can_uds"
        subprocess.run(["cc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-o", str(cls.bin), str(SRC)],
                       check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def run_ok(self, *args):
        r = subprocess.run([str(self.bin), *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        return r

    def test_short_request_is_a_single_frame(self):
        r = self.run_ok("--encode", "3E 00")
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        self.assertEqual(r.stdout.decode().strip(), "02 3e 00 00 00 00 00 00")

    def test_long_request_is_first_frame_plus_consecutive(self):
        r = self.run_ok("--encode", "22 F1 90 01 02 03 04 05 06")
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        frames = r.stdout.decode().strip().split(" | ")
        self.assertEqual(len(frames), 2)
        self.assertTrue(frames[0].startswith("10 09 22 f1 90 01 02 03"))   # len 9, 6 bytes here
        self.assertTrue(frames[1].startswith("21 04 05 06"))               # sequence 1

    def test_write_services_are_refused(self):
        for pdu in ("2E F1 90 01", "27 01", "31 01 02 03", "11 01", "2F 01 02"):
            r = self.run_ok("--check", pdu)
            self.assertEqual(r.returncode, 3, pdu)
            self.assertIn("refused", r.stderr.decode())

    def test_read_services_are_allowed(self):
        for pdu in ("3E 00", "10 01", "22 F1 90", "19 02 FF", "21 01"):
            r = self.run_ok("--check", pdu)
            self.assertEqual(r.returncode, 0, pdu)
            self.assertIn("allowed", r.stdout.decode())

    def test_replay_reassembles_single_and_multiframe(self):
        frames = Path(self.tmp.name) / "frames.txt"
        frames.write_text(
            "0x7E8 03 50 01 00 00 00 00 00\n"          # 3E 00 -> 50 01 00
            "0x7A8 10 0A 62 F1 90 41 42 43\n"          # FF, 10 bytes
            "0x7A8 21 44 45 46 47 48 49 4A\n"          # CF 1 (fills to 10)
        )
        r = self.run_ok("--replay", str(frames))
        out = r.stdout.decode()
        self.assertEqual(r.returncode, 0)
        self.assertIn("msg 7E8 sf len=3: 50 01 00", out)
        self.assertIn("msg 7A8 ff len=10: 62 f1 90 41 42 43 44 45 46 47", out)
        self.assertIn("messages=2", out)

    def test_replay_reports_a_broken_sequence(self):
        frames = Path(self.tmp.name) / "bad.txt"
        frames.write_text(
            "0x7A8 10 0A 62 F1 90 41 42 43\n"
            "0x7A8 22 44 45 46 47 48 49 4A\n"          # sequence 2 where 1 is expected
        )
        r = self.run_ok("--replay", str(frames))
        self.assertIn("bad sequence", r.stdout.decode())
        self.assertIn("messages=0", r.stdout.decode())

    def test_empty_request_is_an_error_not_a_frame(self):
        r = self.run_ok("--encode", "")
        self.assertEqual(r.returncode, 2)


if __name__ == "__main__":
    unittest.main()
