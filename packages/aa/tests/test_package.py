#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Package-level checks for the dormant AA bootstrap payload."""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
REPO = ROOT.parents[1]
BUILD = ROOT / "scripts" / "build_payload.sh"
RUN = ROOT / "scripts" / "run_stuff.sh"
RESTORE = ROOT / "scripts" / "run_stuff_restore.sh"
COMPOSE = ROOT.parent / "compose.sh"


class PackageTests(unittest.TestCase):
    def test_compose_exposes_aa(self) -> None:
        text = COMPOSE.read_text()
        self.assertIn("battery wifi aa tweaks", text)
        self.assertIn("aa      — dormant Android Auto Bluetooth bootstrap", text)
        master = (ROOT.parent / "common" / "combo_master.sh.in").read_text()
        self.assertIn("aa/reboot_requested", master)
        self.assertIn("SCOURGE_REBOOT_DRY_RUN", master)
        self.assertIn("battery|wifi|aa|tweaks", text)
        self.assertIn('stage_pkg "$pkg"', text)

    def test_payload_scripts_have_spdx_and_syntax(self) -> None:
        for path in (BUILD, RUN, RESTORE):
            text = path.read_text()
            self.assertIn("SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors", text)
            self.assertIn("SPDX-License-Identifier: AGPL-3.0-only", text)
            subprocess.run(["sh", "-n", str(path)], check=True)

    def test_build_uses_target_abi_builder(self) -> None:
        text = BUILD.read_text()
        self.assertIn("tools/aa/build_target.py", text)
        self.assertIn("--rootfs", text)
        self.assertIn("libaa_bootstrap.so", text)
        self.assertNotIn("target-aa_daemon", text)

    def test_installer_is_dormant(self) -> None:
        text = RUN.read_text()
        self.assertIn("/rw_data/aa/bt/libaa_bootstrap.so", text)
        self.assertIn("AA_BOOTSTRAP_RUN=1", text)
        self.assertIn("ACTIVATION.txt", text)
        self.assertNotIn("systemctl restart", text)
        self.assertNotIn("exec /app/bin/vbtd", text)

    def test_payload_build_install_restore(self) -> None:
        rootfs = REPO / "work" / "rootfs"
        if not (rootfs / "lib" / "libc-2.25.so").is_file():
            self.skipTest("target rootfs is not available")
        with tempfile.TemporaryDirectory(prefix="aa-package-") as temp:
            tempdir = Path(temp)
            usb = tempdir / "usb"
            subprocess.run(["sh", str(BUILD), str(usb)], check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            # A compose rebuild calls the same script again; it must replace the
            # previous tree, not refuse it.
            subprocess.run(["sh", str(BUILD), str(usb)], check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            lib = usb / "payload" / "bin" / "libaa_bootstrap.so"
            self.assertTrue(lib.is_file())
            self.assertTrue((usb / "payload" / "bin" / "aa-vbtd-wrapper.sh").is_file())
            self.assertTrue((usb / "payload" / "bin" / "aa-disarm.sh").is_file())
            self.assertTrue((usb / "payload" / "bin" / "aa-arm-now.sh").is_file())
            self.assertTrue((usb / "payload" / "bin" / "aa-arm-now.sh").is_file())
            subprocess.run(["md5sum", "-c", "manifest.md5"], cwd=usb,
                           check=True, stdout=subprocess.PIPE, text=True)

            rw = tempdir / "rw"
            mounts = tempdir / "mounts"
            mounts.write_text(f"tmpfs {tempdir} tmpfs rw 0 0\n")
            env = dict(os.environ, USB_DIR=str(usb), AA_RW_DIR=str(rw),
                       INSTALL_IO_ROOT=str(tempdir), INSTALL_IO_MOUNTS=str(mounts),
                       AA_GUARD_SLEEP="1")
            subprocess.run(["sh", str(usb / "run_stuff.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            installed = rw / "bt" / "libaa_bootstrap.so"
            self.assertTrue(installed.is_file())
            self.assertEqual(installed.read_bytes(), lib.read_bytes())
            activation = (rw / "ACTIVATION.txt").read_text()
            self.assertIn("AA_BOOTSTRAP_RUN=1", activation)
            self.assertIn("parked", activation.lower())
            result = (usb / "run_stuff_result.txt").read_text()
            self.assertIn("status=OK", result)
            self.assertIn("armed=no", result)

            subprocess.run(["sh", str(usb / "run_stuff_restore.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertFalse(installed.exists())
            self.assertIn("status=OK", (usb / "run_stuff_result.txt").read_text())

    def test_aa_arm_patches_boot_and_restores(self) -> None:
        rootfs = REPO / "work" / "rootfs"
        if not (rootfs / "lib" / "libc-2.25.so").is_file():
            self.skipTest("target rootfs is not available")
        with tempfile.TemporaryDirectory(prefix="aa-arm-") as temp:
            tempdir = Path(temp)
            usb = tempdir / "usb"
            subprocess.run(["sh", str(BUILD), str(usb)], check=True,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            (usb / "aa_arm").write_text("")
            (usb / "aa_reboot").write_text("")
            etc = tempdir / "etc"
            bin_dir = tempdir / "bin"
            link_dir = tempdir / "link"
            etc.mkdir()
            bin_dir.mkdir()
            link_dir.mkdir()
            (bin_dir / "vbtd").write_text("")
            script = etc / "setup_bt_patchram.sh"
            script.write_text(
                "#!/bin/sh\n"
                f"VBTD_FILE='{bin_dir / 'vbtd'}'\n"
                f"VBTD_FILE_LINK='{link_dir / 'vbtd'}'\n"
                "ln -s \"$VBTD_FILE\" \"$VBTD_FILE_LINK\"\n"
                "exit 0\n"
            )
            original = script.read_bytes()
            rw = tempdir / "rw"
            mounts = tempdir / "mounts"
            mounts.write_text(f"tmpfs {tempdir} tmpfs rw 0 0\n")
            env = dict(os.environ, USB_DIR=str(usb), AA_RW_DIR=str(rw),
                       AA_ETC_DIR=str(etc), SCOURGE_STICK_DIR=str(usb),
                       INSTALL_IO_ROOT=str(tempdir), INSTALL_IO_MOUNTS=str(mounts),
                       AA_VBTD_LINK=str(link_dir / "vbtd"), AA_GUARD_SLEEP="1",
                       AA_ARM_NOW_DRY_RUN="1")
            subprocess.run(["sh", str(usb / "run_stuff.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertTrue((rw / "ARMED").is_file())
            self.assertTrue((rw / "backup" / "setup_bt_patchram.sh.orig").is_file())
            self.assertTrue((rw / "lib" / "install_io.sh").is_file())
            self.assertFalse((usb / "aa_reboot").exists())
            self.assertTrue((usb / "aa_reboot.done").exists())
            self.assertFalse((rw / "reboot_requested").exists())
            self.assertIn("reboot=no", (usb / "run_stuff_result.txt").read_text())
            patched = script.read_text()
            self.assertIn("SCOURGE AA bootstrap wrapper", patched)
            self.assertIn("aa-vbtd-wrapper.sh", patched)
            subprocess.run(["sh", str(script)], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            link = link_dir / "vbtd"
            self.assertTrue(link.is_symlink())
            self.assertTrue(os.readlink(link).startswith("/tmp/vbtd.aa."))
            generated = Path(os.readlink(link)).read_text()
            self.assertIn("LD_PRELOAD", generated)
            self.assertIn("aa_bootstrap", generated)

            # A failing vbtd must fall back and disarm in the same boot, with
            # the shim environment removed before the vendor restart.
            child_env = tempdir / "child.env"
            (bin_dir / "vbtd").write_text(
                "#!/bin/sh\n"
                "{ echo \"LD_PRELOAD=\\${LD_PRELOAD:-}\"; echo \"AA_BOOTSTRAP_RUN=\\${AA_BOOTSTRAP_RUN:-}\"; }"
                f" > '{child_env}'\n"
                "exit 1\n"
            )
            os.chmod(bin_dir / "vbtd", 0o755)
            env["AA_BOOTSTRAP_DELAY_MS"] = "0"
            subprocess.run(["sh", str(Path(os.readlink(link)))], check=False, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertFalse((rw / "ARMED").exists())
            self.assertEqual(script.read_bytes(), original)
            self.assertEqual(os.readlink(link), str(bin_dir / "vbtd"))
            self.assertNotIn("libaa_bootstrap", child_env.read_text())
            self.assertNotIn("AA_BOOTSTRAP_RUN=1", child_env.read_text())

            # Re-arm, then simulate the third boot: the wrapper disarms before starting.
            subprocess.run(["sh", str(usb / "run_stuff.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            (rw / "tries").write_text("2")
            subprocess.run(["sh", str(usb / "run_stuff.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertEqual((rw / "tries").read_text().strip(), "2")
            subprocess.run(["sh", str(rw / "bin" / "aa-vbtd-wrapper.sh"),
                            str(bin_dir / "vbtd"), str(link)], check=True,
                           env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertFalse((rw / "ARMED").exists())
            self.assertEqual(script.read_bytes(), original)
            self.assertEqual(os.readlink(link), str(bin_dir / "vbtd"))

            # Restore also removes the helpers and the marker.
            subprocess.run(["sh", str(usb / "run_stuff_restore.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertFalse((rw / "bt" / "libaa_bootstrap.so").exists())
            self.assertFalse((rw / "bin" / "aa-disarm.sh").exists())
            self.assertFalse((rw / "reboot_requested").exists())

    def test_projection_popup_patch_and_revert(self) -> None:
        with tempfile.TemporaryDirectory(prefix="aa-popup-") as temp:
            tempdir = Path(temp)
            qml = tempdir / "typeA.qml"
            original = (
                "import QtQuick 2.2\n"
                "Item {\n"
                "    id: root\n"
                "    property bool closePopupWhenPressOut: false\n"
                "    QThemeImage { visible: iconType === 1 || iconType === 2 || iconType === 4 }\n"
                "    QText {\n"
                "        id : textDeviceName\n"
                "    }\n"
                "}\n"
            )
            qml.write_text(original)
            rw = tempdir / "rw"
            env = dict(os.environ, AA_RW_DIR=str(rw), AA_PROJECTION_POPUP_QML=str(qml))
            script = ROOT / "scripts" / "aa-popup-choice.sh"
            subprocess.run(["sh", str(script), "apply"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            patched = qml.read_text()
            self.assertIn("SCOURGE AA projection choice", patched)
            self.assertIn("Android Auto", patched)
            self.assertIn("CarPlay", patched)
            self.assertIn("root.projectionUsbChoice", patched)
            self.assertIn("ap/start?method=static&purpose=", patched)
            # The chooser has to be a SIBLING of the vendor QText that owns
            # textDeviceName: nested inside it, it lays out in the text box and never
            # shows (measured on the unit 2026-12-01).
            chooser = patched.index("Wireless Projection")
            qtext = patched.rfind("QText {", 0, patched.index("id : textDeviceName"))
            self.assertGreaterEqual(qtext, 0, "fixture lost its QText wrapper")
            self.assertLess(chooser, qtext, "chooser nested inside the QText element")
            qtext_indent = len(patched[:qtext].rsplit("\n", 1)[-1])
            chooser_line = patched[:chooser].rsplit("\n", 2)[-2]
            subprocess.run(["sh", str(script), "revert"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertEqual(qml.read_text(), original)

    def test_revert_leaves_a_repaved_vendor_file_alone(self) -> None:
        """A vendor update must never be undone by our stale backup.

        /app is rewritten by an infotainment update, which also removes the patch.
        Copying the pre-update backup over the fresh vendor file would put an old
        popup on a newer unit, so revert has to notice that nothing of ours is in
        the file and leave it alone.
        """
        with tempfile.TemporaryDirectory(prefix="aa-popup-") as temp:
            tempdir = Path(temp)
            qml = tempdir / "typeA.qml"
            qml.write_text(
                "import QtQuick 2.2\n"
                "Item {\n"
                "    property bool closePopupWhenPressOut: false\n"
                "    QThemeImage { visible: iconType === 1 || iconType === 2 || iconType === 4 }\n"
                "    QText { id : textDeviceName }\n"
                "}\n"
            )
            rw = tempdir / "rw"
            env = dict(os.environ, AA_RW_DIR=str(rw), AA_PROJECTION_POPUP_QML=str(qml))
            script = ROOT / "scripts" / "aa-popup-choice.sh"
            subprocess.run(["sh", str(script), "apply"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            updated = "import QtQuick 2.2\nItem { /* new firmware, no patch */ }\n"
            qml.write_text(updated)                     # the update rewrote the file
            subprocess.run(["sh", str(script), "revert"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertEqual(qml.read_text(), updated)
            self.assertIn("popup=absent", (rw / "popup.state").read_text())

    def test_popup_backup_rotates_and_a_lost_binding_is_reported(self) -> None:
        """Re-apply after a firmware change: fresh backup, honest row report."""
        with tempfile.TemporaryDirectory(prefix="aa-popup-") as temp:
            tempdir = Path(temp)
            qml = tempdir / "typeA.qml"
            v1 = (
                "import QtQuick 2.2\n"
                "Item {\n"
                "    property bool closePopupWhenPressOut: false\n"
                "    QThemeImage { visible: iconType === 1 || iconType === 2 || iconType === 4 }\n"
                "    QText { id : textDeviceName }\n"
                "}\n"
            )
            qml.write_text(v1)
            rw = tempdir / "rw"
            backup = rw / "backup" / "SystemPopup-typeA.qml.orig"
            env = dict(os.environ, AA_RW_DIR=str(rw), AA_PROJECTION_POPUP_QML=str(qml))
            script = ROOT / "scripts" / "aa-popup-choice.sh"
            run = lambda action, e=env: subprocess.run(
                ["sh", str(script), action], check=True, env=e,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            run("apply")
            self.assertEqual(backup.read_text(), v1)
            self.assertIn("vendor_row=hidden", (rw / "popup.state").read_text())

            # The update rewrites the popup and rewords the icon row binding.
            v2 = (
                "import QtQuick 2.2\n"
                "Item {\n"
                "    property bool closePopupWhenPressOut: false\n"
                "    QThemeImage { visible: iconType !== 0 }\n"
                "    QText { id : textDeviceName }\n"
                "}\n"
            )
            qml.write_text(v2)
            run("apply")
            state = (rw / "popup.state").read_text()
            self.assertIn("vendor_row=visible", state)
            self.assertIn("SCOURGE AA projection choice", qml.read_text())
            self.assertEqual(backup.read_text(), v2)
            kept = backup.with_name(backup.name + "." + hashlib.md5(v1.encode()).hexdigest())
            self.assertTrue(kept.exists(), "the pre-update original has to be kept")
            self.assertEqual(kept.read_text(), v1)

            # Revert now restores the CURRENT vendor file, not the 2026 one.
            run("revert")
            self.assertEqual(qml.read_text(), v2)

    def test_build_target_verifies_target_glibc(self) -> None:
        text = (REPO / "tools" / "aa" / "build_target.py").read_text()
        self.assertIn("MAX_GLIBC = (2, 25, 999)", text)
        self.assertIn("libaa_bootstrap.so", text)
        self.assertIn("GLIBC_PRIVATE", text)
        self.assertIn("RPATH", text)


if __name__ == "__main__":
    unittest.main(verbosity=2)
