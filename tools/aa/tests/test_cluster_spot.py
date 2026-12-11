#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Fixed-vector checks for the cluster_spot frame printer."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


class ClusterSpotTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.cc = shutil.which("cc") or shutil.which("gcc")
        if not cls.cc:
            raise unittest.SkipTest("no C compiler")
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = Path(cls.tmp.name) / "cluster_spot"
        subprocess.run([cls.cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-o", str(cls.bin),
                        str(ROOT / "tools/aa/cluster_spot.c"),
                        str(ROOT / "packages/aa/src/aa_cluster.c")], check=True)

    @classmethod
    def tearDownClass(cls) -> None:
        cls.tmp.cleanup()

    def spot(self, *args: str) -> str:
        r = subprocess.run([str(self.bin), *args], capture_output=True, text=True, check=True)
        return r.stdout.strip()

    def test_right_turn_vector(self) -> None:
        self.assertEqual(self.spot("turn", "8", "450"),
                         "array:byte:0x01,0x15,0x08,0x43,0x00,0x00,0x0c,0x01,0xc2,0x00,0x00")

    def test_straight_vector(self) -> None:
        self.assertEqual(self.spot("turn", "36", "100"),
                         "array:byte:0x01,0x15,0x08,0x0d,0x00,0x00,0x00,0x00,0x64,0x00,0x00")

    def test_turn_clear_vector(self) -> None:
        self.assertEqual(self.spot("turn-clear"),
                         "array:byte:0x01,0x15,0x08,0x08,0x00,0x00,0x00,0x00,0x00,0x00,0xf0")

    def test_unsupported_maneuver_fails_closed(self) -> None:
        r = subprocess.run([str(self.bin), "turn", "39", "100"], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)


if __name__ == "__main__":
    unittest.main()
