#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Build and verify libaa_bootstrap.so against the HU's glibc 2.25.

The shim runs inside the vendor vbtd, so it must match the unit ABI rather than
the build host's glibc.  The link is deliberately explicit: libc/libdl from the
target rootfs, no RPATH, no GLIBC_PRIVATE and no symbol newer than 2.25.
"""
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
ROOT = Path(__file__).resolve().parents[2]
AA = ROOT / "packages" / "aa" / "src"
SOURCES = [
    ROOT / "tools" / "aa" / "aa_bootstrap.c",
    AA / "aa_btboot.c",
    AA / "aa_proto.c",
    AA / "aa_ap.c",
    AA / "aa_sdp.c",
    AA / "aa_rfcomm.c",
    AA / "aa_hfp_ag.c",
]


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


def verify(path: Path) -> str:
    header = run(["readelf", "-h", str(path)])
    if "Class:                             ELF64" not in header or \
            "Machine:                           Advanced Micro Devices X86-64" not in header:
        raise BuildError("shim must be ELF64 x86-64")
    dynamic = run(["readelf", "-d", str(path)])
    needed = re.findall(r"\(NEEDED\)\s+Shared library: \[([^]]+)\]", dynamic)
    soname = re.search(r"\(SONAME\)\s+Library soname: \[([^]]+)\]", dynamic)
    if not soname or soname.group(1) != "libaa_bootstrap.so":
        raise BuildError(f"unexpected SONAME: {soname.group(1) if soname else None!r}")
    if set(needed) != {"libc.so.6", "libdl.so.2", "libpthread.so.0"}:
        raise BuildError(f"unexpected NEEDED libraries: {needed!r}")
    if "RPATH" in dynamic or "RUNPATH" in dynamic:
        raise BuildError("shim must not carry RPATH/RUNPATH")
    symbols = run(["readelf", "--dyn-syms", str(path)])
    if "__isoc23_" in symbols:
        raise BuildError("shim imports a host-glibc __isoc23 symbol; target glibc 2.25 does not export it")
    versions_output = run(["readelf", "--version-info", str(path)])
    if "GLIBC_PRIVATE" in versions_output:
        raise BuildError("shim imports GLIBC_PRIVATE")
    versions = sorted(set(re.findall(r"GLIBC_\d+\.\d+(?:\.\d+)?", versions_output)))
    parsed = [glibc_version(value) for value in versions]
    if parsed and max(parsed) > MAX_GLIBC:
        raise BuildError(f"shim needs {max(versions)}; target ceiling is GLIBC_2.25")
    return max(versions, key=glibc_version) if versions else "none"


def build(rootfs: Path, out: Path, cc: str) -> None:
    libdir = rootfs / "lib"
    libc = libdir / "libc-2.25.so"
    libdl = libdir / "libdl-2.25.so"
    libpthread = libdir / "libpthread-2.25.so"
    for lib in (libc, libdl, libpthread):
        if not lib.is_file():
            raise BuildError(f"target library missing: {lib}")
    for source in SOURCES:
        if not source.is_file():
            raise BuildError(f"source missing: {source}")
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="aa-bootstrap-build-") as temp:
        tempdir = Path(temp)
        objects = []
        for index, source in enumerate(SOURCES):
            obj = tempdir / f"aa_bootstrap_{index}.o"
            run([cc, "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror",
                 "-Wno-unused-parameter", "-march=x86-64", "-mtune=generic",
                 "-fPIC", "-c", str(source), "-o", str(obj)])
            objects.append(str(obj))
        candidate = tempdir / "libaa_bootstrap.so"
        run([cc, "-nostdlib", "-shared", "-Wl,-soname,libaa_bootstrap.so",
             "-Wl,-z,relro,-z,now,-z,noexecstack", "-Wl,--fatal-warnings",
             "-L", str(libdir), "-Wl,-rpath-link," + str(libdir),
             "-Wl,--no-as-needed", "-o", str(candidate), *objects,
             "-l:libpthread-2.25.so", "-l:libdl-2.25.so", "-l:libc-2.25.so"])
        max_version = verify(candidate)
        os.chmod(candidate, 0o755)
        shutil.copyfile(candidate, out)
        os.chmod(out, 0o755)
    digest = hashlib.sha256(out.read_bytes()).hexdigest()
    print(f"AA_BOOTSTRAP_BUILD=OK path={out} bytes={out.stat().st_size} "
          f"max_glibc={max_version} sha256={digest}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rootfs", type=Path, required=True,
                        help="decrypted target rootfs containing lib/*-2.25.so")
    parser.add_argument("--out", type=Path, required=True,
                        help="ignored output path for libaa_bootstrap.so")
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
