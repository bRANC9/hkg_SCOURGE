#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Build one store-index entry from a staged USB tree (the maintainer side).

Usage:
  make_store_index.py --app packages/wifi/apps/wifi.app \\
      --zip out/wifi_app_usb.zip --url https://github.com/<owner>/<repo>/releases/download/<tag>/wifi.zip \\
      [--version 2026-12-12] [--index store-index.json]

The zip must be the whole USB tree (run_stuff.sh at its root, payload/ below),
exactly what build_payload.sh produces.  The entry is merged into the index
(replacing any entry with the same id).  The daemon on the car verifies the
zip's SHA-256 against this entry before extracting and installing it.
"""
import argparse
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
    ap.add_argument("--app", required=True)
    ap.add_argument("--zip", required=True)
    ap.add_argument("--url", required=True)
    ap.add_argument("--version", default="")
    ap.add_argument("--index", default="store-index.json")
    args = ap.parse_args()

    app = parse_app(args.app)
    for field in ("id", "title"):
        if field not in app:
            sys.exit("manifest missing %s: %s" % (field, args.app))
    entry = {
        "id": app["id"],
        "title": app["title"],
        "detail": app.get("detail", ""),
        "version": args.version or app.get("version", ""),
        "url": args.url,
        "sha256": sha256_of(args.zip),
        "size": os.path.getsize(args.zip),
    }
    index = {"packages": []}
    if os.path.isfile(args.index):
        with open(args.index, encoding="utf-8") as f:
            index = json.load(f)
    index["packages"] = [p for p in index.get("packages", []) if p.get("id") != entry["id"]]
    index["packages"].append(entry)
    index["packages"].sort(key=lambda p: p.get("id", ""))
    with open(args.index, "w", encoding="utf-8") as f:
        json.dump(index, f, indent=2, sort_keys=True)
        f.write("\n")
    print("entry:", json.dumps(entry, sort_keys=True))


if __name__ == "__main__":
    main()
