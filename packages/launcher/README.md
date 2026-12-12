# launcher — the SCOURGE app hub

**Status: offline-validated** (installer sandbox + manifest/catalog contract tests);
car-pending.

One carousel card on the OEM home screen, and every SCOURGE app as one tile inside
it.  The launcher owns tile management: it decides the grid geometry, the page
capacity and the overflow, so an app package ships **a page and a manifest** and
never edits the shared menu files.

That removes the failure class behind 2026-12-02, when a `wifi`/`tweaks` variant
swap deleted the launcher card, the ambient and the engine-sound blocks from
`QHMI_HomeScreenMain_Advanced.qml` — a page entry that is not in the menu file
cannot be deleted by a menu-file swap.  See `docs/33`.

## What it installs

| File | Purpose |
|---|---|
| `HomeScreen/ScourgeAppsPage.qml` | the tile grid: one page of the carousel, OEM-sized |
| `HomeScreen/ScourgeAppsRegistry.qml` | filters the catalog by "the page is loadable" |
| `HomeScreen/ScourgeAppsRegistry.qml` | the catalog **and** the generated section from `apps/*.app` |
| `component/STile.qml` | the one tile face every app uses |
| the carousel card | `SCOURGE_LAUNCHER_CARD_260128`, injected once, revertable |

## App manifest

`apps/<id>.app`, key=value, installed by the app's own package into
`qml_eco3.0/apps/`:

```
id=can
title=CAN monitor
detail=Signals · frames · live trace
glyph=CAN
page=CanPage.qml
component=cand
order=10
signalIcon=1
```

`apps_generate` (`packages/common/apps.sh`) rewrites the `GENERATED` section of
`ScourgeAppsRegistry.qml` from the manifests found on the unit, ordered by
`order=`, skipping any app whose page file is missing.  Adding an app is a manifest
plus a page — no catalog edit, no dispatch branch.

Emergency: if a hub install leaves the display dark, copy
`scripts/recover-no-ui.sh` over `run_stuff.sh` at the stick root and replug; it
reverts the card, clears the QML caches and restarts AppHomeScreen.

## Build / install / restore

```
sh scripts/build_payload.sh [outdir]      # payload for a stick or the combo stager
MODE=launcher (combo)  or copy run_stuff.sh to the stick root
MODE=restore           # card reverted, hub files removed, manifests kept
```

Result line (`run_stuff_result.txt`): `status=OK|FAIL qml=files|absent apps=<n>
apps_skipped=<ids|none> card=added|already|unavailable|skipped|no_patcher
restart=deferred log=<path>`.

`card=unavailable` means this firmware's home file has different anchors: nothing
was written (the patcher is all-or-nothing) and the OEM grid is untouched.

## Tests

```
python3 tests/test_launcher.py     # installer + restore against a fake root
python3 ../common/test_apps.py     # manifest registry contract
```

## Developer documentation

DEVELOPING.md — installer internals, the page contract, build/test
matrix, combo integration and adding an app.  STORE.md — the App Store
daemon, index format and trust model.  SPEC.md — the app-package
contract.
```
