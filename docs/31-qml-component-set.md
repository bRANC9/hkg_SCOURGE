# 31 — The shared QML component set

Every SCOURGE page (`WifiPage`, `BatteryPage`, `AmbientPage`, `TweaksPage`,
`FakeEnginePage`) is drawn from one small component set that lives in
`packages/common/qml/component/`. This document is the contract: what exists,
what each component replaces, how it is shipped, and how a change is verified.

## Why it exists

Before the set, each page hand-rolled the same control. The copies drifted, and
the drift was not theoretical:

- `WifiButton.qml`, `TweaksButton.qml` and `Wifi1bButton.qml` were three
  40-line files that differed in **three lines** (a payload-marker comment,
  `width: parent.width - 16`, `elide`).
- `BatteryPage` drew the same pill button four times inline; `AmbientPage` had
  four more with their own press/beep handling.
- `component/BatteryTile.qml` existed in **two packages with different content**
  (the WiFi copy had no `pressActive`/slide-off cancel and a literal font size).
  Both installed to the same path, so whichever stage ran last decided the tile's
  behaviour.
- Colours and font sizes were inline hex values repeated per page, which is why
  one screen could show a blue button among green ones: two pages answered the
  same question from two different sources.

## What is in the set

| Component | Replaces | Public API |
|---|---|---|
| `STheme.qml` | inline colours and font sizes | surfaces (`pageBg`, `cardBg`, `cardBorder`, `panelBg`, `panelBorder`, `rowBg`, `rowBorder`), text (`textPrimary/Secondary/Muted/Dim`), state (`ok`, `okDark`, `selection`, `selectionBorder`, `warn`, `error`, `errorText`), OEM-backed (`stateOn`, `stateOnText`, `oemPanel`, `oemFocus`), geometry (`radiusCard/Panel/Pill/Button`, `buttonHeight`, `pillHeight`, `gap`), type (`fontSizeSmall/Body/Status/Button/Title`) |
| `SButton.qml` | the three per-package button files and every hand-rolled `Rectangle+QText+MouseArea` pill | `label`, `selected`, `buttonEnabled`, `onClicked`, look: `radius`, `fontSize`, `bg`, `bgSelected`, `bgPressed`, `borderColor`, `borderSelected`, `borderWidth`, `textColor`, `disabledOpacity`, `elideText`, `labelInset`; behaviour: `beepOnClick`, `pressActive` |
| `SCard.qml` | card/panel rectangles | `radius`, `bg`, `borderColor`, `borderWidth`, `padding`; children go into `default property alias content` |
| `SLabel.qml` | a `QText` with the same size/colour/elide | `fontSize`, `textColor`, `elideText` |
| `SStatusLine.qml` | dim one-line status text | `SLabel` preset: `fontSizeStatus`, `textMuted`, width bound to the parent |
| `SKeyboard.qml` | per-page hand-rolled keypads | bottom-sheet keyboard: one/two bound fields (`label1/2`, `text1/2`, `placeholder1/2`, `password1/2`), `activeField` + `fieldActivated`, signals `keyPressed`/`backspacePressed`/`clearPressed`/`enterPressed`/`hidePressed`; the host owns the strings and the confirm action |

Two semantic tokens matter and are easy to confuse:

- `stateOn` — *the device is on* (the Ambient "Lights on" button). Backed by the
  vendor `ConstantModel.GENERAL_COLOR_PROGRESS_BLUE` with a fallback, so the
  head unit keeps its exact OEM shade.
- `selection`/`selectionBorder` — *this item is the chosen/running one* (a WiFi
  AP profile). This is `SButton`'s default `selected` palette.

## How the set is shipped

`packages/common/qml_shared.sh <payload-qml-root>` copies the whole set into a
package payload. Every package that ships a page calls it from its
`scripts/build_payload.sh` **before** it generates `manifest.md5`, so the copy is
covered by the per-package digest. Consequences:

- a `MODE=wifi` install can never carry a different `SButton` than `MODE=all`
  (the manifests make a divergent copy fail closed);
- the installed `component/` directory stays shared, therefore **one owner per
  file name** — a second package may not ship a different file with the same
  name (`BatteryTile.qml` is the warning example; the WiFi bundle now borrows
  the battery package's copy at build time).

Menu/home-screen **bases** (`QCustomizedMenuListAllowEmpty*`, `QHMI_*`,
`Screen_*`) are deliberately excluded: each bundle's copy carries that bundle's
tile set, and the stages keep the existing menus on a subset run.

## Rules for a page

1. Set properties; do not copy a body. A per-package button file is a three-line
   preset (`SButton { radius: 10; height: 54; fontSize: 24 }`).
2. Read colours and sizes from `STheme` (`STheme { id: theme }` as a child of the
   page root). The vendor `ConstantModel` stays authoritative for OEM shades —
   but through the theme's `oem*`/`stateOn` tokens, not inline.
3. Keep the vendor `QText` as the text element: it carries the OEM font metrics
   and the car's Qt5 behaviour.
4. Do not add a second file with an existing component name.

## Verifying a change

`tools/qmlrender/render.py` renders a page offscreen with mock vendor singletons
and reports two things:

- **RENDER** — the PNG written to `out/preview/<Page>-<W>x<H>.png`;
- **OVERFLOW** — items whose geometry leaves the page, plus `WIDE`/`TALL` entries
  where a child's content is bigger than the box holding it (the "control hangs
  over the neighbour" class no hit-test can see).

```sh
python3 tools/qmlrender/render.py                     # battery, wifi, ambient, tweaks, fake_engine
python3 tools/qmlrender/render.py --only wifi --geom 1920x720
```

Targets and their setup: `battery`/`wifi` use the package's own Qt harness
(`tests/qt/setup.cpp`); `ambient`, `tweaks` and `fake_engine` have none, so
`tools/qmlrender/setup_generic.cpp` provides the vendor singletons they read.
A visual change is only accepted when the render is **byte-identical** to the
pre-change PNG at both 1280x720 and 1920x720 (one page, `TweaksPage`, shows a
live clock — compare its overflow report instead).

Alongside the render, these run on the host:

- `packages/common/test_qml_shared.py` — the set parses, carries the licence
  header, every page package stages it before its manifest, no component name
  ships two different files, and the button presets delegate to `SButton`;
- `packages/{wifi,battery}/tests/qt/*` — Qt Quick tests that click the controls;
- `packages/*/tests/test_qml_contract.py` (battery, ambient) — page-shape
  contracts, balanced braces, unique ids.

## Status

Migrated: `SButton` (three presets, Battery's four pills, the whole Ambient
toolbar, the WiFi keyboard keys), `SLabel` (21 labels), the WiFi role-note and
failure line, the Battery debug footer, and colour references (Ambient 36,
Battery 22, FakeEngine 4) onto `STheme` tokens.

Not yet: `SCard` is in the set and verified but no page uses it — the card and
panel rectangles are still hand-drawn, page by page. `TweaksPage` still carries
~40 inline hex colours; its buttons already come from `SButton` presets.
