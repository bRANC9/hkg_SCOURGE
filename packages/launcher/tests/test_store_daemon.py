#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""End-to-end host test for scourge-store-daemon (packages/launcher/src).

Builds the daemon with the host compiler, serves it a file:// index and a
file:// payload zip whose run_stuff.sh drops a marker, then drives the HTTP
API: refresh -> list -> install -> installed state, plus a SHA-256 mismatch
refusal.  No network, no root.
"""
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src/store_daemon.c"
PORT = 18098
BASE = "http://127.0.0.1:%d" % PORT


def http(method, path, body=None):
    data = None
    headers = {}
    if body is not None:
        data = json.dumps(body).encode()
        headers["Content-Type"] = "application/json"
    req = urllib.request.Request(BASE + path, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=10) as resp:
        return json.loads(resp.read().decode())


def wait_status(want, timeout=60):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        last = http("GET", "/store/status")
        if last["state"] == want:
            return last
        time.sleep(0.2)
    raise AssertionError("status never became %s (last: %s)" % (want, last))


def main():
    tmp = Path(tempfile.mkdtemp(prefix="scourge-store-test-"))
    daemon = tmp / "scourge-store-daemon"
    proc = None
    try:
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-o", str(daemon), str(SRC)],
                       check=True, capture_output=True, text=True)

        import zipfile

        def make_zip(name, marker):
            tree = tmp / ("tree-" + name)
            tree.mkdir()
            (tree / "run_stuff.sh").write_text(
                "#!/bin/sh\n"
                "printf '%s\\n' > \"$USB_DIR/installed.marker\"\n"
                "exit 0\n" % marker)
            (tree / "run_stuff.sh").write_text(
                "#!/bin/sh\n"
                "printf '%s\\n' > \"$USB_DIR/installed.marker\"\n"
                "if [ -f \"$USB_DIR/force_menu\" ]; then echo present >> \"$USB_DIR/installed.marker\"; else echo absent >> \"$USB_DIR/installed.marker\"; fi\n"
                "exit 0\n" % marker)
            (tree / "force_menu").write_text("")
            (tree / "run_stuff_restore.sh").write_text(
                "#!/bin/sh\n"
                "printf 'restored\\n' >> \"$USB_DIR/../uninstall.log\"\n"
                "exit 0\n")
            zpath = tmp / name
            with zipfile.ZipFile(zpath, "w") as zf:
                zf.write(tree / "run_stuff.sh", "run_stuff.sh")
                zf.write(tree / "run_stuff_restore.sh", "run_stuff_restore.sh")
            return zpath

        def entry(zpath, version, date, notes):
            return {"version": version, "date": date,
                    "url": "file://" + str(zpath),
                    "sha256": hashlib.sha256(zpath.read_bytes()).hexdigest(),
                    "size": zpath.stat().st_size, "notes": notes}

        zip_new = make_zip("demo-2.0.zip", "new-marker")
        zip_old = make_zip("demo-1.0.zip", "old-marker")
        rel_new = entry(zip_new, "2.0", "2026-12-12", "Second release")
        rel_old = entry(zip_old, "1.0", "2026-12-01", "First release")
        bad_zip = tmp / "bad.zip"
        shutil.copyfile(zip_new, bad_zip)
        usb = tmp / "usb"
        usb.mkdir()
        shutil.copyfile(zip_new, usb / "demo.zip")
        shutil.copyfile(make_zip("local.zip", "usb-marker"), usb / "local.zip")
        index = {"packages": [
            {"id": "demo", "title": "Demo", "detail": "Test package", "version": "2.0",
             "url": rel_new["url"], "sha256": rel_new["sha256"],
             "size": rel_new["size"], "releases": [rel_new, rel_old]},
            {"id": "bad", "title": "Bad", "detail": "Wrong digest", "version": "1.0",
             "url": "file://" + str(bad_zip), "sha256": "0" * 64,
             "size": bad_zip.stat().st_size},
        ]}
        index_path = tmp / "store-index.json"
        index_path.write_text(json.dumps(index))

        work = tmp / "work"
        conf = tmp / "store.conf"
        conf.write_text("PORT=%d\nWORK_DIR=%s\nINDEX_URL=file://%s\nUSB_DIR=%s\n"
                        % (PORT, work, index_path, usb))
        proc = subprocess.Popen(
            [str(daemon), "--config", str(conf)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        deadline = time.time() + 15
        while True:
            try:
                health = http("GET", "/health")
                break
            except Exception:
                if time.time() > deadline or proc.poll() is not None:
                    raise AssertionError("daemon did not come up: %s" % proc.stdout.read())
                time.sleep(0.2)
        assert health["ok"], health

        listing = http("GET", "/store/list")
        # Before any refresh the pendrive zips already list as local
        # packages (offline-first), with no remote index cached yet.
        assert listing["index_state"] == "none", listing
        assert [p["id"] for p in listing["packages"]] == ["demo", "local"], listing
        assert all(p["local"] for p in listing["packages"]), listing

        http("POST", "/store/refresh", {})
        wait_status("done")
        listing = http("GET", "/store/list")
        assert [p["id"] for p in listing["packages"]] == ["demo", "bad", "local"], listing
        assert listing["packages"][0]["local"] is True, listing
        assert listing["packages"][2]["local"] is True, listing
        by_id = {p["id"]: p for p in listing["packages"]}
        assert listing["index_state"] == "cached", listing
        assert by_id["demo"]["installed"] is False, by_id
        assert by_id["bad"]["installed"] is False, by_id

        # Default install picks the latest (top-level mirror) release.
        http("POST", "/store/install", {"id": "demo"})
        status = wait_status("done")
        assert status["package"] == "demo", status
        assert (work / "app/demo/installed.marker").read_text().splitlines() == ["new-marker", "absent"]
        assert (work / "installed/demo.version").read_text().strip() == "2.0"
        listing = http("GET", "/store/list")
        by_id = {p["id"]: p for p in listing["packages"]}
        assert by_id["demo"]["installed"] is True, by_id
        assert by_id["demo"]["installed_version"] == "2.0", by_id
        assert [r["version"] for r in by_id["demo"]["releases"]] == ["2.0", "1.0"], by_id
        assert [r["installed"] for r in by_id["demo"]["releases"]] == [True, False], by_id

        # An explicit older version installs that release instead.
        http("POST", "/store/install", {"id": "demo", "version": "1.0"})
        wait_status("done")
        assert (work / "app/demo/installed.marker").read_text().splitlines() == ["old-marker", "absent"]
        assert (work / "installed/demo.version").read_text().strip() == "1.0"
        listing = http("GET", "/store/list")
        by_id = {p["id"]: p for p in listing["packages"]}
        assert by_id["demo"]["installed_version"] == "1.0", by_id
        assert [r["installed"] for r in by_id["demo"]["releases"]] == [False, True], by_id

        # A package that only exists as a zip on the stick installs the
        # same way (file:// copy, no index entry needed).
        http("POST", "/store/install", {"id": "local"})
        wait_status("done")
        assert (work / "app/local/installed.marker").read_text().splitlines() == ["usb-marker", "absent"]
        listing = http("GET", "/store/list")
        by_id = {p["id"]: p for p in listing["packages"]}
        assert by_id["local"]["installed"] is True, by_id

        # Uninstall runs the payload restore script and drops the marker.
        http("POST", "/store/uninstall", {"id": "demo"})
        wait_status("done")
        assert (work / "app/uninstall.log").read_text().strip() == "restored"
        assert not (work / "installed/demo.version").exists()
        assert not (work / "app/demo").exists()
        listing = http("GET", "/store/list")
        by_id = {p["id"]: p for p in listing["packages"]}
        assert by_id["demo"]["installed"] is False, by_id
        assert by_id["demo"]["installed_version"] == "", by_id

        http("POST", "/store/install", {"id": "bad"})
        status = wait_status("error")
        assert status["package"] == "bad", status
        assert not (work / "installed/bad.version").exists()
        assert not (work / "app/bad/installed.marker").exists()

        try:
            http("POST", "/store/install", {"id": "nope/../x"})
            raise AssertionError("bad id accepted")
        except urllib.error.HTTPError as exc:
            assert exc.code == 400, exc.code

        print("PASS: store daemon refresh/list/install/verify/refuse")
        return 0
    finally:
        if proc is not None and proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
