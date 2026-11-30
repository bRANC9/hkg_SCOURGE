#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Host tests for can_sniff (the passive I-CAN aggregator).

The live path needs a CAN interface, which the host does not have; the report
logic is exercised through --replay on a synthetic frame file so the format and
the aggregation are testable without a car.

Run:  python3 -m unittest packages/battery/tests/test_can_sniff.py
"""
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
SRC = ROOT / "packages" / "battery" / "src" / "can_sniff.c"


def build(binary: Path) -> None:
    subprocess.run(
        ["cc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", "-o", str(binary), str(SRC)],
        check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )


class CanSniffReplay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "can_sniff"
        build(cls.bin)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def replay(self, text):
        frames = Path(self.tmp.name) / "frames.txt"
        out = Path(self.tmp.name) / "report.txt"
        frames.write_text(text)
        r = subprocess.run([str(self.bin), "--replay", str(frames), str(out)],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        return out.read_text()

    def test_counts_sorts_and_flags_unknown_ids(self):
        report = self.replay(
            "# comment\n"
            "0x2FC 00 00 02 00 00 00 00 44\n"
            "0x2FC 00 00 02 00 00 00 00 45\n"
            "0x25D 00 00 00 00 00 80 00 00\n"
            "0x2FC 00 00 03 00 00 00 00 45\n"
            "0x7E4 02 10 03\n"
        )
        self.assertIn("5 frames, 3 ids, 1 unknown", report)
        lines = [l for l in report.splitlines() if l.startswith("0x")]
        self.assertEqual([l.split()[0] for l in lines], ["0x2FC", "0x25D", "0x7E4"])
        self.assertEqual(lines[0].split()[2], "3")          # count of 0x2FC
        self.assertIn("SoC + min temp", lines[0])
        self.assertIn("BMS_04 conditioning", lines[1])
        self.assertTrue(lines[2].rstrip().endswith("UNKNOWN"))

    def test_changed_byte_mask_tracks_real_changes(self):
        report = self.replay(
            "0x2FC 00 00 02 00 00 00 00 44\n"
            "0x2FC 00 00 02 01 00 00 00 44\n"   # byte 3 changed
        )
        line = [l for l in report.splitlines() if l.startswith("0x2FC")][0]
        self.assertIn("08", line.split()[5])               # changed mask = byte 3

    def test_short_frames_are_accepted(self):
        report = self.replay("0x36 01\n0x36 02\n")
        line = [l for l in report.splitlines() if l.startswith("0x036")][0]
        self.assertEqual(line.split()[0], "0x036")
        self.assertTrue(line.rstrip().endswith("gear (VCU)"))

    def test_empty_capture_says_the_bus_was_asleep(self):
        report = self.replay("# nothing\n")
        self.assertIn("no frames seen", report)

    def test_usage_error_is_not_a_silent_success(self):
        r = subprocess.run([str(self.bin), "can0"], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(r.returncode, 2)
        self.assertIn(b"usage:", r.stderr)




class CanSniffDiff(unittest.TestCase):
    """The consequence test: baseline -> one action -> new capture -> diff."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "can_sniff"
        build(cls.bin)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def write_report(self, name, rows):
        p = Path(self.tmp.name) / name
        body = ["=== SCOURGE CAN probe: test (30 s, 0 frames, 0 ids, 0 unknown)",
                "id        ext count      dlc gap_ms(min/avg/max)     changed  last"]
        body.extend(rows)
        p.write_text("\n".join(body) + "\n")
        return str(p)

    def diff(self, base_rows, new_rows):
        base = self.write_report("base.txt", base_rows)
        new = self.write_report("new.txt", new_rows)
        r = subprocess.run([str(self.bin), "--diff", base, new],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(r.returncode, 0, r.stderr.decode())
        return r.stdout.decode()

    def test_new_and_gone_ids(self):
        out = self.diff(["0x257    0      141   8 180/212/600  08  00 00 00 26 00 00 00 00 UNKNOWN"],
                        ["0x3AA    0        1   8 -1/-1/0  00  00 00 00 00 52 00 00 00 charge door"])
        self.assertIn("NEW   0x3AA", out)
        self.assertIn("GONE  0x257", out)
        self.assertIn("changed_ids=2", out)

    def test_changed_bytes_are_named(self):
        out = self.diff(["0x257    0  100   8 180/212/600  08  00 00 00 21 00 00 00 00 UNKNOWN"],
                        ["0x257    0  100   8 180/212/600  08  00 00 00 26 00 00 00 00 UNKNOWN"])
        self.assertIn("0x257", out)
        self.assertIn("bytes 3", out)
        self.assertIn("00 00 00 21 00 00 00 00 -> 00 00 00 26 00 00 00 00", out)

    def test_period_change_is_reported(self):
        out = self.diff(["0x092    0  160   8 55/187/5899  31  25 00 00 00 50 02 00 00 UNKNOWN"],
                        ["0x092    0  298   8 74/101/200  37  31 30 00 00 40 03 00 00 UNKNOWN"])
        self.assertIn("period 187->101 ms", out)
        self.assertIn("-45%", out)

    def test_identical_captures_say_no_change(self):
        row = "0x257    0  141   8 180/212/600  08  00 00 00 26 00 00 00 00 UNKNOWN"
        out = self.diff([row], [row])
        self.assertIn("no change", out)
        self.assertIn("changed_ids=0", out)

    def test_missing_file_is_an_error(self):
        base = self.write_report("base2.txt", [])
        r = subprocess.run([str(self.bin), "--diff", base, "/nonexistent/report.txt"],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(r.returncode, 2)


if __name__ == "__main__":
    unittest.main()
