# Shared QML component set

Full contract, rules and verification steps: [docs/31-qml-component-set.md](../../docs/31-qml-component-set.md).

`packages/common/qml/component/` is the one place a SCOURGE page takes its
building blocks from.  `packages/common/qml_shared.sh` copies the whole set into
every package payload (before that package generates its manifest), so a
`MODE=wifi` install can never carry a different `SButton` than a `MODE=all` run.

| component | what it replaces | notes |
|---|---|---|
| `STheme.qml` | inline hex colours and font sizes in every page | the only place colours/sizes are declared |
| `SButton.qml` | `WifiButton`/`TweaksButton`/`Wifi1bButton` bodies and the hand-rolled `Rectangle+QText+MouseArea` pills | `nav` preset: radius 10 / 54 / 24 px; `pill`: radius 21 / 42 / 18 px; `beepOnClick` + slide-off cancel follow styleguide §4 |
| `SCard.qml` | card/panel rectangles | `default property alias content`, `padding` |
| `SLabel.qml` | `QText` with the same size/colour/elide | tokens from `STheme` |
| `SStatusLine.qml` | dim one-line status text | bounded to its parent width, so a long daemon message cannot run off the page |

## Rules

1. A page sets properties; it does not copy a body.  The per-package button
   files are three-line presets (`SButton { radius: 10; height: 54 }`).
2. Never ship a second file with an existing component name: the installed
   `component/` directory is shared, so the last installer wins.  `BatteryTile.qml`
   was duplicated with different content until 2026-11-30; the wifi bundle now
   borrows the battery package's file.
3. Menu/home-screen BASES (`QCustomizedMenuListAllowEmpty*`, `QHMI_*`, `Screen_*`)
   are excluded from that rule on purpose: each bundle's copy carries that
   bundle's tile set.
4. Verify with `tools/qmlrender/render.py` (offscreen render + "items outside the
   page" report) and the Qt Quick tests; a component change must not move the
   pixels.

## Migration status

- done: the three per-package button presets, the four Battery pills, the Wifi
  role-note and failure line, the Battery debug footer, and 21 plain text labels
  (13 in WifiPage, 8 in BatteryPage) that are now `SLabel` — verified
  pixel-identical by rendering at 1280x720 and 1920x720 before and after.
- one label stayed a plain `QText` (the password-dialog hint at x:540): as an
  `SLabel` it rendered 276 pixels differently at 1280, so the vendor default
  `SLabel` does not reproduce applies there.  `SLabel` therefore does **not**
  set `wrapMode` (forcing `NoWrap` shifted the 1280 layout).
- `AmbientPage` has render coverage: `tools/qmlrender` gained an `ambient`
  target with its own Qt Quick setup (`setup_ambient.cpp`, the package ships no
  harness), so the page renders at 1280x720 and 1920x720 like the others.
  - `AmbientPage` toolbar is fully on `SButton`: "Lights on/off" (selected = lit,
    white text when lit, same focus-grey ring), "Capture frames", "Save to USB"
  and "Home" (with `beepOnClick`).  All four render **pixel-identically**.
  - two things unlocked them: `labelInset: -1` keeps the label's natural width
  (the old buttons never constrained it, and a bounded label re-flowed the
    glyphs by a pixel at 1280), and `borderSelected` — without it a `selected`
  button drew the accent ring instead of the OEM focus grey.
  - **colours now have one owner.** `STheme` gained the OEM-backed tokens
  (`oemPanel`, `oemFocus`, `stateOn`, `stateOnText`) which bind to the vendor
  `ConstantModel` values with a fallback, plus the semantic pair
  `selection`/`selectionBorder`.  The Ambient toolbar and Battery page read
  only tokens now (36 + 22 references migrated), so "why is this one blue and
  the others green" has a single answer: `stateOn` = the device is on,
  `selection` = this item is the chosen/running one.  Both renders stayed
  pixel-identical.
  - `SCard` is in use: the charge-door card on `BatteryPage` is built from it
  (radius + surface + ring from the theme), rendering identically.
  - **verification now runs as a ratchet** (`packages/common/test_qml_shared.py`):
  an API lock on every component's public properties, a "no dead component"
  check (`SCard` sat unused in every payload until the door card adopted it),
  and per-page usage counters — shared-component counts may not drop and inline
  colour literals may not grow.  Current baseline: SButton 4/2/4/0/0,
  SLabel 8/13/0/0/0, SCard 1, hex 76/180/13/60/13 (battery/wifi/ambient/
  tweaks/fake-engine).
  - next: `TweaksPage` and `FakeEnginePage` still have no `SButton`/`SLabel`
  instances and hold 60 + 13 inline colours; `WifiPage` carries 180.