#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Run one command on the head unit over SSH using the product's password account.

The unit's dropbear offers publickey,password; the password account is
car/electric (packages/wifi/scripts/run_stuff.sh, header comment).  No host
sshpass/expect/paramiko is needed here: ssh is driven through a pty and the
password is typed once when the prompt appears.

The password is never stored in this file: pass it as CAR_SSH_PASSWORD or let
the script prompt for it.

  CAR_SSH_PASSWORD=... python3 tools/car_ssh.py --host $HU_HOST -- \
      'md5sum /app/share/AppHomeScreen/qml_eco3.0/HomeScreen/WifiPage.qml'

Exit code is ssh's own.  Output is streamed to stdout/stderr unchanged.
"""
import argparse
import os
import pty
import select
import sys
import time


def run(argv, password, timeout):
    pid, fd = pty.fork()
    if pid == 0:                                   # child: become ssh
        try:
            os.execvp(argv[0], argv)
        finally:
            os._exit(127)
    sent = False
    deadline = time.time() + timeout
    out = []
    while True:
        if time.time() > deadline:
            os.kill(pid, 9)
            out.append(b"\n[car_ssh] timeout, ssh killed\n")
            break
        try:
            ready, _, _ = select.select([fd], [], [], 1.0)
        except OSError:
            break
        if not ready:
            continue
        try:
            chunk = os.read(fd, 4096)
        except OSError:
            break
        if not chunk:
            break
        out.append(chunk)
        if not sent and b"assword" in chunk:
            os.write(fd, password.encode() + b"\n")
            sent = True
    _, status = os.waitpid(pid, 0)
    sys.stdout.write(b"".join(out).decode("utf-8", "replace"))
    return os.waitstatus_to_exitcode(status)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default=os.environ.get("CAR_HOST", ""))
    ap.add_argument("--port", default=os.environ.get("CAR_PORT", "2222"))
    ap.add_argument("--user", default=os.environ.get("CAR_USER", "car"))
    ap.add_argument("--timeout", type=float, default=120.0)
    ap.add_argument("command", nargs=argparse.REMAINDER)
    a = ap.parse_args()
    if not a.host:
        ap.error("--host or CAR_HOST is required")
    command = a.command[1:] if a.command[:1] == ["--"] else a.command
    if not command:
        command = ["sh", "-c", "echo REACHED; id -un; uname -n"]
    if len(command) == 1:
        command = ["sh", "-c", command[0]]
    password = os.environ.get("CAR_SSH_PASSWORD")
    if not password:
        import getpass
        password = getpass.getpass("password for %s@%s: " % (a.user, a.host))
    argv = [
        "ssh", "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null",
        "-o", "PubkeyAuthentication=no", "-o", "PreferredAuthentications=password",
        "-o", "NumberOfPasswordPrompts=1", "-o", "ConnectTimeout=10",
        "-p", str(a.port), "%s@%s" % (a.user, a.host), *command,
    ]
    return run(argv, password, a.timeout)


if __name__ == "__main__":
    sys.exit(main())
