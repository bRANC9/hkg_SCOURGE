#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Build and verify the bttap preload shim against the HU's glibc 2.25."""
from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

MAX_GLIBC = (2, 25, 999)
HERE = Path(__file__).resolve().parent
SHIM = HERE / "shim.c"


class BuildError(RuntimeError):
    pass


def run(args: list[str]) -> str:
    try:
        result = subprocess.run(args, check=False, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                timeout=120)
    except OSError as error:
        raise BuildError(f"cannot run {args[0]}: {error}") from error
    if result.returncode:
        raise BuildError((result.stderr or result.stdout).strip())
    return result.stdout


def glibc_version(value: str) -> tuple[int, int, int]:
    match = re.fullmatch(r"GLIBC_(\d+)\.(\d+)(?:\.(\d+))?", value)
    if not match:
        raise BuildError(f"unexpected symbol version {value}")
    return (int(match.group(1)), int(match.group(2)),
            int(match.group(3) or 0))


def dynamic_info(path: Path) -> tuple[list[str], str, str]:
    output = run(["readelf", "-d", str(path)])
    needed = re.findall(r"\(NEEDED\)\s+Shared library: \[([^]]+)\]", output)
    soname_match = re.search(r"\(SONAME\)\s+Library soname: \[([^]]+)\]", output)
    return needed, soname_match.group(1) if soname_match else "", output


def verify(path: Path) -> tuple[str, list[str]]:
    header = run(["readelf", "-h", str(path)])
    if "Class:                             ELF64" not in header or \
       "Machine:                           Advanced Micro Devices X86-64" not in header:
        raise BuildError("shim must be ELF64 x86-64")
    needed, soname, dynamic = dynamic_info(path)
    if soname != "libbttap.so":
        raise BuildError(f"unexpected SONAME: {soname!r}")
    if set(needed) != {"libc.so.6", "libdl.so.2"}:
        raise BuildError(f"unexpected NEEDED libraries: {needed!r}")
    if "RPATH" in dynamic or "RUNPATH" in dynamic:
        raise BuildError("shim must not carry RPATH/RUNPATH")
    versions_output = run(["readelf", "--version-info", str(path)])
    if "GLIBC_PRIVATE" in versions_output:
        raise BuildError("shim imports GLIBC_PRIVATE")
    versions = sorted(set(re.findall(r"GLIBC_\d+\.\d+(?:\.\d+)?", versions_output)))
    parsed = [glibc_version(value) for value in versions]
    if parsed and max(parsed) > MAX_GLIBC:
        raise BuildError(f"shim needs {max(versions)}; target ceiling is GLIBC_2.25")
    return max(versions, key=glibc_version) if versions else "none", needed


def build(rootfs: Path, out: Path, cc: str) -> None:
    libdir = rootfs / "lib"
    libc = libdir / "libc-2.25.so"
    libdl = libdir / "libdl-2.25.so"
    for lib in (libc, libdl):
        if not lib.is_file():
            raise BuildError(f"target library missing: {lib}")
    if not SHIM.is_file():
        raise BuildError(f"shim source missing: {SHIM}")
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="bttap-build-") as temp:
        tempdir = Path(temp)
        obj = tempdir / "shim.o"
        candidate = tempdir / "libbttap.so"
        run([cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
             "-march=x86-64", "-mtune=generic", "-fPIC", "-c",
             str(SHIM), "-o", str(obj)])
        run([cc, "-nostdlib", "-shared", "-Wl,-soname,libbttap.so",
             "-Wl,-z,relro,-z,now,-z,noexecstack", "-Wl,--fatal-warnings",
             "-L", str(libdir), "-Wl,-rpath-link," + str(libdir),
             "-Wl,--no-as-needed", "-o", str(candidate), str(obj),
             "-l:libdl-2.25.so", "-l:libc-2.25.so"])
        max_version, _ = verify(candidate)
        os.chmod(candidate, 0o755)
        shutil.copyfile(candidate, out)
        os.chmod(out, 0o755)
    digest = hashlib.sha256(out.read_bytes()).hexdigest()
    print(f"BTTAP_BUILD=OK path={out} bytes={out.stat().st_size} "
          f"max_glibc={max_version} sha256={digest}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rootfs", type=Path, required=True,
                        help="decrypted target rootfs containing lib/*-2.25.so")
    parser.add_argument("--out", type=Path, required=True,
                        help="ignored output path for libbttap.so")
    parser.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    args = parser.parse_args()
    try:
        build(args.rootfs.resolve(), args.out.resolve(), args.cc)
    except BuildError as error:
        print(f"build_target: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
