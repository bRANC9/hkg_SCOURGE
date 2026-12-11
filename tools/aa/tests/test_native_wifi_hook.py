#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Offline ABI/guard check for the experimental AppProjection callback hook."""
from __future__ import annotations

import os
import re
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "tools/aa/native_wifi_projection_hook.c"
ROOTFS_LIB = ROOT / "work/rootfs/lib"
APP_PROJECTION = ROOT / "work/rootfs/app/bin/AppProjection"
NATIVE_LIB = ROOT / "work/rootfs/app/lib/liblinux-head-unit.so"


def run(*args: str) -> str:
    result = subprocess.run(args, check=False, text=True, capture_output=True)
    if result.returncode:
        raise AssertionError(result.stderr or result.stdout)
    return result.stdout


class NativeWifiHookBuildTest(unittest.TestCase):
    def test_pinned_appprojection_import_surface(self) -> None:
        if not APP_PROJECTION.is_file() or not NATIVE_LIB.is_file():
            self.skipTest("matching AppProjection/rootfs library are not present")
        imports = run("nm", "-D", "--undefined-only", "-C", str(APP_PROJECTION))
        app_notes = run("readelf", "-n", str(APP_PROJECTION))
        lib_notes = run("readelf", "-n", str(NATIVE_LIB))
        needed = run("readelf", "-d", str(APP_PROJECTION))
        self.assertIn("CAndroidAutoInterface::init(unsigned int)", imports)
        self.assertIn("CAndroidAutoInterface::CAndroidAutoInterface(bool)", imports)
        self.assertNotIn("setInstanceIWifiProjectionServiceCB", imports)
        self.assertIn("liblinux-head-unit.so", needed)
        self.assertIn("cc44b1a8260ed34a0a448dfe18f99d4630d337e9", app_notes)
        self.assertIn("1426a62bcaa73c2cb20fbc7e61a931f3a39997fc", lib_notes)

    def test_builds_against_hu_glibc_and_is_fail_closed(self) -> None:
        required = [ROOTFS_LIB / "libc-2.25.so", ROOTFS_LIB / "libdl-2.25.so"]
        if not all(path.is_file() for path in required):
            self.skipTest("decrypted HU glibc 2.25 libraries are not present")
        with tempfile.TemporaryDirectory(prefix="aa-native-hook-test-") as temp:
            obj = Path(temp) / "hook.o"
            so = Path(temp) / "libaa_native_hook.so"
            run("gcc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fPIC", "-c", str(SOURCE), "-o", str(obj))
            run("gcc", "-nostdlib", "-shared", "-Wl,-soname,libaa_native_hook.so",
                "-Wl,-z,relro,-z,now,-z,noexecstack", "-L", str(ROOTFS_LIB),
                "-Wl,-rpath-link," + str(ROOTFS_LIB), "-Wl,--no-as-needed",
                "-o", str(so), str(obj), "-l:libdl-2.25.so", "-l:libc-2.25.so")
            dyn = run("readelf", "-d", str(so))
            syms = run("nm", "-D", "--defined-only", str(so))
            versions = run("readelf", "--version-info", str(so))
            source = SOURCE.read_text(encoding="utf-8")
            native_symbols = run("nm", "-D", "--defined-only", "-C", str(NATIVE_LIB))
            self.assertRegex(native_symbols,
                             r"000000000006c280 T CWifiProjectionServiceInterface::CWifiProjectionServiceInterface")
            self.assertRegex(native_symbols,
                             r"0000000000069c10 T CAndroidAutoInterface::setInstanceIWifiProjectionServiceCB")
            self.assertIn("WIFI_INTERFACE_CTOR 0x6c280u", source)
            self.assertIn("SET_WIFI_CALLBACK  0x69c10u", source)
            self.assertIn("_ZN21CAndroidAutoInterface4initEj", syms)
            self.assertIn("libaa_native_hook.so", dyn)
            self.assertNotRegex(dyn, r"RPATH|RUNPATH")
            self.assertIn("/rw_data/aa/native_projection_enable", source)
            self.assertIn("CALLBACK_ABI_CONFIRMED 0", source)
            self.assertIn("1426a62bcaa73c2cb20fbc7e61a931f3a39997fc", source)
            glibc = [tuple(map(int, (a, b, c or 0))) for a, b, c in
                     re.findall(r"GLIBC_(\d+)\.(\d+)(?:\.(\d+))?", versions)]
            self.assertTrue(glibc, "expected target GLIBC symbol versions")
            self.assertLessEqual(max(glibc), (2, 25, 999))

            # Exercise ELF symbol interposition and RTLD_NEXT pass-through in a
            # non-AppProjection process (the opt-in native callback must stay off).
            provider = Path(temp) / "provider.c"
            driver = Path(temp) / "driver.c"
            provider.write_text(
                "int _ZN21CAndroidAutoInterface4initEj(void *self, unsigned id) "
                "{ return self != 0 ? (int)id + 7 : 0; }\n", encoding="utf-8")
            driver.write_text(
                "#include <stdio.h>\n"
                "extern int _ZN21CAndroidAutoInterface4initEj(void *, unsigned);\n"
                "int main(void) { int self=1; int rc = "
                "_ZN21CAndroidAutoInterface4initEj(&self,35); "
                "printf(\"interposed=%d\\n\", rc); return rc == 42 ? 0 : 1; }\n",
                encoding="utf-8")
            provider_so = Path(temp) / "libnative_provider.so"
            harness = Path(temp) / "native_hook_driver"
            run("gcc", "-fPIC", "-shared", "-o", str(provider_so), str(provider))
            run("gcc", "-o", str(harness), str(driver), "-L", temp,
                "-lnative_provider", "-Wl,-rpath," + temp)
            result = subprocess.run([str(harness)], check=False, text=True,
                                    capture_output=True,
                                    env={**os.environ, "LD_PRELOAD": str(so)})
            self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
            self.assertIn("interposed=42", result.stdout)


if __name__ == "__main__":
    unittest.main()
