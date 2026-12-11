#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Host test for the passive callback-setter LD_PRELOAD observer."""
from __future__ import annotations

import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "tools/aa/native_wifi_callback_observer.c"
INTERFACE = "_ZN21CAndroidAutoInterface35setInstanceIWifiProjectionServiceCBEP24IWifiProjectionServiceCB"
MAIN = "_ZN16CAndroidAutoMain35setInstanceIWifiProjectionServiceCBEP24IWifiProjectionServiceCB"
MAIN_WIFI = "_ZN16CAndroidAutoMain21setWifiConnectionInfoERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEERK8WifiInfo"
WRAPPER_WIFI = "_ZN31CWifiProjectionServiceInterface21setWifiConnectionInfoERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEERK8WifiInfo"


def run(*args: str) -> None:
    result = subprocess.run(args, check=False, text=True, capture_output=True)
    if result.returncode:
        raise AssertionError(result.stderr or result.stdout)


class NativeWifiCallbackObserverTest(unittest.TestCase):
    def test_records_and_passes_through_both_setters(self) -> None:
        with tempfile.TemporaryDirectory(prefix="aa-wifi-observer-") as temp:
            directory = Path(temp)
            provider = directory / "provider.c"
            driver = directory / "driver.c"
            observer_so = directory / "libobserver.so"
            provider_so = directory / "libprovider.so"
            executable = directory / "AppProjection"
            unrelated = directory / "OtherProcess"
            observer_log = directory / "observer.log"
            provider.write_text(
                "static void *seen[8];\n"
                f"void interface_set(void *, void *) __asm__(\"{INTERFACE}\");\n"
                "void interface_set(void *s, void *c) { seen[0]=s; seen[1]=c; }\n"
                f"void main_set(void *, void *) __asm__(\"{MAIN}\");\n"
                "void main_set(void *s, void *c) { seen[2]=s; seen[3]=c; }\n"
                f"void main_wifi(void *, const void *, const void *) __asm__(\"{MAIN_WIFI}\");\n"
                "void main_wifi(void *s, const void *p, const void *i) { seen[4]=s; seen[5]=(void *)p; seen[6]=(void *)i; }\n"
                f"void wrapper_wifi(void *, const void *, const void *) __asm__(\"{WRAPPER_WIFI}\");\n"
                "void wrapper_wifi(void *s, const void *p, const void *i) { seen[7]=s; seen[0]=(void *)p; seen[1]=(void *)i; }\n"
                "void *seen_at(unsigned i) { return seen[i]; }\n",
                encoding="utf-8")
            driver.write_text(
                f"extern void interface_set(void *, void *) __asm__(\"{INTERFACE}\");\n"
                f"extern void main_set(void *, void *) __asm__(\"{MAIN}\");\n"
                f"extern void main_wifi(void *, const void *, const void *) __asm__(\"{MAIN_WIFI}\");\n"
                f"extern void wrapper_wifi(void *, const void *, const void *) __asm__(\"{WRAPPER_WIFI}\");\n"
                "extern void *seen_at(unsigned);\n"
                "int main(void) { int a=1,b=2,c=3,d=4,e=5; "
                "char secret[]=\"SSID=test;PSK=must-not-log\"; "
                "interface_set(&a,&b); main_set(&c,&d); "
                "main_wifi(&e,secret,secret); wrapper_wifi(&a,secret,secret); "
                "return seen_at(2)==&c && seen_at(3)==&d && "
                "seen_at(4)==&e && seen_at(5)==secret && seen_at(6)==secret && "
                "seen_at(7)==&a && seen_at(0)==secret && seen_at(1)==secret ? 0 : 1; }\n",
                encoding="utf-8")
            log_macro = f'-DAA_WIFI_OBSERVER_LOG_PATH="{observer_log}"'
            run("gcc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fPIC", "-shared", "-o", str(observer_so), log_macro, str(SOURCE), "-ldl")
            run("gcc", "-fPIC", "-shared", "-o", str(provider_so), str(provider))
            for program in (executable, unrelated):
                run("gcc", "-o", str(program), str(driver), "-L", temp, "-lprovider",
                    "-Wl,-rpath," + temp)
            env = {**os.environ, "LD_PRELOAD": str(observer_so),
                   "AA_WIFI_OBSERVER_TRACE_LOADS": "1"}
            result = subprocess.run([str(unrelated)], check=False, text=True,
                                    capture_output=True, env=env)
            self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
            self.assertTrue(observer_log.exists(), "load tracing should log the ignored process")
            self.assertEqual(observer_log.read_text(encoding="utf-8").count("target=0"), 1)
            self.assertEqual(observer_log.read_text(encoding="utf-8").count("aa-wifi-callback-observer:"), 1)
            result = subprocess.run([str(executable)], check=False, text=True,
                                    capture_output=True, env=env)
            self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
            log = observer_log.read_text(encoding="utf-8")
            self.assertIn("CAndroidAutoInterface", log)
            self.assertIn("CAndroidAutoMain", log)
            self.assertEqual(log.count("aa-wifi-callback-observer:"), 6)
            self.assertEqual(log.count("loaded target=0"), 1)
            self.assertEqual(log.count("loaded target=1"), 1)
            self.assertEqual(log.count("caller=0x"), 4)
            self.assertEqual(log.count("readable=1"), 2)
            self.assertIn("CAndroidAutoMain::setWifiConnectionInfo", log)
            self.assertIn("CWifiProjectionServiceInterface::setWifiConnectionInfo", log)
            self.assertNotIn("SSID=test", log)
            self.assertNotIn("must-not-log", log)

    def test_builds_against_hu_glibc(self) -> None:
        rootfs_lib = ROOT / "work/rootfs/lib"
        libc = rootfs_lib / "libc-2.25.so"
        libdl = rootfs_lib / "libdl-2.25.so"
        if not libc.is_file() or not libdl.is_file():
            self.skipTest("decrypted HU glibc 2.25 libraries are not present")
        with tempfile.TemporaryDirectory(prefix="aa-wifi-observer-target-") as temp:
            obj = Path(temp) / "observer.o"
            so = Path(temp) / "libaa_wifi_callback_observer.so"
            run("gcc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fPIC", "-c", str(SOURCE), "-o", str(obj))
            run("gcc", "-nostdlib", "-shared", "-Wl,-z,relro,-z,now,-z,noexecstack",
                "-L", str(rootfs_lib), "-Wl,-rpath-link," + str(rootfs_lib),
                "-Wl,--no-as-needed", "-o", str(so), str(obj),
                "-l:libdl-2.25.so", "-l:libc-2.25.so")
            dynamic = subprocess.run(["readelf", "-d", str(so)], check=True,
                                     text=True, capture_output=True).stdout
            versions = subprocess.run(["readelf", "--version-info", str(so)], check=True,
                                      text=True, capture_output=True).stdout
            self.assertNotRegex(dynamic, r"RPATH|RUNPATH")
            import re
            glibc = [tuple(map(int, (a, b, c or 0))) for a, b, c in
                     re.findall(r"GLIBC_(\d+)\.(\d+)(?:\.(\d+))?", versions)]
            self.assertTrue(glibc, "expected target GLIBC symbol versions")
            self.assertLessEqual(max(glibc), (2, 25, 999))


if __name__ == "__main__":
    unittest.main()
