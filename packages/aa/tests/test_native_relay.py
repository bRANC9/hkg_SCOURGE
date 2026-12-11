# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Loopback test for the native AA connect-on-accept relay."""
from __future__ import annotations

from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
RELAY = ROOT / "aa_native_relay"


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def recv_exact(sock: socket.socket, count: int) -> bytes:
    chunks = bytearray()
    while len(chunks) < count:
        part = sock.recv(count - len(chunks))
        if not part:
            break
        chunks.extend(part)
    return bytes(chunks)


class NativeRelayTests(unittest.TestCase):
    def test_connects_core_only_after_phone_and_relays_both_directions(self) -> None:
        core_port = free_port()
        listen_port = free_port()
        while listen_port == core_port:
            listen_port = free_port()
        core_listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        core_listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        core_listener.bind(("127.0.0.1", core_port))
        core_listener.listen(1)
        core_listener.settimeout(3.0)

        accepted = threading.Event()
        core_received: list[bytes] = []
        core_errors: list[BaseException] = []

        def core_worker() -> None:
            try:
                conn, _ = core_listener.accept()
                accepted.set()
                with conn:
                    conn.settimeout(3.0)
                    core_received.append(recv_exact(conn, len(b"phone-aa")))
                    conn.sendall(b"core-reply")
                    conn.shutdown(socket.SHUT_WR)
            except BaseException as exc:  # surfaced in the test thread
                core_errors.append(exc)

        worker = threading.Thread(target=core_worker, daemon=True)
        worker.start()
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        event_file = Path(temp.name) / "relay.log"
        event_file.touch(mode=0o600)
        with event_file.open("wb") as existing:
            existing.write(b"old-generation\n")
            existing.truncate(1024 * 1024)
        relay = subprocess.Popen(
            [str(RELAY), "--bind", "127.0.0.1", "--listen-port", str(listen_port),
             "--core-address", "127.0.0.1", "--core-port", str(core_port),
             "--event-log", str(event_file)],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
        )
        relay_log: list[str] = []
        closed = threading.Event()
        assert relay.stderr is not None
        log_stream = relay.stderr

        def read_log() -> None:
            for line in log_stream:
                relay_log.append(line)
                if "event=session_closed" in line:
                    closed.set()

        log_worker = threading.Thread(target=read_log, daemon=True)
        log_worker.start()
        phone = None
        try:
            time.sleep(0.15)
            self.assertIsNone(relay.poll(), "relay exited before phone arrival")
            self.assertFalse(accepted.is_set(), "relay connected upstream before a phone")
            phone = socket.create_connection(("127.0.0.1", listen_port), timeout=2.0)
            phone.settimeout(3.0)
            phone.sendall(b"phone-aa")
            self.assertEqual(recv_exact(phone, len(b"core-reply")), b"core-reply")
            self.assertTrue(accepted.wait(1.0), "relay never opened the native core")
            self.assertEqual(core_received, [b"phone-aa"])
            phone.shutdown(socket.SHUT_WR)
            self.assertEqual(phone.recv(1), b"")
            self.assertTrue(closed.wait(2.0), "relay did not log session closure")
        finally:
            if phone is not None:
                phone.close()
            relay.terminate()
            try:
                relay.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                relay.kill()
                relay.wait(timeout=3.0)
            core_listener.close()
            worker.join(timeout=3.0)
            log_worker.join(timeout=3.0)
            log_stream.close()
        self.assertEqual(core_errors, [])
        self.assertEqual([line.split()[0] for line in relay_log], [
            "event=listening", "event=phone_accepted", "event=core_connected",
            "event=session_closed",
        ])
        self.assertIn("session=1 reason=eof", relay_log[-1])
        self.assertIn("phone_to_core_bytes=8 core_to_phone_bytes=10", relay_log[-1])
        self.assertNotIn("phone-aa", "".join(relay_log))
        self.assertNotIn("core-reply", "".join(relay_log))
        persisted = event_file.read_text()
        self.assertNotIn("old-generation", persisted)
        self.assertLess(event_file.stat().st_size, 1024 * 1024)
        self.assertRegex(persisted, r"^\d{4}-\d{2}-\d{2}T[^ ]+Z event=listening")
        self.assertEqual([line.split(" ", 1)[1] for line in persisted.splitlines(keepends=True)],
                         relay_log)

    def test_idle_session_does_not_block_next_phone(self) -> None:
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as listener:
            listener.bind(("127.0.0.1", 0))
            listener.listen(2)
            listener.settimeout(4.0)
            core_port = listener.getsockname()[1]
            port = free_port()
            with subprocess.Popen(
                [str(RELAY), "--bind", "127.0.0.1", "--listen-port", str(port),
                 "--core-port", str(core_port), "--idle-seconds", "1"],
                stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
            ) as relay:
                try:
                    assert relay.stderr is not None
                    self.assertIn("event=listening", relay.stderr.readline())
                    with socket.create_connection(("127.0.0.1", port), timeout=4.0) as phone:
                        conn, _ = listener.accept()
                        with conn:
                            self.assertEqual(phone.recv(1), b"")
                    with socket.create_connection(("127.0.0.1", port), timeout=4.0) as phone:
                        conn, _ = listener.accept()
                        with conn:
                            conn.settimeout(4.0)
                            phone.sendall(b"next")
                            self.assertEqual(recv_exact(conn, 4), b"next")
                finally:
                    relay.terminate()
                    _, log = relay.communicate(timeout=5.0)
                self.assertIn("event=session_closed session=1 reason=idle_timeout", log)


if __name__ == "__main__":
    unittest.main()
