#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Build/verify a local, WIP Wireless AA HU test bundle from owner firmware."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import sys
import tempfile
from typing import Any

ROOT = Path(__file__).resolve().parents[2]
PINNED_STOCK = {
    "app/lib/liblinux-head-unit.so": "11048155923138422fa3028017172761d6b40810d344d697e87669336ec95267",
    "app/bin/vbtd-51": "55e21d077082e97f56fb113a1d3b216c0f2e63aa02fc4cd754a6593bc6cec9e0",
    "app/bin/AppProjection": "8f0096bcc0734d4c9766c15bac54c42f302ed7057182c2573b5ac543913960e3",
}
UPSTREAM_REPOSITORY = "https://github.com/rastalr/gen5w-wireless-aa"
UPSTREAM_PIN = "85ae4cfa010f343df90bf9de43955e290d9e92ff"
LOCAL_PATCH = "native-aa-delta-v4.patch"
ARTIFACT_NAMES = (
    "liblinux-head-unit.candidate.so",
    "vbtd-51.spp-tap.candidate",
    "aa_vbtd_spp_daemon.target",
    "aa_native_relay.target",
    "wireless_hu_runtime.sh",
    "wireless_aa_keepalive.sh",
)
BUNDLE_SCHEMA = 2


class BundleError(RuntimeError):
    """An input or generated bundle failed a fail-closed validation."""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def stock_hashes(rootfs: Path) -> dict[str, str]:
    rootfs = rootfs.resolve(strict=True)
    result: dict[str, str] = {}
    failures: list[str] = []
    for relative, expected in PINNED_STOCK.items():
        path = rootfs / relative
        if not path.is_file():
            failures.append(f"missing {relative}")
            continue
        actual = sha256_file(path)
        result[relative] = actual
        if actual != expected:
            failures.append(f"{relative}: expected {expected}, got {actual}")
    if failures:
        raise BundleError("stock rootfs hash gate failed: " + "; ".join(failures))
    return result


def safe_artifact_path(bundle: Path, name: str) -> Path:
    parsed = PurePosixPath(name)
    if parsed.is_absolute() or len(parsed.parts) != 1 or parsed.name in ("", ".", ".."):
        raise BundleError(f"unsafe artifact path in bundle manifest: {name!r}")
    path = bundle / parsed.name
    if path.is_symlink() or not path.is_file():
        raise BundleError(f"bundle artifact missing or not a regular file: {name}")
    return path


def verify_bundle(bundle_dir: Path) -> dict[str, Any]:
    bundle = bundle_dir.resolve(strict=True)
    manifest_path = bundle / "bundle.json"
    if manifest_path.is_symlink():
        raise BundleError("bundle.json must be a regular file")
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise BundleError(f"cannot read bundle.json: {exc}") from exc
    if manifest.get("schema") != BUNDLE_SCHEMA:
        raise BundleError("unsupported Wireless AA bundle schema")
    if manifest.get("validation") != "WIP_NOT_CAR_VALIDATED":
        raise BundleError("bundle validation state is not the expected WIP marker")
    expected_source = {"repository": UPSTREAM_REPOSITORY, "commit": UPSTREAM_PIN, "local_patch": LOCAL_PATCH}
    if manifest.get("upstream_source") != expected_source:
        raise BundleError("bundle upstream source provenance does not match the pinned build")
    stock_inputs = manifest.get("stock_inputs")
    if not isinstance(stock_inputs, dict) or set(stock_inputs) != set(PINNED_STOCK):
        raise BundleError("bundle stock-input manifest does not match the pinned OEM file set")
    for relative, expected in PINNED_STOCK.items():
        entry = stock_inputs.get(relative)
        if not isinstance(entry, dict) or entry.get("sha256") != expected:
            raise BundleError(f"bundle does not record the pinned stock hash for {relative}")
    artifacts = manifest.get("artifacts")
    if not isinstance(artifacts, dict) or set(artifacts) != set(ARTIFACT_NAMES):
        raise BundleError("bundle artifact set does not match the installer contract")
    for name in ARTIFACT_NAMES:
        path = safe_artifact_path(bundle, name)
        expected = artifacts[name]
        if not isinstance(expected, str) or sha256_file(path) != expected:
            raise BundleError(f"bundle artifact SHA-256 mismatch: {name}")
    sums_path = bundle / "SHA256SUMS"
    if sums_path.is_symlink():
        raise BundleError("SHA256SUMS must be a regular file")
    try:
        entries = [line.split("  ", 1) for line in sums_path.read_text(encoding="ascii").splitlines()]
    except (OSError, UnicodeError) as exc:
        raise BundleError(f"cannot read SHA256SUMS: {exc}") from exc
    expected_files = set(ARTIFACT_NAMES) | {"bundle.json"}
    seen: set[str] = set()
    for parts in entries:
        if len(parts) != 2 or len(parts[0]) != 64:
            raise BundleError("malformed SHA256SUMS entry")
        digest, name = parts
        path = bundle / name
        if name not in expected_files or name in seen or path.is_symlink() or not path.is_file():
            raise BundleError(f"unexpected or duplicate file in SHA256SUMS: {name}")
        if sha256_file(path) != digest:
            raise BundleError(f"SHA256SUMS mismatch: {name}")
        seen.add(name)
    if seen != expected_files:
        raise BundleError("SHA256SUMS does not cover the complete bundle")
    return manifest


def run(command: list[str], *, env: dict[str, str] | None = None) -> None:
    subprocess.run(command, cwd=ROOT, env=env, check=True)


def build_bundle(stock_rootfs: Path, reference_rootfs: Path | None, output: Path) -> Path:
    stock_rootfs = stock_rootfs.resolve(strict=True)
    source_hashes = stock_hashes(stock_rootfs)
    reference_hashes = None
    if reference_rootfs is not None:
        reference_rootfs = reference_rootfs.resolve(strict=True)
        reference_hashes = stock_hashes(reference_rootfs)
        if source_hashes != reference_hashes:
            raise BundleError("factory rootfs does not match the original-repository reference rootfs")

    output = output.expanduser().absolute()
    if output.exists() or output.is_symlink():
        raise BundleError(f"output already exists; choose a fresh path: {output}")
    if output == stock_rootfs or stock_rootfs in output.parents:
        raise BundleError("output must not be inside the supplied OEM rootfs")
    if reference_rootfs is not None and (output == reference_rootfs or reference_rootfs in output.parents):
        raise BundleError("output must not be inside the original-repository reference rootfs")
    output.parent.mkdir(parents=True, exist_ok=True)

    runtime_script = ROOT / "tools/aa/wireless_hu_runtime.sh"
    keepalive_script = ROOT / "tools/aa/wireless_aa_keepalive.sh"
    if not runtime_script.is_file():
        raise BundleError("HU runtime script is missing from this checkout")
    if not keepalive_script.is_file():
        raise BundleError("HU SPP keepalive script is missing from this checkout")

    with tempfile.TemporaryDirectory(prefix="wireless-aa-build-", dir=output.parent) as temp_name:
        temp = Path(temp_name)
        candidate_out = temp / "candidates"
        target_out = temp / "targets"
        candidate_out.mkdir()
        target_out.mkdir()
        env = os.environ.copy()
        env["AA_NATIVE_ROOTFS"] = str(stock_rootfs)
        env["AA_NATIVE_OUT"] = str(candidate_out)
        run(["bash", str(ROOT / "packages/aa/scripts/build_native_candidates.sh")], env=env)
        run([
            "make", "-C", str(ROOT / "packages/aa"),
            "target-aa-vbtd-spp-daemon", "target-aa-native-relay",
            f"AA_NATIVE_TARGET_OUT={target_out}",
        ])

        sources = {
            "liblinux-head-unit.candidate.so": candidate_out / "liblinux-head-unit.candidate.so",
            "vbtd-51.spp-tap.candidate": candidate_out / "vbtd-51.spp-tap.candidate",
            "aa_vbtd_spp_daemon.target": target_out / "aa_vbtd_spp_daemon.target",
            "aa_native_relay.target": target_out / "aa_native_relay.target",
            "wireless_hu_runtime.sh": runtime_script,
            "wireless_aa_keepalive.sh": keepalive_script,
        }
        for name, path in sources.items():
            if not path.is_file() or path.is_symlink():
                raise BundleError(f"expected regular build artifact missing: {name}")

        output.mkdir(mode=0o700)
        try:
            artifact_hashes: dict[str, str] = {}
            for name, path in sources.items():
                dest = output / name
                shutil.copyfile(path, dest)
                dest.chmod(0o755)
                artifact_hashes[name] = sha256_file(dest)
            manifest: dict[str, Any] = {
                "schema": BUNDLE_SCHEMA,
                "validation": "WIP_NOT_CAR_VALIDATED",
                "description": "Experimental Wireless AA in-session test bundle; not a production installer.",
                "upstream_source": {"repository": UPSTREAM_REPOSITORY, "commit": UPSTREAM_PIN, "local_patch": LOCAL_PATCH},
                "stock_inputs": {
                    relative: {"sha256": digest, "reference_match": reference_hashes is not None}
                    for relative, digest in source_hashes.items()
                },
                "reference_rootfs_supplied": reference_hashes is not None,
                "artifacts": artifact_hashes,
                "runtime": {
                    "rootfs_write": False,
                    "persistent_across_reboot": False,
                    "requires_explicit_experimental_confirmation": True,
                    "carplay_preservation_required": True,
                    "car_validation": {
                        "manual_wifi_join": False,
                        "phone_tcp_session": False,
                        "headunit_display": False,
                    },
                },
            }
            (output / "bundle.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
            names = sorted((*ARTIFACT_NAMES, "bundle.json"))
            (output / "SHA256SUMS").write_text(
                "".join(f"{sha256_file(output / name)}  {name}\n" for name in names),
                encoding="ascii",
            )
            verify_bundle(output)
        except Exception:
            shutil.rmtree(output, ignore_errors=True)
            raise
    return output


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    build = sub.add_parser("build", help="build a WIP bundle from owner-supplied extracted OEM rootfs")
    build.add_argument("--stock-rootfs", type=Path, required=True, help="extracted rootfs from the owner's factory package")
    build.add_argument("--reference-rootfs", type=Path, help="optional rootfs from the original repository to compare byte hashes")
    build.add_argument("--output", type=Path, required=True, help="new output directory; existing paths are never overwritten")
    verify = sub.add_parser("verify", help="verify the bundle's artifact hashes and manifest")
    verify.add_argument("bundle", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "build":
            result = build_bundle(args.stock_rootfs, args.reference_rootfs, args.output)
            print("bundle_status=WIP_NOT_CAR_VALIDATED")
            print(f"bundle_dir={result}")
            print("manifest=verified; no OEM base binaries included")
        else:
            manifest = verify_bundle(args.bundle)
            print(f"bundle_status={manifest['validation']}")
            print("sha256_status=verified")
        return 0
    except (BundleError, OSError, subprocess.CalledProcessError) as exc:
        print(f"wireless bundle error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
