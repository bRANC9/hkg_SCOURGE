#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Exercise the host SSH controller, never a real head unit."""
import hashlib
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import unittest

DEPLOY = Path(__file__).resolve().parents[3] / "tools/wifi/deploy_hu.sh"


class SshDeployTests(unittest.TestCase):
    def test_backup_gates_payload_and_detached_install(self):
        for valid in (True, False):
            with self.subTest(valid=valid), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                payload = root / "payload"
                (payload / "payload").mkdir(parents=True)
                (payload / "backup").mkdir()
                (payload / "run_stuff.sh").write_text("exit 0\n")
                (payload / "payload/fixture").write_bytes(b"fixture")
                md5 = hashlib.md5(b"fixture").hexdigest()
                (payload / "manifest.md5").write_text(f"{md5}  payload/fixture\n")
                with tarfile.open(root / "before.tar", "w") as archive:
                    archive.add(payload / "payload/fixture", arcname="fixture")
                digest = hashlib.sha256((root / "before.tar").read_bytes()).hexdigest()
                (root / "before.sha256").write_text(f"{digest if valid else '0' * 64}  before.tar\n")
                ssh = root / "ssh"
                ssh.write_text(r'''#!/bin/sh
set -eu
[ "$*" != "" ]
for cmd do :; done
case "$cmd" in
    *mktemp*) echo /rw_data/wifi-ssh.ABC12345;;
    *'cat before.tar') cat "$FIXTURE/before.tar";;
    *'cat before.sha256') cat "$FIXTURE/before.sha256";;
    *'tar -xf -'*) tar -tf - >/dev/null; echo upload >> "$FIXTURE/trace";;
    'sh -s '*)
        body=$(cat)
        case "$body" in
            *'systemd-run --unit='*) echo queued >> "$FIXTURE/trace";;
            *'tar -cf'*) echo snapshot >> "$FIXTURE/trace";;
            *) exit 99;;
        esac;;
    *) exit 99;;
esac
''')
                ssh.chmod(0o700)
                env = dict(os.environ, PATH=f"{root}:{os.environ['PATH']}", FIXTURE=str(root))
                backup = root / "laptop"
                result = subprocess.run(
                    ["bash", str(DEPLOY), "install", "fixture@hu", "2222", str(payload), str(backup)],
                    input="INSTALL-WIFI-SSH\n", text=True, capture_output=True, env=env, timeout=10,
                )
                self.assertEqual(result.returncode == 0, valid, result.stderr)
                self.assertEqual((root / "trace").read_text().splitlines(),
                                 ["snapshot", "upload", "queued"] if valid else ["snapshot"])
                copies = list(backup.glob("*/before.tar"))
                self.assertEqual(len(copies), 1)
                self.assertEqual(copies[0].read_bytes(), (root / "before.tar").read_bytes())
                self.assertEqual(copies[0].stat().st_mode & 0o777, 0o600)


if __name__ == "__main__":
    unittest.main()
