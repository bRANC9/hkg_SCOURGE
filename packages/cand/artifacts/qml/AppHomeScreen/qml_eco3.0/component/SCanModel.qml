// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// SCanModel — the one CAN client every page uses instead of its own poller.
//
// The daemon (cand) owns can0 and publishes one snapshot at
// http://127.0.0.1:8092/can.  A page drops this in and reads a named signal:
//
//     SCanModel { id: can }
//     text: can.value("batt.min_temp_c", -99) < -98
//           ? "n/a" : can.value("batt.min_temp_c", 0).toFixed(0) + " C"
//
// Contract rules that matter on the car:
//   - value() returns the fallback when the signal is absent OR stale.  A page
//     must never show a number the bus stopped publishing.
//   - two sources: HTTP, then /rw_data/cand/can.json (the daemon rewrites it
//     every second).  WiFi taught us that a page assuming one source shows a
//     dead daemon as a dead page.
//   - Qt 5.4 on the head unit: ES5 only, no arrow functions, no let/const.
import QtQuick 2.0

QtObject {
    id: root

    // where cand listens, and the file it keeps fresh as a fallback
    property string base: "http://127.0.0.1:8092"
    property string statusFile: "file:///rw_data/cand/can.json"
    property int intervalMs: 1000
    property bool enabled: true

    // last snapshot
    property bool alive: false          // daemon says ok (frames on the bus)
    property bool httpOk: false
    property bool fileOk: false
    property int tsMs: -1
    property int framesTotal: 0
    property int idCount: 0
    property int lastFrameAge: -1       // age of the newest known frame, ms
    property var signals: ({})
    property var frames: ({})
    property string lastError: ""

    signal updated(var snapshot)

    property Timer poller: Timer {
        interval: root.intervalMs
        repeat: true
        running: root.enabled
        triggeredOnStart: true
        onTriggered: root.refresh()
    }

    function entry(name) {
        if (!root.signals) return undefined
        return root.signals[name]
    }

    // Physical value, or the fallback when missing/stale.
    function value(name, fallback) {
        var s = entry(name)
        if (!s || s.stale === true) return fallback
        return s.v
    }

    // Label for an enumerated signal ("connected", "charging"), else "".
    function text(name) {
        var s = entry(name)
        if (!s || s.stale === true || s.text === undefined) return ""
        return s.text
    }

    function rawValue(name, fallback) {
        var s = entry(name)
        if (!s) return fallback
        return s.raw
    }

    function ageOf(name) {
        var s = entry(name)
        if (!s || s.age_ms === undefined) return -1
        return s.age_ms
    }

    function isFresh(name) {
        var s = entry(name)
        return !!s && s.stale !== true
    }

    function frame(id) {
        if (!root.frames) return undefined
        return root.frames[id]
    }

    // applyDocument takes an already-parsed snapshot (what /can returns).  The
    // HTTP path parses then calls it, so a render harness or a test can push a
    // canned snapshot through exactly the same code.
    function applyDocument(doc) {
        if (!doc || typeof doc !== "object") {
            root.lastError = "not an object"
            return
        }
        root.signals = doc.signals ? doc.signals : ({})
        root.frames = doc.frames ? doc.frames : ({})
        root.tsMs = doc.ts_ms === undefined ? -1 : doc.ts_ms
        root.framesTotal = doc.frames_total === undefined ? 0 : doc.frames_total
        root.idCount = doc.ids === undefined ? 0 : doc.ids
        root.alive = doc.ok === true
        root.lastError = ""

        // The daemon's own "is the bus alive" number: the age of the newest
        // frame it knows.  A page header can show it without walking the map.
        var newest = -1
        for (var k in root.frames) {
            var age = root.frames[k] ? root.frames[k].age_ms : undefined
            if (age === undefined) continue
            if (newest < 0 || age < newest) newest = age
        }
        root.lastFrameAge = newest
        root.updated(doc)
    }

    function apply(payload) {
        var doc
        try {
            doc = JSON.parse(payload)
        } catch (e) {
            root.lastError = "bad JSON: " + e
            return
        }
        root.applyDocument(doc)
    }

    function readFile() {
        var fx = new XMLHttpRequest()
        fx.onreadystatechange = function() {
            if (fx.readyState !== XMLHttpRequest.DONE) return
            if (fx.status === 200 && fx.responseText) {
                root.fileOk = true
                root.apply(fx.responseText)
            } else {
                root.fileOk = false
                root.alive = false
                if (root.lastError === "") root.lastError = "no daemon and no status file"
            }
        }
        fx.open("GET", root.statusFile)
        fx.send()
    }

    function refresh() {
        if (!root.enabled) return
        var xhr = new XMLHttpRequest()
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE) return
            if (xhr.status === 200 && xhr.responseText) {
                root.httpOk = true
                root.apply(xhr.responseText)
            } else {
                root.httpOk = false
                root.readFile()
            }
        }
        xhr.open("GET", root.base + "/can")
        xhr.send()
    }
}
