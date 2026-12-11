#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Build and exercise the real TLS provider against a local fake phone.

The temporary self-signed certificate is test-only. No credentials enter the
package or repository. Requires the host OpenSSL development package.
"""
from __future__ import annotations

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TEST = ROOT / "tests" / "aa_tls_openssl_test.c"
PROVIDER = ROOT / "transport" / "aa_tls_openssl.c"
SEAM = ROOT / "src" / "aa_tls.c"


def main() -> int:
    openssl = shutil.which("openssl")
    pkg_config = shutil.which("pkg-config")
    if not openssl or not pkg_config:
        print("aa_tls_openssl: SKIP (openssl CLI or pkg-config unavailable)")
        return 0
    flags = subprocess.run(
        [pkg_config, "--cflags", "--libs", "openssl"],
        check=False, capture_output=True, text=True,
    )
    if flags.returncode != 0:
        print("aa_tls_openssl: SKIP (OpenSSL development package unavailable)")
        return 0

    with tempfile.TemporaryDirectory(prefix="aa-tls-openssl-") as temp:
        directory = Path(temp)
        cert = directory / "phone-test-cert.pem"
        key = directory / "phone-test-key.pem"
        bad_cert = directory / "untrusted-test-ca.pem"
        bad_key = directory / "untrusted-test-key.pem"
        config = directory / "openssl-test.cnf"
        config.write_text(
            "[req]\n"
            "prompt = no\n"
            "distinguished_name = dn\n"
            "x509_extensions = v3_req\n"
            "default_md = sha256\n"
            "[dn]\n"
            "CN = aa-phone\n"
            "[v3_req]\n"
            "basicConstraints = critical,CA:TRUE\n"
            "keyUsage = critical,digitalSignature,keyEncipherment,keyCertSign\n"
            "extendedKeyUsage = serverAuth,clientAuth\n"
            "subjectAltName = DNS:aa-phone\n"
        )
        common = [openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                  "-days", "1", "-config", str(config)]
        subprocess.run(common + ["-keyout", str(key), "-out", str(cert)],
                       check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        subprocess.run(common + ["-keyout", str(bad_key), "-out", str(bad_cert)],
                       check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

        binary = directory / "aa_tls_openssl_test"
        compiler = os.environ.get("CC", "cc")
        command = [
            compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic",
            "-Wshadow", "-Wstrict-prototypes", "-Wmissing-prototypes",
            "-Wunused-const-variable=1", "-o", str(binary),
            str(TEST), str(PROVIDER), str(SEAM),
            *shlex.split(flags.stdout),
        ]
        subprocess.run(command, check=True, timeout=120)
        subprocess.run([str(binary), str(cert), str(key), str(cert), str(bad_cert)],
                       check=True, timeout=30)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
