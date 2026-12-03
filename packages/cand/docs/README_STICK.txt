# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# CAND_PAYLOAD_260128
SCOURGE - CAND (CAN bus owner)
==============================

What this installs
------------------
  /rw_data/cand/cand            the daemon (static musl, x86-64 baseline)
  /etc/systemd/system/cand.service
  <app>/qml_eco3.0/component/SCanModel.qml   shared QML client

It installs the read-only CAN monitor overlay and a **SCOURGE apps** carousel
page. The hub uses OEM-style 306×249 tiles; if the tile registry fills a page,
the installer adds another native carousel page. Swipe the factory carousel to
reach pages 4, 5, 6, etc. There is no nested paging control or vertical scroll.
The OEM three-page app grid stays unchanged.

Restore removes the hub page and its injected carousel block. Drop a file named
"no_card" at the stick root to opt out of the hub.

The daemon opens the I-CAN interface (can0 or can1 - it probes both, because
the reference car enumerated I-CAN as can1 while the battery SPEC says can0),
decodes the whole known signal map, and serves it on 127.0.0.1:8092.

Transmit is OFF by default and gated when on: only the command ids we already
send (0x0C7 preheat, 0x4E8/0x4CC cluster, 0x4A2 charge door) are accepted, and
--tx-helper routes them through the micom (the path they were validated on).
The interlocks stay in the daemon that owns them.

Endpoints (GET only)
  /health     liveness
  /status     daemon + bus counters
  /can        the snapshot: named signals + raw frames (age_ms, stale, guess)
  /can/schema the decode table itself (offsets, scales, which are guesses)
  /can/ids    every id on the bus, named or UNKNOWN (?unknown=1 for the rest)
  /can/trace  recent frames (?ms=2000)
  /can/raw    frames after a cursor (?since=&limit=&ids=), JSON
  /can/raw.txt  the same as lines - this is what battery_daemon reads

Try it
------
  curl -s http://127.0.0.1:8092/can
  curl -s http://127.0.0.1:8092/can/ids?unknown=1
  /rw_data/cand/cand --iface can1 --port 8096 --replay /tmp/dump.txt --mode ids
  /rw_data/cand/cand --replay /tmp/dump.txt --serve --port 8092   # no-car demo
  curl -s 'http://127.0.0.1:8092/can/raw.txt?since=0&ids=2FC,326'

Repair / rollback
-----------------
  sh restore.sh                (stops the service, removes the daemon and the
                                page/tile, and takes the injected blocks back
                                out of the home-screen file)
  systemctl status cand
  tail -n 50 /rw_data/cand/daemon.log
