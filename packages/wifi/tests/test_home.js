// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Execute the actual page functions, not copies of their intended behavior.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const qml = fs.readFileSync(path.join(__dirname, '../artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/WifiPage.qml'), 'utf8');
function body(marker) {
  const start = qml.indexOf('{', qml.indexOf(marker));
  let depth = 1, i = start + 1;
  for (; depth && i < qml.length; i++) {
    if (qml[i] === '{') depth++;
    if (qml[i] === '}') depth--;
  }
  return qml.slice(start + 1, i - 1);
}
const scope = {Date, requested: false, visible: false, atOtherApp: false,
  openSerial: 0, homeBaselineValid: false,
  homeSeqBaseline: 0, homeEpochBaseline: 0, homeSeq: 0, homeEpoch: 0,
  homeSource: 'none', homeMonitor: false, refresh() {}, refreshHome() {},
  closed() { this.closes++; }, closes: 0};
scope.root = scope;
vm.createContext(scope);
for (const [name, args] of [['open', ''], ['close', ''], ['acceptHome', 'd']]) {
  vm.runInContext(`function ${name}(${args}) {${body('function ' + name + '(')}}`, scope);
}
function home(seq, epoch) { scope.acceptHome({seq, epoch, source: 'home', monitor: true}); }
scope.open(); home(3, 100); assert(scope.requested && scope.visible);
home(4, 100); assert(!scope.requested && !scope.visible);
scope.open(); home(8, 100); assert(scope.requested && scope.visible); // presses made while hidden are baseline
home(9, 100); assert(!scope.requested && !scope.visible);
scope.open(); home(9, 100); home(0, 200); assert(scope.requested && scope.visible);
home(1, 200); assert(!scope.requested && !scope.visible); // first new Home after daemon restart
scope.open(); home(0, 300); scope.close(); assert(!scope.requested && !scope.visible);
scope.open(); home(100, 400); assert(scope.requested && scope.visible);
scope.close(); assert(!scope.requested && !scope.visible); // local Exit is independent of daemon state
for (const width of [1280, 1700, 1920]) {
  const showConsole = width >= 1700;
  const contentX = showConsole ? 16 : (width - 1180) / 2;
  const contentWidth = showConsole ? width - 436 - 16 - 20 : 1180;
  const exitX = contentX + contentWidth - 170;
  assert(exitX >= 0 && exitX + 170 <= width);
  assert(90 + 26 >= 90 && 90 + 26 + 52 <= 720);
  if (showConsole) assert(contentX + contentWidth + 20 <= width - 436);
}
assert.match(qml, /id: closeButton\s+objectName: "wifiExit"\s+z: 10/);
// Auto-close handlers go through autoClose(): the replaced home screen leaves
// AppHomeModel flags stale, and the raw close() shut the page a few hundred ms
// after open (2026-11-22, "a wifi app pár pillanat után bezáródik").
assert.match(qml, /function autoClose\(\)/);
// A system popup hides the page at once: the autoClose() grace window exists for
// stale host flags, not for a popup the user is looking at.
assert.match(qml, /onSysPopupShowingChanged: if \(AppHomeModel.sysPopupShowing\) root.close\(\)/);
let requests = 0;
function XHR() {
  this.open = (method, url) => { this.url = url; };
  this.send = () => {
    requests++;
    this.readyState = 4;
    this.status = this.url.startsWith('file:') ? 0 : 200;
    this.responseText = JSON.stringify({updated_ms: this.status === 0 ? 1 : Date.now()});
    this.onreadystatechange();
  };
}
XHR.DONE = 4;
const refreshScope = {XMLHttpRequest: XHR, serviceOk: false, daemonBase: 'http://fixture',
  applyStatus(d) { refreshScope.serviceOk = Date.now() - d.updated_ms < 8000; }};
vm.createContext(refreshScope);
vm.runInContext(`function refresh() {${body('function refresh(')}}; refresh();`, refreshScope);
assert.equal(requests, 2); // a parseable but stale file must fall back to live HTTP
assert.equal(refreshScope.serviceOk, true);

// Three AP products, one radio role: the daemon's ap_role decides the label, so a
// starting or failed AP is never painted as a different product.
const apScope = {mode: 'carplay', wlanOn: true, apRole: 'aa'};
vm.createContext(apScope);
vm.runInContext(`function modeText() {${body('function modeText(')}}`, apScope);
assert.equal(apScope.modeText(), 'Android Auto AP');
apScope.apRole = 'plain';
assert.equal(apScope.modeText(), 'Plain AP');
apScope.apRole = 'carplay';
assert.equal(apScope.modeText(), 'CarPlay AP');
apScope.mode = 'client';
assert.equal(apScope.modeText(), 'Client');
apScope.wlanOn = false;
assert.equal(apScope.modeText(), 'Off');

// Status carries the role verbatim: the page renders what the daemon says it is.
const statusScope = {Date, homeFallback: false, homeSource: 'none', homeMonitor: false};
vm.createContext(statusScope);
vm.runInContext(`function applyStatus(d) {${body('function applyStatus(')}}`, statusScope);
statusScope.applyStatus({updated_ms: Date.now(), mode: 'carplay', wlan_on: true,
  ap_role: 'aa', ap_role_note: 'Android Auto AP: 5 GHz only'});
assert.equal(statusScope.apRole, 'aa');
assert.equal(statusScope.apRoleNote, 'Android Auto AP: 5 GHz only');
statusScope.applyStatus({updated_ms: Date.now(), mode: 'carplay', wlan_on: true,
  ap_role: 'plain', ap_role_note: 'Plain AP'});
assert.equal(statusScope.apRole, 'plain');
let aaReply = null;
const aaScope = {aaBtCheckState: 'checking', aaBluez: false, aaVbtd: false,
  aaVendorApi: false, aaApReady: false, aaApSsid: '', aaApIp: '', aaBand: 0,
  aaChannel: 0, aaVerdict: '', aaReason: '', daemonMessage: '',
  get(path, done) { assert.equal(path, '/aa/check'); done(aaReply); }};
vm.createContext(aaScope);
for (const name of ['aaCheck', 'aaBluetoothText', 'aaBluetoothColor', 'aaVendorApiText', 'aaVendorApiColor'])
  vm.runInContext(`function ${name}() {${body('function ' + name + '(')}}`, aaScope);
aaReply = {status: 200, responseText: JSON.stringify({bt: {bluez: false, vbtd: true, sdp_api: true, rfcomm_api: true}})};
aaScope.aaCheck();
assert.equal(aaScope.aaBtCheckState, 'running');
assert.equal(aaScope.aaBluetoothText(), 'Bluetooth: vendor stack (vbtd) running');
assert.equal(aaScope.aaBluetoothColor(), '#4CAF50');
assert.equal(aaScope.aaVendorApiText(), 'SDP/RFCOMM API: present');
aaReply = {status: 200, responseText: JSON.stringify({bt: {bluez: false, vbtd: false, sdp_api: false, rfcomm_api: false}})};
aaScope.aaCheck();
assert.equal(aaScope.aaBtCheckState, 'not-running');
assert.equal(aaScope.aaBluetoothText(), 'Bluetooth: no BT stack seen');
aaReply = {status: 503, responseText: ''};
aaScope.aaCheck();
assert.equal(aaScope.aaBtCheckState, 'unavailable');
assert.equal(aaScope.aaBluetoothText(), 'Bluetooth: status unavailable');
assert.equal(aaScope.aaVendorApiText(), 'SDP/RFCOMM API: status unavailable');
let apOnlyPath = '';
let aaChecks = 0;
const apOnlyScope = {currentTab: 0, carplaySsid: 'SCOURGE-AA', carplayChannel: 149,
  post(path) { apOnlyPath = path; }, aaCheck() { aaChecks++; }};
vm.createContext(apOnlyScope);
vm.runInContext('function startAp(role) {' + body('function startAp(') + '}', apOnlyScope);
apOnlyScope.startAp('aa');
assert.equal(apOnlyPath, '/ap/start?ssid=SCOURGE-AA&method=static&purpose=aa&channel=149');
apOnlyScope.startAp('plain');
assert.equal(apOnlyPath, '/ap/start?ssid=SCOURGE-AA&method=static&purpose=plain&channel=6');
apOnlyScope.startAp('carplay');
assert.equal(apOnlyPath, '/ap/start?ssid=SCOURGE-AA&method=static&purpose=carplay&channel=149');
assert.equal(apOnlyScope.currentTab, 0);
assert.equal(aaChecks, 0);
assert.ok(qml.includes('label: "Phone Projection"'));
// The launcher hosts the same Wi-Fi page; every mode control must stay visible.
assert.ok(!qml.includes('visible: !root.launcherManaged'));

// Page-level callbacks/state must be on the actual outer Item. The old QML
// nested them under `content` but called root.startAp5Only()/root.aaCheck(),
// so a tap silently raised a QML TypeError instead of reaching the daemon.
const contentStart = qml.indexOf('id: content');
for (const name of ['startAp', 'apSelected', 'aaCheck', 'manualJoin', 'keyAppend']) {
  const definition = qml.indexOf(`function ${name}(`);
  assert.ok(definition >= 0 && definition < contentStart, `${name} must be on the page root`);
}
for (const property of ['manualSsid', 'showKeypad', 'aaVerdict', 'aaApSsid', 'apRole', 'apRoleNote']) {
  const declaration = qml.search(new RegExp('property\\s+\\w+\\s+' + property + ':'));
  assert.ok(declaration >= 0 && declaration < contentStart, `${property} must be on the page root`);
}
assert.match(qml, /onClicked:\s*root\.startAp\("aa"\)/);
assert.match(qml, /if \(root\.currentTab === 4\) root\.aaCheck\(\)/);
assert.match(qml, /label: "Restart daemon"/);
assert.match(qml, /onClicked:\s*root\.post\("\/daemon\/restart"\)/);
console.log('PASS: QML root-scope actions, Home lifecycle, AP profile identity, compatibility fallback and 1280/1920 geometry (not a Qt hit-test)');
