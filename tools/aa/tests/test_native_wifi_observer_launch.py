#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Host tests for the manually invoked, hash-gated observer launcher."""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
SCRIPT = ROOT / "tools/aa/native_wifi_observer_launch.sh"
OBSERVER = ROOT / "work/aa-native-wifi-callback-observer.so"
HU_ROOT = ROOT / "work/rootfs"


def run(*args: str, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(args, check=False, text=True, capture_output=True, env=env)


class NativeWifiObserverLauncherTest(unittest.TestCase):
    def prepare(self, root: Path, temp: Path, mismatch_app: bool = False) -> dict[str, str]:
        (root / "app/bin").mkdir(parents=True)
        (root / "app/lib").mkdir(parents=True)
        rw = temp / "rw_data"
        rw.mkdir()
        shutil.copyfile(HU_ROOT / "app/bin/AppLauncher.sh", root / "app/bin/AppLauncher.sh")
        if mismatch_app:
            (root / "app/bin/AppProjection").write_text("wrong build\n", encoding="utf-8")
        else:
            (root / "app/bin/AppProjection").symlink_to(HU_ROOT / "app/bin/AppProjection")
        (root / "app/lib/liblinux-head-unit.so").symlink_to(
            HU_ROOT / "app/lib/liblinux-head-unit.so")
        app = root / "app/bin/AppLauncher"
        app.write_text("\n".join([
            "#!/bin/sh",
            '[ "$1" = 3 ] || exit 20',
            '[ "$LD_PRELOAD" = "/usr/lib/libEGL.so.1:$AA_OBSERVER_RW_DIR/aa-native-wifi-callback-observer.so" ] || exit 21',
            '[ "$LD_LIBRARY_PATH" = "$AA_OBSERVER_HU_ROOT/app/lib:/navi/navi/Lib" ] || exit 22',
            '[ "$QT_QPA_PLATFORM" = wayland ] || exit 23',
            "printf 'APP_LAUNCHER_ENV_OK\\n' > \"$TEST_MARKER\"",
        ]) + "\n", encoding="utf-8")
        app.chmod(0o755)
        stubbin = temp / "bin"
        stubbin.mkdir()
        fake_id = stubbin / "id"
        fake_id.write_text("#!/bin/sh\nprintf '0\\n'\n", encoding="utf-8")
        fake_id.chmod(0o755)
        fake_systemctl = temp / "systemctl"
        fake_systemctl.write_text(
            "#!/bin/sh\n[ \"$1\" = is-active ] || exit 9\necho inactive\n",
            encoding="utf-8")
        fake_systemctl.chmod(0o755)
        mounts = temp / "mounts"
        mounts.write_text(f"/dev/test {rw} ext4 rw,relatime 0 0\n", encoding="utf-8")
        marker = temp / "launcher-marker"
        env = {**os.environ,
               "PATH": str(stubbin) + os.pathsep + os.environ.get("PATH", "/usr/bin:/bin"),
               "AA_OBSERVER_HU_ROOT": str(root),
               "AA_OBSERVER_RW_DIR": str(rw),
               "AA_OBSERVER_SYSTEMCTL": str(fake_systemctl),
               "AA_OBSERVER_MOUNTS_FILE": str(mounts),
               "TEST_MARKER": str(marker)}
        return {"env": env, "rw": str(rw), "marker": str(marker)}

    def test_launches_with_scoped_preload_and_atomic_copy(self) -> None:
        with tempfile.TemporaryDirectory(prefix="aa-observer-launch-") as temp_name:
            temp = Path(temp_name)
            root = temp / "root"
            root.mkdir()
            setup = self.prepare(root, temp)
            result = run("sh", str(SCRIPT), str(OBSERVER), env=setup["env"])
            self.assertEqual(result.returncode, 0, result.stderr or result.stdout)
            self.assertIn("AppLauncher returned rc=0", result.stdout)
            self.assertIn("APP_LAUNCHER_ENV_OK", Path(setup["marker"]).read_text())
            destination = Path(setup["rw"]) / "aa-native-wifi-callback-observer.so"
            self.assertEqual(destination.read_bytes(), OBSERVER.read_bytes())
            log = (Path(setup["rw"]) / "aa-native-wifi-callback-observer.log").read_text()
            self.assertIn("observer session start", log)
            self.assertIn("observer session end", log)

    def test_refuses_unpinned_appprojection_before_copy(self) -> None:
        with tempfile.TemporaryDirectory(prefix="aa-observer-launch-gate-") as temp_name:
            temp = Path(temp_name)
            root = temp / "root"
            root.mkdir()
            setup = self.prepare(root, temp, mismatch_app=True)
            result = run("sh", str(SCRIPT), str(OBSERVER), env=setup["env"])
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("AppProjection hash mismatch", result.stderr)
            self.assertFalse((Path(setup["rw"]) / "aa-native-wifi-callback-observer.so").exists())


if __name__ == "__main__":
    unittest.main()
