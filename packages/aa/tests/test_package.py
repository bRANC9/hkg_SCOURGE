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
SESSIOND_BUILD = ROOT / "scripts" / "build_sessiond_target.sh"
FETCH_IDENTITY = ROOT / "scripts" / "fetch_aasdk_identity.sh"
RUN = ROOT / "scripts" / "run_stuff.sh"
RESTORE = ROOT / "scripts" / "run_stuff_restore.sh"
COMPOSE = ROOT.parent / "compose.sh"
PROBE = ROOT / "scripts" / "aa_wireless_probe.sh"


def projection_app_fixture(revision: int = 1) -> str:
    """Minimal AppProjection/qml/main.qml structure used by the app-level patch."""
    return (
        "import QtQuick 2.0\n"
        "Rectangle {\n"
        "    id: idRoot\n"
        "    property bool isViewShow: false\n"
        "    property int firmwareRevision: %d\n"
        "    Connections {\n"
        "        target: EngineListenerMain\n"
        "        onChangeViewShow: {\n"
        "            if (screen === 1) {\n"
        "                isViewShow = status;\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    function touchAreaResize(tWidth, tLeftMargin) { return 1 }\n"
        "}\n"
    ) % revision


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
        for path in (BUILD, SESSIOND_BUILD, FETCH_IDENTITY, RUN, RESTORE, PROBE):
            text = path.read_text()
            self.assertIn("SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors", text)
            self.assertIn("SPDX-License-Identifier: AGPL-3.0-only", text)
            subprocess.run(["sh", "-n", str(path)], check=True)

    def test_build_uses_target_abi_builder(self) -> None:
        text = BUILD.read_text()
        self.assertIn("tools/aa/build_target.py", text)
        self.assertIn("--rootfs", text)
        self.assertIn("libaa_bootstrap.so", text)
        self.assertIn("AA_INCLUDE_SESSIOND", text)
        self.assertIn("target-aa-sessiond", text)
        self.assertNotIn("target-aa_daemon", text)
        target_builder = SESSIOND_BUILD.read_text()
        self.assertIn("OPENSSL_VERSION=3.5.10", target_builder)
        self.assertIn("OPENSSL_SHA256=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03", target_builder)
        self.assertIn("-static-pie", target_builder)
        self.assertIn("INTERP", target_builder)

        fetcher = FETCH_IDENTITY.read_text()
        self.assertIn("e6069c75e17ecd66e4fb6f6a1db3f412163e2b20", fetcher)
        self.assertIn("dfdcd08e914bbe560c8f32ada8569e154664532b", fetcher)
        self.assertIn("LEAF_SHA256=1C0E0EF9", fetcher)
        self.assertIn("chmod 600", fetcher)
        self.assertIn("destination already exists", fetcher)

    def test_installer_is_dormant(self) -> None:
        text = RUN.read_text()
        self.assertIn("/rw_data/aa/bt/libaa_bootstrap.so", text)
        self.assertIn("AA_BOOTSTRAP_RUN=1", text)
        self.assertIn("ACTIVATION.txt", text)
        self.assertNotIn("systemctl restart", text)
        self.assertNotIn("exec /app/bin/vbtd", text)

    def test_wireless_probe_reports_gate_and_redacts_secrets(self) -> None:
        with tempfile.TemporaryDirectory(prefix="aa-wireless-probe-") as temp:
            base = Path(temp)
            aa, wifi, uipc, fakebin = (base / name for name in ("aa", "wifi", "uipc", "bin"))
            for path in (aa, wifi, uipc, fakebin):
                path.mkdir()
            output = base / "aa_wireless.txt"
            ssid = "OWNER_SSID_SECRET"
            key = "OWNER_PSK_SECRET"
            bssid = "AA:BB:CC:DD:EE:FF"
            (wifi / "aa_endpoint.conf").write_text(
                f"ssid={ssid}\nkey={key}\nbssid={bssid}\naddress=10.42.0.1\nport=5288\n",
                encoding="ascii",
            )
            (aa / "aa_bootstrap.log").write_text(
                f"endpoint: loaded ssid={ssid} bssid={bssid} address=10.42.0.1 port=5288 key={key}\n",
                encoding="ascii",
            )
            (wifi / "daemon.log").write_text(f"ap up ssid={ssid} key={key}\n", encoding="ascii")
            (wifi / "status.json").write_text(
                f'{{"ap_clients":1,"ap_clients_known":true,"ap_dhcp_leases":1,"ap_dhcp_running":true,"carplay_channel":149,"carplay_psk":"{key}"}}',
                encoding="ascii",
            )
            (uipc / "rx").write_bytes(b"RAW_WPP_SECRET_" + key.encode())
            (uipc / "tx").write_bytes(b"fake response bytes")
            commands = {
                "pidof": "#!/bin/sh\nexit 1\n",
                "iw": "#!/bin/sh\nprintf 'Interface wlan0\\n\\ttype AP\\n\\tchannel 149 (5745 MHz)\\n'\n",
                "wl": "#!/bin/sh\nprintf 'assoclist\\nAA:BB:CC:DD:EE:FF\\n'\n",
                "netstat": "#!/bin/sh\ncase \"$1\" in\n  -ltn) printf 'tcp 0 0 10.42.0.1:5288 0.0.0.0:* LISTEN\\n' ;;\n  -tn) printf 'tcp 0 0 10.42.0.1:5288 10.42.0.15:51500 ESTABLISHED\\n' ;;\nesac\n",
            }
            for name, content in commands.items():
                path = fakebin / name
                path.write_text(content, encoding="ascii")
                path.chmod(0o755)
            env = dict(os.environ)
            env.update({
                "AA_PROBE_ROOT": str(aa),
                "WIFI_PROBE_ROOT": str(wifi),
                "AA_PROBE_UIPC_DIR": str(uipc),
                "AA_PROBE_PATH": f"{fakebin}:{os.environ.get('PATH', '/bin:/usr/bin')}",
            })
            probe_result = subprocess.run(["sh", str(PROBE), str(output)], env=env, check=True, timeout=10,
                                         capture_output=True, text=True)
            report = output.read_text(encoding="utf-8") + probe_result.stdout + probe_result.stderr
            self.assertIn("rx=file-present bytes=", report)
            self.assertIn("ap_clients=1 known=yes configured_channel=149", report)
            self.assertIn("ap_dhcp_leases=1 running=yes", report)
            self.assertIn("listener_5288=yes", report)
            self.assertIn("established_5288=1", report)
            self.assertIn("port=5288 ssid=<redacted> key=<redacted> bssid=<redacted>", report)
            for secret in (ssid, key, bssid, "10.42.0.15", "RAW_WPP_SECRET"):
                self.assertNotIn(secret, report)

    def test_shim_reinstall_preserves_live_inode(self) -> None:
        with tempfile.TemporaryDirectory(prefix="aa-live-shim-") as temp:
            base = Path(temp)
            stick, rw = base / "stick", base / "rw"
            payload_bin = stick / "payload" / "bin"
            payload_bin.mkdir(parents=True)
            for name in ("aa-vbtd-wrapper.sh", "aa-disarm.sh", "aa-arm-now.sh", "aa-popup-choice.sh"):
                shutil.copyfile(RUN.parent / name, payload_bin / name)
            source = payload_bin / "libaa_bootstrap.so"
            source.write_bytes(b"first shim")
            env = dict(os.environ, USB_DIR=str(stick), AA_RW_DIR=str(rw),
                       SCOURGE_STICK_DIR=str(stick))

            def install() -> None:
                subprocess.run(["sh", str(RUN)], env=env, check=True, timeout=10,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

            install()
            installed = rw / "bt" / source.name
            previous = base / "live-inode"
            os.link(installed, previous)
            install()
            self.assertTrue(installed.samefile(previous))
            source.write_bytes(b"second shim")
            install()
            self.assertFalse(installed.samefile(previous))
            self.assertEqual(previous.read_bytes(), b"first shim")
            self.assertEqual(installed.read_bytes(), b"second shim")
            self.assertEqual(installed.stat().st_mode & 0o777, 0o755)
            self.assertEqual(list(installed.parent.glob(".libaa_bootstrap.*")), [])

    def test_payload_build_install_restore(self) -> None:
        rootfs = REPO / "work" / "rootfs"
        if not (rootfs / "lib" / "libc-2.25.so").is_file():
            self.skipTest("target rootfs is not available")
        openssl = shutil.which("openssl")
        if openssl is None:
            self.skipTest("host openssl is not available")
        cc = shutil.which("cc")
        if cc is None:
            self.skipTest("host C compiler is not available")
        with tempfile.TemporaryDirectory(prefix="aa-package-") as temp:
            tempdir = Path(temp)
            usb = tempdir / "usb"
            build_env = dict(os.environ)
            build_env.pop("AA_TLS_IDENTITY_DIR", None)
            build_env["AA_INCLUDE_SESSIOND"] = "0"
            subprocess.run(["sh", str(BUILD), str(usb)], check=True, env=build_env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertFalse((usb / "payload" / "aa" / "tls").exists(),
                             "default USB build must not bundle TLS credentials")
            self.assertFalse((usb / "payload" / "bin" / "aa_sessiond").exists(),
                             "default USB build must not include the opt-in session daemon")

            identity = tempdir / "external-identity"
            identity.mkdir()
            cert = identity / "headunit.crt"
            key = identity / "headunit.key"
            subprocess.run(
                [openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                 "-subj", "/CN=aa-test-headunit", "-keyout", str(key), "-out", str(cert)],
                check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=30,
            )
            build_env["AA_TLS_IDENTITY_DIR"] = str(identity)
            subprocess.run(["sh", str(BUILD), str(usb)], check=True, env=build_env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            lib = usb / "payload" / "bin" / "libaa_bootstrap.so"
            tls_payload = usb / "payload" / "aa" / "tls"
            self.assertTrue(lib.is_file())
            self.assertTrue((usb / "payload" / "bin" / "aa-vbtd-wrapper.sh").is_file())
            self.assertTrue((usb / "payload" / "bin" / "aa-disarm.sh").is_file())
            self.assertTrue((usb / "payload" / "bin" / "aa-arm-now.sh").is_file())
            self.assertEqual((tls_payload / "headunit.crt").read_bytes(), cert.read_bytes())
            self.assertEqual((tls_payload / "headunit.key").read_bytes(), key.read_bytes())
            self.assertEqual((tls_payload / "headunit.crt").stat().st_mode & 0o777, 0o644)
            self.assertEqual((tls_payload / "headunit.key").stat().st_mode & 0o777, 0o600)
            subprocess.run(["md5sum", "-c", "manifest.md5"], cwd=usb,
                           check=True, stdout=subprocess.PIPE, text=True)
            # This marker is explicit user consent to the AASDK compatibility policy.
            (usb / "aa_aasdk_compat").write_text("")
            # Host-only sleeping fixture: exercise PID-safe restore without the HU binary.
            sessiond_payload = usb / "payload" / "bin" / "aa_sessiond"
            sessiond_source = tempdir / "sessiond-fixture.c"
            sessiond_source.write_text(
                "#define _POSIX_C_SOURCE 200809L\n#include <unistd.h>\n"
                "int main(void) { for (;;) (void)sleep(1); }\n",
                encoding="ascii",
            )
            subprocess.run([cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-o", str(sessiond_payload), str(sessiond_source)], check=True)
            # Simulate the HU mounting the USB payload noexec. The installer must
            # copy the file to writable /rw_data and make the installed copy executable.
            sessiond_payload.chmod(0o644)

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
            sessiond_installed = rw / "bin" / "aa_sessiond"
            self.assertEqual(sessiond_installed.read_bytes(), sessiond_payload.read_bytes())
            self.assertEqual(sessiond_installed.stat().st_mode & 0o777, 0o755)
            tls_installed = rw / "tls"
            self.assertEqual((tls_installed / "headunit.crt").read_bytes(), cert.read_bytes())
            self.assertEqual((tls_installed / "headunit.key").read_bytes(), key.read_bytes())
            self.assertEqual((tls_installed / "headunit.crt").stat().st_mode & 0o777, 0o644)
            self.assertEqual((tls_installed / "headunit.key").stat().st_mode & 0o777, 0o600)
            activation = (rw / "ACTIVATION.txt").read_text()
            self.assertIn("AA_BOOTSTRAP_RUN=1", activation)
            self.assertIn("parked", activation.lower())
            self.assertIn("sessiond was installed; it starts only after phone wpp", activation.lower())
            result = (usb / "run_stuff_result.txt").read_text()
            self.assertIn("status=OK", result)
            self.assertIn("armed=no", result)
            self.assertIn("tls_identity=installed", result)
            self.assertIn("sessiond=installed", result)
            self.assertIn("tls_compat=enabled", result)
            self.assertTrue((rw / "AASDK_COMPAT").is_file())

            sessiond_process = subprocess.Popen([str(sessiond_installed)])
            (rw / "sessiond.pid").write_text(f"{sessiond_process.pid}\n")
            try:
                subprocess.run(["sh", str(usb / "run_stuff_restore.sh")], check=True, env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
                sessiond_process.wait(timeout=5)
            finally:
                if sessiond_process.poll() is None:
                    sessiond_process.kill()
                    sessiond_process.wait(timeout=5)
            self.assertFalse(installed.exists())
            self.assertFalse(sessiond_installed.exists())
            self.assertFalse((rw / "AASDK_COMPAT").exists())
            self.assertTrue((tls_installed / "headunit.crt").is_file(),
                            "bootstrap restore must preserve externally provisioned TLS identity")
            self.assertTrue((tls_installed / "headunit.key").is_file())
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
            (usb / "aa_select").write_text("")
            (usb / "aa_reboot").write_text("")
            projection = tempdir / "main.qml"
            projection.write_text(projection_app_fixture())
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
                       AA_ROOTFS_LIB_DIR=str(tempdir / "app" / "lib"),
                       AA_PROJECTION_POPUP_QML=str(projection),
                       AA_ARM_NOW_DRY_RUN="1")
            subprocess.run(["sh", str(usb / "run_stuff.sh")], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertTrue((rw / "ARMED").is_file())
            self.assertIn("SCOURGE AA projection app chooser", projection.read_text())
            self.assertEqual((rw / "install.log").read_text().count("root mount before install:"), 1)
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

    def test_phone_projection_app_chooser_patch_and_revert(self) -> None:
        """The app itself must show the chooser; no SystemPopup event is emitted."""
        with tempfile.TemporaryDirectory(prefix="aa-appchooser-") as temp:
            tempdir = Path(temp)
            qml = tempdir / "main.qml"
            original = projection_app_fixture()
            qml.write_text(original)
            rw = tempdir / "rw"
            env = dict(os.environ, AA_RW_DIR=str(rw), AA_PROJECTION_POPUP_QML=str(qml))
            script = ROOT / "scripts" / "aa-popup-choice.sh"
            subprocess.run(["sh", str(script), "apply"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            patched = qml.read_text()
            self.assertIn("SCOURGE AA projection app chooser v2", patched)
            self.assertIn("Choose Wireless Projection", patched)
            self.assertIn("Android Auto", patched)
            self.assertIn("CarPlay", patched)
            # The no-cable screen is the whole point: the panel must show while
            # nothing is projecting, and hide itself once a session starts.
            self.assertIn("visible: !idRoot.isViewShow && idRoot.projectionChoiceVisible", patched)
            self.assertNotIn("visible: idRoot.isViewShow", patched)
            self.assertIn("projectionChoiceVisible = true", patched)
            self.assertIn("projectionChoiceVisible = false", patched)  # the x dismisses it
            self.assertIn("ap/start?method=static&purpose=", patched)
            self.assertIn("channel=149", patched)
            self.assertIn("popup=patched surface=phone_projection_app rev=2", (rw / "popup.state").read_text())
            self.assertEqual(patched.count("{"), patched.count("}"))
            self.assertLess(patched.index("Choose Wireless Projection"), patched.index("function touchAreaResize"))
            subprocess.run(["sh", str(script), "revert"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertEqual(qml.read_text(), original)

    def test_v1_chooser_is_upgraded_without_stacking_two_panels(self) -> None:
        """A unit patched with v1 only showed the chooser inside a wired session.

        The upgrade has to roll the vendor file back to its backup first, or the
        app would carry two chooser panels (and the wired one would win).
        """
        with tempfile.TemporaryDirectory(prefix="aa-chooser-upgrade-") as temp:
            tempdir = Path(temp)
            qml = tempdir / "main.qml"
            original = projection_app_fixture()
            rw = tempdir / "rw"
            backup = rw / "backup" / "AppProjection-main.qml.orig"
            env = dict(os.environ, AA_RW_DIR=str(rw), AA_PROJECTION_POPUP_QML=str(qml))
            script = ROOT / "scripts" / "aa-popup-choice.sh"
            run = lambda: subprocess.run(["sh", str(script), "apply"], check=True, env=env,
                                        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            qml.write_text(original)
            run()
            v2 = qml.read_text()
            # Reconstruct a v1 file from the v2 result: the old marker and the old
            # session-only visibility.
            v1 = (v2.replace("chooser v2", "chooser")
                    .replace("visible: !idRoot.isViewShow", "visible: idRoot.isViewShow"))
            self.assertNotIn("chooser v2", v1)
            qml.write_text(v1)
            run()
            upgraded = qml.read_text()
            self.assertEqual(upgraded.count("Choose Wireless Projection"), 1, upgraded)
            self.assertEqual(upgraded.count("{"), upgraded.count("}"))
            self.assertIn("SCOURGE AA projection app chooser v2", upgraded)
            self.assertIn("visible: !idRoot.isViewShow && idRoot.projectionChoiceVisible", upgraded)
            self.assertEqual(backup.read_text(), original)

    def test_v1_chooser_without_a_backup_is_refused(self) -> None:
        """No backup means the upgrade cannot be done safely: refuse, leave the file."""
        with tempfile.TemporaryDirectory(prefix="aa-chooser-nobackup-") as temp:
            tempdir = Path(temp)
            qml = tempdir / "main.qml"
            rw = tempdir / "rw"
            env = dict(os.environ, AA_RW_DIR=str(rw), AA_PROJECTION_POPUP_QML=str(qml))
            script = ROOT / "scripts" / "aa-popup-choice.sh"
            qml.write_text(projection_app_fixture())
            subprocess.run(["sh", str(script), "apply"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            v1 = (qml.read_text().replace("chooser v2", "chooser")
                    .replace("visible: !idRoot.isViewShow", "visible: idRoot.isViewShow"))
            qml.write_text(v1)
            (rw / "backup" / "AppProjection-main.qml.orig").unlink()
            done = subprocess.run(["sh", str(script), "apply"], env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertNotEqual(done.returncode, 0)
            self.assertEqual(qml.read_text(), v1)

    def test_revert_leaves_a_repaved_vendor_file_alone(self) -> None:
        """An OTA that rewrote AppProjection/QML must not receive the stale backup."""
        with tempfile.TemporaryDirectory(prefix="aa-appchooser-") as temp:
            tempdir = Path(temp)
            qml = tempdir / "main.qml"
            qml.write_text(projection_app_fixture())
            rw = tempdir / "rw"
            env = dict(os.environ, AA_RW_DIR=str(rw), AA_PROJECTION_POPUP_QML=str(qml))
            script = ROOT / "scripts" / "aa-popup-choice.sh"
            subprocess.run(["sh", str(script), "apply"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            updated = "import QtQuick 2.0\nRectangle { /* new firmware, no patch */ }\n"
            qml.write_text(updated)
            subprocess.run(["sh", str(script), "revert"], check=True, env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            self.assertEqual(qml.read_text(), updated)
            self.assertIn("popup=absent", (rw / "popup.state").read_text())

    def test_app_chooser_backup_rotates_after_vendor_update(self) -> None:
        with tempfile.TemporaryDirectory(prefix="aa-appchooser-") as temp:
            tempdir = Path(temp)
            qml = tempdir / "main.qml"
            v1 = projection_app_fixture(1)
            qml.write_text(v1)
            rw = tempdir / "rw"
            backup = rw / "backup" / "AppProjection-main.qml.orig"
            env = dict(os.environ, AA_RW_DIR=str(rw), AA_PROJECTION_POPUP_QML=str(qml))
            script = ROOT / "scripts" / "aa-popup-choice.sh"
            run = lambda action: subprocess.run(
                ["sh", str(script), action], check=True, env=env,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            run("apply")
            self.assertEqual(backup.read_text(), v1)
            self.assertIn("surface=phone_projection_app", (rw / "popup.state").read_text())
            v2 = projection_app_fixture(2)
            qml.write_text(v2)
            run("apply")
            self.assertIn("SCOURGE AA projection app chooser", qml.read_text())
            self.assertEqual(backup.read_text(), v2)
            kept = backup.with_name(backup.name + "." + hashlib.md5(v1.encode()).hexdigest())
            self.assertTrue(kept.exists(), "the pre-update AppProjection source must be retained")
            self.assertEqual(kept.read_text(), v1)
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
