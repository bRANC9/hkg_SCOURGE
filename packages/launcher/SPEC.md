# launcher — specification

## 1. Scope

The launcher is the app host of the SCOURGE UI.  It provides exactly one entry
point on the factory home screen (a carousel card with tile pages) and lists every
app that registered a manifest and has its page installed.

It is **not** a package manager and **not** a dependency resolver: it reads what the
installers registered.  Package dependencies live in
`packages/common/components.sh` (docs/33 §2).

## 2. Contract with an app package

An app package MUST:

1. install its page into `<qml>/HomeScreen/<Page>.qml` (a type exposing `open()`
   and `signal goHome()`, or a self-opening page);
2. ship `apps/<id>.app` and copy it into `payload/qml/AppHomeScreen/qml_eco3.0/apps/`;
3. call `apps_install_bundle "$PAYLOAD/qml/AppHomeScreen/qml_eco3.0" "$QML_DIR"`
   after its files are installed (`packages/common/apps.sh`);
4. not edit the shared menu files for a tile.

## 3. Manifest fields

| Key | Required | Meaning |
|---|---|---|
| `id` | yes | stable id, also the manifest file name |
| `title` | yes | tile caption |
| `glyph` | yes | short fallback text in the tile icon (2–7 chars) |
| `icon` | no | OEM `image://AppHomeScreen/home/99x99/..._n.png` URI; the factory color icon when available |
| `page` | yes | page file name inside `HomeScreen/` |
| `order` | yes | integer tile order across the catalog |
| `detail` | no | one-line description (kept for the future detail view) |
| `signalIcon` | no | `1` renders the bus-style illustration |
| `component` | no | the `components.sh` component this app belongs to |

Unknown keys are ignored, so a newer manifest still loads on an older launcher.

## 4. Generated catalog

The `GENERATED` section of `HomeScreen/ScourgeAppsRegistry.qml` is rewritten on
every install (a separate generated type would be instantiated inside a
`QtObject`, which has no default property — that is a QML error and it takes the
home screen down):

```qml
QtObject {
    readonly property var catalog: [
        { id: "can", title: "CAN monitor", glyph: "CAN", page: "CanPage.qml", detail: "…", signalIcon: true },
    ]
}
```

Why a generated file and not a directory scan: the unit runs Qt 5.15 without
`Qt.labs.folderlistmodel`, so QML cannot list a directory, and there is no python
on the unit.  The installer writes a plain QML array literal instead.

## 5. Card patch

`scripts/card_page.sh` (no awk, no python — the unit's awk aborts) inserts one
block into `QHMI_HomeScreenMain_Advanced.qml`: the hub page components, the page
count and the page list.  It is all-or-nothing: every anchor must appear exactly
once, or nothing is written and the exit code is 4 (`card=unavailable`).  The write
is atomic (sibling temp + rename) and keeps the file's SMACK64 label.

It also migrates the two predecessor blocks (`CAND_CARD_260128`,
`SCOURGE_APPS_HUB_260128`, `SCOURGE_APPS_CAROUSEL_260128`) so a unit installed
before the launcher moved out of `cand` ends up with one hub page, not two.

## 6. Restore

`run_stuff_restore.sh` reverts the card from the patcher's backup and removes the
four launcher files.  The `apps/*.app` manifests stay: they belong to the app
packages and their pages are still installed.
