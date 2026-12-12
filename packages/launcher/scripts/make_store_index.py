#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Add one release of a package to the store index (the maintainer side).

Usage:
  make_store_index.py --app packages/ambient/apps/ambient.app \
      --zip ambient.zip --url https://github.com/bRANC9/hkg_SCOURGE/releases/download/store-v1/ambient.zip \
      --version 2026-12-12 --notes "Initial store release" \
      --index /path/to/g5w-l-auncher/store-index.json

Each run upserts one release (same version replaces) into the package's
releases list, newest first, and mirrors the newest release into the
top-level version/url/sha256/size fields older daemons read.  The zip must
be the whole USB tree build_payload.sh produces (run_stuff.sh at its root).
Registering a package end to end is documented in REGISTERING.md in the
g5w-l-auncher repository.
"""
import argparse
import datetime
import hashlib
import json
import os
import sys


def parse_app(path):
    fields = {}
    for line in open(path, encoding="utf-8"):
        line = line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        fields[key.strip()] = value.strip()
    return fields


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--app", default="")
    ap.add_argument("--id", default="")
    ap.add_argument("--title", default="")
    ap.add_argument("--detail", default="")
    ap.add_argument("--page", default="")
    ap.add_argument("--zip", required=True)
    ap.add_argument("--url", required=True)
    ap.add_argument("--version", default="")
    ap.add_argument("--date", default="")
    ap.add_argument("--notes", default="")
    ap.add_argument("--index", default="store-index.json")
    args = ap.parse_args()

    app = parse_app(args.app) if args.app else {}
    pid = args.id or app.get("id", "")
    if not pid:
        sys.exit("no package id: pass --id or a manifest with id= via --app")
    version = args.version or app.get("version", "")
    if not version:
        sys.exit("no --version given and the manifest has no version field")
    date = args.date or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d")
    release = {
        "version": version,
        "date": date,
        "url": args.url,
        "sha256": sha256_of(args.zip),
        "size": os.path.getsize(args.zip),
        "notes": args.notes,
    }

    index = {"packages": []}
    if os.path.isfile(args.index):
        with open(args.index, encoding="utf-8") as f:
            index = json.load(f)
    packages = index.get("packages", [])
    pkg = next((p for p in packages if p.get("id") == pid), None)
    if pkg is None:
        pkg = {"id": pid, "title": args.title or app.get("title", pid),
               "detail": args.detail or app.get("detail", ""),
               "page": args.page or app.get("page", ""), "releases": []}
        packages.append(pkg)
    releases = [r for r in pkg.get("releases", []) if r.get("version") != version]
    releases.append(release)
    releases.sort(key=lambda r: (r.get("date", ""), r.get("version", "")), reverse=True)
    latest = releases[0]
    ordered = {
        "id": pid,
        "title": args.title or pkg.get("title", app.get("title", pid)),
        "detail": args.detail or pkg.get("detail", app.get("detail", "")),
        "page": args.page or pkg.get("page", app.get("page", "")),
        "icon": pkg.get("icon", app.get("icon", "")),
        "version": latest["version"],
        "url": latest["url"],
        "sha256": latest["sha256"],
        "size": latest["size"],
        "releases": releases,
    }
    packages = [ordered if p.get("id") == pid else p for p in packages]
    index["packages"] = packages
    with open(args.index, "w", encoding="utf-8") as f:
        json.dump(index, f, indent=2, ensure_ascii=False)
        f.write("\n")
    print("release: %s %s (%d bytes, %d release(s) total)"
          % (pid, version, release["size"], len(releases)))


if __name__ == "__main__":
    main()
