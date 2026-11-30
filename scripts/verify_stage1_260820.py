#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Offline integrity checks for the generated 260820 normal-USB package.

This verifier is deliberately strict: it decrypts both payloads, extracts the
packaged rootfs, checks every updater stub and compares the package rootfs with
the stage-1 envelope the build just produced.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "payload"))
import patch_validators as pv  # noqa: E402

LOCK_KEYS = (
    "SCOURGE_FIRMWARE_ID",
    "GENUINE_ENVELOPE_SIZE",
    "GENUINE_BODY_SIZE",
    "WRAPPER_SIZE",
    "VER_ROOTFS_ROW_ID",
    "VER_WRAPPER_ROW_ID",
    "APPUPGRADE_PATCHED_SHA256",
)


def crc32(path):
    crc = 0
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 22), b""):
            crc = zlib.crc32(chunk, crc)
    return crc & 0xffffffff


def signed32(value):
    return value - (1 << 32) if value >= (1 << 31) else value


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def rows(ver):
    parsed = {}
    for line in Path(ver).read_text(encoding="utf-8").splitlines():
        fields = line.split("|")
        if len(fields) >= 6:
            parsed[(fields[0], fields[1])] = fields
    return parsed


def load_lock(path):
    script = 'source "$1"; ' + "; ".join(
        'printf "%%s\\n" "$%s"' % key for key in LOCK_KEYS)
    values = subprocess.check_output(
        ["bash", "-c", script, "bash", str(path)], text=True).splitlines()
    if len(values) != len(LOCK_KEYS):
        raise SystemExit("cannot read lock values from %s" % path)
    return dict(zip(LOCK_KEYS, values))


def decrypt(python, toctou, named, out, env):
    subprocess.run([python, str(toctou / "pizero/gen5w_decrypt.py"),
                    "decrypt", str(named), str(out), "--force"],
                   check=True, env=env, stdout=subprocess.DEVNULL)


BINARIES = {
    "appupgrade": "AppUpgrade",
    "scomo": "AppScomoDM",
    "dmclient": "AppDMClient",
    "launcher": "AppLauncher",
}


def check_stubs(root, kind, stub):
    data = (root / ("app/bin/" + BINARIES[kind])).read_bytes()
    size, patches = pv.KINDS_260820[kind][:2]
    if len(data) != size:
        raise SystemExit("%s size %d != %d" % (kind, len(data), size))
    for name, off, _expect in patches:
        if data[off:off + len(stub)] != stub:
            raise SystemExit("%s stub missing at %d" % (name, off))
    print("[PASS] %s: %d stubs" % (kind, len(patches)))


def verify_manifest(package):
    manifest = package / "MANIFEST.sha256"
    if not manifest.is_file():
        raise SystemExit("missing MANIFEST.sha256")
    subprocess.run(["sha256sum", "-c", "MANIFEST.sha256"], cwd=package,
                   check=True, stdout=subprocess.DEVNULL)
    print("[PASS] package manifest hashes")


def load_content_key():
    key = os.environ.get("TE2_CONTENT_KEY")
    if not key:
        key_file = ROOT / "config/key.local"
        if key_file.is_file():
            key = key_file.read_text().strip()
    if not key:
        raise SystemExit("TE2 key unavailable; set TE2_CONTENT_KEY or config/key.local")
    return key


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--package", type=Path, default=ROOT / "out/fw-260820/package_wrapper")
    parser.add_argument("--work", type=Path, default=ROOT / "work/build-260820")
    parser.add_argument("--stage1", type=Path, default=None)
    parser.add_argument("--stock", type=Path, default=ROOT / "work/fw-260820")
    parser.add_argument("--locks", type=Path, default=ROOT / "config/firmware_locks_260820.env")
    parser.add_argument("--toctou", type=Path, default=ROOT / "third_party/ioniq5-usb-toctou")
    args = parser.parse_args()
    package = args.package.resolve()
    stage1 = (args.stage1 or package.parent / "stage1.te2").resolve()
    lock = load_lock(args.locks.resolve())
    if not lock["SCOURGE_FIRMWARE_ID"].endswith("260820"):
        raise SystemExit("lock is not the 260820 profile")
    rootfs = package / "HU/images/mango-rootfs.tar.gz"
    wrapper = package / "AppUpgrade"
    ver = package / "IONIQ5_EU.ver"
    official_xml = args.stock.resolve() / ".lge.upgrade.xml"
    package_xml = package / ".lge.upgrade.xml"
    build_txt = package / "BUILD.txt"
    for path in (rootfs, wrapper, ver, stage1, official_xml, package_xml, build_txt):
        if not path.is_file():
            raise SystemExit("missing required file: %s" % path)
    if rootfs.stat().st_size != int(lock["GENUINE_ENVELOPE_SIZE"]):
        raise SystemExit("rootfs size does not match the lock")
    if wrapper.stat().st_size != int(lock["WRAPPER_SIZE"]):
        raise SystemExit("wrapper size does not match the lock")
    if sha256(rootfs) != sha256(stage1):
        raise SystemExit("packaged rootfs is not the stage-1 envelope built in this run")
    print("[PASS] packaged rootfs equals the stage-1 envelope")
    if package_xml.read_bytes() != official_xml.read_bytes():
        raise SystemExit("signed .lge.upgrade.xml changed")
    print("[PASS] signed .lge.upgrade.xml preserved")
    build_text = build_txt.read_text(encoding="utf-8")
    if "firmware_id=" + lock["SCOURGE_FIRMWARE_ID"] not in build_text:
        raise SystemExit("BUILD.txt firmware id missing")
    if "build_status=WIP" not in build_text:
        raise SystemExit("BUILD.txt does not mark the WIP status")
    print("[PASS] BUILD.txt identifies the 260820 WIP profile")

    parsed = rows(ver)
    header = ver.read_text(encoding="utf-8").splitlines()[0].split("|")
    if len(header) < 3 or header[2] != lock["SCOURGE_FIRMWARE_ID"]:
        raise SystemExit(".ver header version is not 260820")
    rootrow = parsed.get((r"IONIQ5_EU\HU\images", "mango-rootfs.tar.gz"))
    wraprow = parsed.get(("IONIQ5_EU", "AppUpgrade"))
    if not rootrow or not wraprow:
        raise SystemExit("required .ver rows missing")
    for label, row, path, expected_id in (
            ("rootfs", rootrow, rootfs, lock["VER_ROOTFS_ROW_ID"]),
            ("wrapper", wraprow, wrapper, lock["VER_WRAPPER_ROW_ID"])):
        actual_crc = crc32(path)
        if (row[2] != expected_id or
                int(row[3]) != signed32(actual_crc) or
                int(row[4]) != path.stat().st_size):
            raise SystemExit(".ver %s row does not describe its payload" % label)
        print("[PASS] .ver %s row id=%s crc=%d size=%d" %
              (label, row[2], signed32(actual_crc), path.stat().st_size))

    key = load_content_key()
    env = dict(os.environ, TE2_CONTENT_KEY=key)
    python = os.environ.get("PYTHON", sys.executable)
    with tempfile.TemporaryDirectory(prefix="verify-260820-") as tmp:
        tmp = Path(tmp)
        wrapper_named = tmp / "AppUpgrade"
        wrapper_named.symlink_to(wrapper)
        wrapper_plain = tmp / "AppUpgrade.plain"
        decrypt(python, args.toctou, wrapper_named, wrapper_plain, env)
        if sha256(wrapper_plain) != lock["APPUPGRADE_PATCHED_SHA256"]:
            raise SystemExit("wrapper plaintext does not match the pinned patched hash")
        print("[PASS] wrapper plaintext matches APPUPGRADE_PATCHED_SHA256")

        rootfs_named = tmp / "mango-rootfs.tar.gz"
        rootfs_named.symlink_to(rootfs)
        rootfs_plain = tmp / "rootfs.plain"
        decrypt(python, args.toctou, rootfs_named, rootfs_plain, env)
        if rootfs_plain.stat().st_size != int(lock["GENUINE_BODY_SIZE"]):
            raise SystemExit("rootfs plaintext size does not match the lock")
        subprocess.run(["gzip", "-t", str(rootfs_plain)], check=True)
        print("[PASS] packaged rootfs decrypts and gzip -t passes")

        extracted = tmp / "root"
        extracted.mkdir()
        members = [
            "./app/bin/AppUpgrade", "./app/bin/AppScomoDM",
            "./app/bin/AppDMClient", "./app/bin/AppLauncher",
            "./etc/smack_setup.sh", "./etc/smack_permissive",
            "./etc/initial_root/run_stuff_loader.sh",
            "./etc/systemd/system/initial-root-failsafe.service",
        ]
        subprocess.run(["tar", "-xzf", str(rootfs_plain), "-C", str(extracted)] + members,
                       check=True, stdout=subprocess.DEVNULL)
        if sha256(extracted / "app/bin/AppUpgrade") != sha256(wrapper_plain):
            raise SystemExit("rootfs AppUpgrade differs from the drive wrapper plaintext")
        check_stubs(extracted, "appupgrade", pv.STUB)
        check_stubs(extracted, "scomo", pv.STUB)
        check_stubs(extracted, "dmclient", pv.STUB)
        check_stubs(extracted, "launcher", pv.LAUNCHER_STUB)
        smack = (extracted / "etc/smack_setup.sh").read_text(encoding="utf-8")
        if "smack_permissive" not in smack:
            raise SystemExit("smack_setup.sh is not the permissive variant")
        if "Stage-4 SMACK flag" not in (extracted / "etc/smack_permissive").read_text(encoding="utf-8"):
            raise SystemExit("smack_permissive flag content is wrong")
        if "After=local-fs.target" not in (
                extracted / "etc/systemd/system/initial-root-failsafe.service").read_text(encoding="utf-8"):
            raise SystemExit("failsafe service is not hardened")
        print("[PASS] packaged rootfs carries all eleven stubs, SMACK flag and failsafe")

    verify_manifest(package)
    print("VERIFY 260820: OK (offline only; no VM or vehicle validation)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
