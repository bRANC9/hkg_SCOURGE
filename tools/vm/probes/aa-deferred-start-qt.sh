#!/bin/bash
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
# Stock Qt event-loop timing control; no vendor app injection or HU actions.
set -eu
if ! grep -qiE 'QEMU|Bochs' /sys/class/dmi/id/{sys_vendor,product_name,bios_vendor} 2>/dev/null; then
    echo 'DEFERRED_START_BLOCKED not a QEMU guest'
    exit 77
fi
ulimit -c 0
export LD_LIBRARY_PATH=/app/lib:/usr/lib QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software
export XDG_RUNTIME_DIR=/tmp/aa-qt-timer-runtime
mkdir -m 700 "$XDG_RUNTIME_DIR"
cp /etc/passwd.legacy /tmp/passwd
cat >/tmp/aa-qt-timer.qml <<'QML'
import QtQuick 2.4
QtObject {
    id: root
    property int calls: 0
    property int cancelledCalls: 0
    property double began: 0
    function incoming() {
        if (!deferred.running && calls === 0) deferred.start()
    }
    property Timer deferred: Timer {
        interval: 5000
        repeat: false
        onTriggered: {
            root.calls++
            console.log("AA_QT_TIMER_CALL count=" + root.calls + " elapsed_ms=" + (Date.now() - root.began))
        }
    }
    property var pendingObject: null
    property Component disposable: Component {
        Timer { running: true; interval: 5000; onTriggered: root.cancelledCalls++ }
    }
    property Timer cancelTimer: Timer { running: true; interval: 150; onTriggered: root.pendingObject.destroy() }
    property Timer verdict: Timer {
        running: true; interval: 5600
        onTriggered: {
            console.log("AA_QT_TIMER_RESULT count=" + root.calls + " cancelled=" + root.cancelledCalls)
            Qt.quit()
        }
    }
    Component.onCompleted: {
        pendingObject = disposable.createObject(root)
        began = Date.now()
        incoming()
        incoming()
    }
}
QML
/usr/bin/qt5/qml -apptype core /tmp/aa-qt-timer.qml >/tmp/aa-qt-timer.log 2>&1 &
client_pid=$!
for n in {1..12}; do if ! kill -0 "$client_pid" 2>/dev/null; then break; fi; sleep 1; done
if kill -0 "$client_pid" 2>/dev/null; then
    kill "$client_pid" 2>/dev/null || true
    echo 'DEFERRED_START_BLOCKED Qt guest timed out'
    tail -n 25 /tmp/aa-qt-timer.log
    exit 77
fi
wait "$client_pid" || { tail -n 25 /tmp/aa-qt-timer.log; exit 1; }
grep -F 'AA_QT_TIMER_' /tmp/aa-qt-timer.log
awk -F 'elapsed_ms=' '/AA_QT_TIMER_CALL count=1 elapsed_ms=/ {if ($2+0 >= 4900) ok=1} END{exit !ok}' /tmp/aa-qt-timer.log
grep -F 'AA_QT_TIMER_RESULT count=1 cancelled=0' /tmp/aa-qt-timer.log >/dev/null
echo 'DEFERRED_START_PASS vendor Qt event-loop control only; no AppProjection or 5278 claim'
