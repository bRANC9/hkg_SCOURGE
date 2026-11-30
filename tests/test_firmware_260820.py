#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Offline checks for the explicit 260820 patch profile.

Run: python3 -m unittest tests.test_firmware_260820 -v
No firmware tree is required: the tests inspect the declared profile and the
build/verifier scripts' safety properties.
"""
import os
from pathlib import Path
import subprocess
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "payload"))
import patch_validators as pv  # noqa: E402


class Profile260820(unittest.TestCase):
    def test_default_profile_is_260128(self):
        self.assertIs(pv.profile_kinds("260128"), pv.KINDS)
        self.assertEqual(pv.DEFAULT_PROFILE, "260128")

    def test_eleven_sites_and_unique_offsets(self):
        kinds = pv.profile_kinds("260820")
        sites = [site for kind in kinds.values() for site in kind[1]]
        self.assertEqual(len(sites), 11)
        offsets = [offset for _name, offset, _expect in sites]
        self.assertEqual(len(offsets), len(set(offsets)))
        for _name, _offset, expect in sites:
            self.assertTrue(expect)
            self.assertGreaterEqual(len(expect), 6)

    def test_profile_selection_is_explicit_or_hash_gated(self):
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("SCOURGE_FIRMWARE_PROFILE", None)
            with self.assertRaises(SystemExit):
                pv.kind_spec("appupgrade", b"not-a-known-binary")

    def test_lock_offsets_match_the_profile(self):
        values = {}
        for line in (ROOT / "config/firmware_locks_260820.env").read_text(encoding="utf-8").splitlines():
            if "=" in line and not line.lstrip().startswith("#"):
                key, value = line.split("=", 1)
                values[key.strip()] = value.strip().strip('"')
        for kind, prefix in (("appupgrade", "APPUPGRADE_PATCH"),
                             ("scomo", "APPSCOMODM_PATCH"),
                             ("dmclient", "APPDMCLIENT_PATCH"),
                             ("launcher", "APPLAUNCHER_PATCH")):
            patches = pv.KINDS_260820[kind][1]
            for index, (_name, offset, _expect) in enumerate(patches, 1):
                self.assertEqual(str(offset), values["%s_%d" % (prefix, index)])
        self.assertEqual(str(pv.KINDS_260820["appupgrade"][1][-1][1]),
                         values["APPUPGRADE_FUMO_OFFSET"])

    def test_unknown_profile_is_rejected(self):
        with self.assertRaises(SystemExit):
            pv.profile_kinds("does-not-exist")

    def test_lock_file_names_the_260820_identity(self):
        lock = ROOT / "config/firmware_locks_260820.env"
        text = lock.read_text(encoding="utf-8")
        self.assertIn('SCOURGE_FIRMWARE_ID="NE_E.EUR.S5W_L.001.001.260820"', text)
        self.assertIn("GENUINE_ENVELOPE_SIZE=879121725", text)
        self.assertIn("VER_ROOTFS_ROW_ID=399625", text)
        self.assertIn("VER_WRAPPER_ROW_ID=399601", text)

    def test_build_script_is_offline_only(self):
        text = (ROOT / "scripts/build_stage1_260820.sh").read_text(encoding="utf-8")
        self.assertIn("never writes to USB", text)
        self.assertIn("refusing to overwrite existing work tree", text)
        self.assertIn("refusing to overwrite existing output", text)
        for forbidden in ("usb.img", "dd if=", "launch.py run", "qemu-system"):
            self.assertNotIn(forbidden, text)

    def test_verifier_reports_the_offline_limit(self):
        text = (ROOT / "scripts/verify_stage1_260820.py").read_text(encoding="utf-8")
        self.assertIn("no VM or vehicle validation", text)
        self.assertIn("packaged rootfs is not the stage-1 envelope", text)
        self.assertIn("check_stubs(extracted", text)


if __name__ == "__main__":
    unittest.main()
