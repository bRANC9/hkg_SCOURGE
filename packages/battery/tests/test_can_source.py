#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""battery_daemon reading the bus through the cand gateway.

--can-source cand replaces the daemon's own AF_CAN socket with cand's raw
stream (/can/raw.txt).  The decode, the interlocks and the state machines are
the same code path, so this test asserts the transport really is a drop-in:
the same frames that arrive on a socket arrive as lines and produce the same
/status values, on a host with no CAN interface at all.

Run:  python3 -m unittest packages/battery/tests/test_can_source.py
"""
import json
import os
import socket
import subprocess
import tempfile
import threading
import time
import unittest
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
DAEMON = os.path.join(ROOT, "packages", "battery", "src", "battery_daemon")

# byte 2 = 18 C minimum cell temperature, byte 7 = 0x7D -> 62.5 % SoC
FRAME_SOC = "1 2FC 8 00 00 12 00 00 00 00 7d"
# byte 3 >> 2 = 2 (cable connected), byte 4 & 3 = 1 (charging)
FRAME_CHARGE = "2 326 8 00 00 00 08 01 00 00 00"


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class FakeCand:
    """Serves /can/raw.txt with a cursor, like the real daemon does."""

    def __init__(self, frames, lost=False, lose_first=False):
        self.frames = frames
        self.lost = lost
        self.lose_first = lose_first
        self.lost_sent = False
        self.requests = []
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def do_GET(self):                    # noqa: N802
                outer.requests.append(self.path)
                since = 0
                if "since=" in self.path:
                    try:
                        since = int(self.path.split("since=")[1].split("&")[0])
                    except ValueError:
                        since = 0
                last = 2
                if outer.lose_first and not outer.lost_sent:
                    # a restarted gateway: the consumer's cursor is from a
                    # previous run, so nothing matches and it must say so
                    outer.lost_sent = True
                    body = ["@seq 0", "@lost 1"]
                else:
                    body = [f"@seq {last}", f"@lost {1 if outer.lost else 0}"]
                    body += [f for f in outer.frames if int(f.split()[0]) > since]
                payload = ("\n".join(body) + "\n").encode()
                try:
                    self.send_response(200)
                    self.send_header("Content-Type", "text/plain")
                    self.send_header("Content-Length", str(len(payload)))
                    self.end_headers()
                    self.wfile.write(payload)
                except (BrokenPipeError, ConnectionResetError):
                    pass    # the daemon under test went away mid-answer

            def log_message(self, *args):
                pass

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self.server.server_address[1]}"
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()


class CandSource(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.cand = FakeCand([FRAME_SOC, FRAME_CHARGE])
        cls.port = free_port()
        cls.base = f"http://127.0.0.1:{cls.port}"
        cls.proc = subprocess.Popen(
            [DAEMON, "--can-source", "cand", "--cand-url", cls.cand.url,
             "--port", str(cls.port),
             "--status-file", os.path.join(cls.tmp.name, "status.json"),
             "--no-session-monitor"],
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        deadline = time.time() + 10
        while time.time() < deadline:
            try:
                with urllib.request.urlopen(cls.base + "/health", timeout=1):
                    return
            except Exception:
                time.sleep(0.05)
        cls.proc.kill()
        raise AssertionError("battery_daemon never answered /health")

    @classmethod
    def tearDownClass(cls):
        cls.proc.terminate()
        try:
            cls.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            cls.proc.kill()
        cls.cand.close()
        cls.tmp.cleanup()

    def status(self):
        with urllib.request.urlopen(self.base + "/status", timeout=2) as r:
            return json.loads(r.read().decode())

    def wait_for(self, predicate, what, timeout=6.0):
        deadline = time.time() + timeout
        last = {}
        while time.time() < deadline:
            last = self.status()
            if predicate(last):
                return last
            time.sleep(0.05)
        raise AssertionError(f"{what} not reached; last={last}")

    def test_status_reports_the_gateway_as_the_source(self):
        st = self.wait_for(lambda s: s.get("can_source") == "cand",
                           "can_source=cand")
        self.assertEqual(st["cand_status"], "ok")

    def test_frames_from_the_gateway_decode_exactly_like_a_socket(self):
        st = self.wait_for(lambda s: s.get("soc_valid") and s.get("cable_known"),
                           "decoded frames")
        self.assertEqual(st["soc_pct"], 62.5)
        self.assertEqual(st["batt_min_c"], 18)
        self.assertTrue(st["cable"])
        self.assertTrue(st["charging"])
        self.assertTrue(st["batt_valid"])

    def test_cursor_advances_so_frames_are_not_replayed(self):
        st = self.wait_for(lambda s: s.get("cand_frames", 0) >= 2, "frames read")
        first = st["cand_frames"]
        self.assertGreaterEqual(st["cand_seq"], 2)
        time.sleep(0.4)
        # the fake keeps serving the same seq, so nothing is re-counted
        self.assertEqual(self.status()["cand_frames"], first)

    def test_a_lost_stream_is_counted_not_hidden(self):
        st = self.status()
        self.assertEqual(st["cand_lost"], 0)


class CandSourceDown(unittest.TestCase):
    """A dead gateway must degrade, not kill the daemon or invent values."""

    def test_unreachable_gateway_keeps_status_alive(self):
        port = free_port()
        dead = free_port()                       # nothing listens here
        with tempfile.TemporaryDirectory() as tmp:
            proc = subprocess.Popen(
                [DAEMON, "--can-source", "cand",
                 "--cand-url", f"http://127.0.0.1:{dead}",
                 "--port", str(port),
                 "--status-file", os.path.join(tmp, "status.json"),
                 "--no-session-monitor"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                base = f"http://127.0.0.1:{port}"
                deadline = time.time() + 10
                st = None
                # the first drain attempt happens on the first loop tick, so
                # wait for it instead of racing the startup
                while time.time() < deadline:
                    try:
                        with urllib.request.urlopen(base + "/status", timeout=2) as r:
                            st = json.loads(r.read().decode())
                        if st.get("cand_status") == "unreachable":
                            break
                    except Exception:
                        pass
                    time.sleep(0.05)
                self.assertIsNotNone(st)
                self.assertEqual(st["can_source"], "cand")
                self.assertEqual(st["cand_status"], "unreachable")
                self.assertFalse(st["soc_valid"])
                self.assertFalse(st["batt_valid"])
            finally:
                proc.terminate()
                proc.wait(timeout=5)


class CandResync(unittest.TestCase):
    """A gateway that restarted must not strand its consumer."""

    def test_lost_cursor_restarts_from_the_oldest_frame(self):
        cand = FakeCand([FRAME_SOC, FRAME_CHARGE], lose_first=True)
        port = free_port()
        with tempfile.TemporaryDirectory() as tmp:
            proc = subprocess.Popen(
                [DAEMON, "--can-source", "cand", "--cand-url", cand.url,
                 "--port", str(port),
                 "--status-file", os.path.join(tmp, "status.json"),
                 "--no-session-monitor"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                base = f"http://127.0.0.1:{port}"
                deadline = time.time() + 10
                st = {}
                while time.time() < deadline:
                    try:
                        with urllib.request.urlopen(base + "/status", timeout=2) as r:
                            st = json.loads(r.read().decode())
                        if st.get("soc_valid"):
                            break
                    except Exception:
                        pass
                    time.sleep(0.05)
                self.assertTrue(st.get("soc_valid"), st)
                self.assertGreaterEqual(st["cand_lost"], 1)

                sinces = []
                for path in cand.requests:
                    if "since=" in path:
                        sinces.append(int(path.split("since=")[1].split("&")[0]))
                self.assertGreaterEqual(len(sinces), 2, cand.requests)
                self.assertEqual(sinces[0], 0)          # fresh start
                self.assertEqual(sinces[1], 0)          # resync after @lost 1
            finally:
                proc.terminate()
                proc.wait(timeout=5)
                cand.close()


class CandSourceOneShot(unittest.TestCase):
    def test_one_shot_operations_refuse_the_gateway(self):
        r = subprocess.run([DAEMON, "--can-source", "cand", "--status"],
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.assertEqual(r.returncode, 2)
        self.assertIn(b"daemon-only", r.stderr)


if __name__ == "__main__":
    unittest.main()
