# 33 — Components: one registry, safe menu swaps, the launcher as app host

Status: **offline-validated** (installer sandbox + registry contract tests);
car-pending.

## 1. The failure this design answers

2026-12-02, a `MODE=all` stick run in the car. The Wi-Fi stage installed its own
prebuilt `QHMI_HomeScreenMain_Advanced.battery_tile_wifi.qml` over the live home
screen, exactly as designed, and the file went from 42622 to 27098 bytes. Three
blocks disappeared with it:

| Block | Owner | Marker |
|---|---|---|
| SCOURGE launcher card (carousel page) | `cand` | `SCOURGE_APPS_CAROUSEL_260128` |
| Ambience page + tiles | `ambient` | `AMBIENT_TILE_V2` |
| Parked engine sound page + tile | `fake-engine` | `FAKE_ENGINE_TILE_V2` |

Nothing re-injected them: `cand` was not part of that bundle's `STAGE_ORDER`, and
the installer's only protection (`install_menus=0`) was gated on
`SCOURGE_SUBSET_RUN=1`, which `MODE=all` never sets. The marker list it compared
against did not know `cand`'s markers either.

The root cause is not one stage: two incompatible strategies live in the same
five shared menu files.

- `battery`, `wifi`, `tweaks` install a **whole prebuilt variant** ("this
  bundle's tile set"). The OEM file is positional (grid slots, page counts), so
  they refuse an unknown file instead of guessing.
- `ambient`, `fake-engine`, `cand` **inject a block** into the live file
  (brace-matched, `qml_inject.sh` / `card_page.sh`).

A whole-file swap always wins over an injected block.

## 2. The registry (`packages/common/components.sh`)

One file, POSIX sh, no awk and no python (the unit's awk aborts). It is the single
source of truth for three things:

1. **Components and their package.** `wifi-core`, `wifi-bt`, `battery`,
   `tweaks`, `ambient`, `fake-engine`, `cand`, `aa-boot`, `carplay`,
   `java`, `hudnav`, `projection`, `migrate`.
2. **Requirements.** A bare name is a hard requirement (must be in the same
   bundle); a `?` prefix is a runtime requirement (the unit must have it, the
   bundle need not carry it) — `aa` and `carplay` ride the WiFi/BT stack, and
   `carplay` may be installed standalone beside a WiFi app another bundle put
   there.
3. **The home-screen blocks each component owns.** Derived into
   `SCOURGE_MENU_MARKERS`. The battery, Wi-Fi and tweaks menu installers ship the
   helper as `payload/lib/components.sh`; the launcher also carries it.
   `menu_markers_not_owned_by_package` lets Battery classify known foreign blocks
   in an unrecognized shared QML variant without maintaining a second marker list.

`components_order` emits the install order: dependencies first, then the canonical
order (`SCOURGE_ORDER_BASE`) as a tie-break, then `SCOURGE_ORDER_TAIL` (`cand aa`: cand
 follows menu swaps; AA runs last). `compose.sh` uses it instead
of a hardcoded list, fails on a missing hard requirement and prints the runtime
ones as notes.

## 3. The swap verdict

`menu_swap_verdict <live> <staged> <own-marker> <force> <subset>` returns one
token; the installers log the reason and report it in `run_stuff_result.txt`:

| verdict | when | effect |
|---|---|---|
| `install:force_menu` | `force_menu` file on the stick | replace, and report what was dropped |
| `keep:subset` | subset run over a screen that already carries this tile | keep the menus |
| `keep:foreign` | the live file owns a block the staged file cannot re-inject | keep the menus |
| `install:own_missing` | a swap is needed for this package's own tile, blocks will be lost | replace, log a warning |
| `install:clean` | nothing to lose | replace |

The decision is **data-driven**: `menu_markers_lost` diffs the markers of the two
files. It is never derived from `MODE`, because "MODE=all means every package is
in the bundle" is the assumption that broke.

New result fields: `menus=0|1`, `menus_reason=…`,
`menus_dropped=MARKER,MARKER` (comma separated so key=value parsing survives).

## 4. The launcher owns the tiles (phase 2, implemented)

The SCOURGE launcher (`ScourgeAppsPage` + `ScourgeAppsRegistry` in `cand`
today) is already an app host: a catalog, a grid allocator, a `Loader` that
instantiates the selected page and a carousel page list. The plan is to move it
to its own package and let it own tile management, so no feature package touches
the OEM menu files:

1. **Done:** `packages/launcher` — the hub page (`ScourgeAppsPage`), the
   manifest-driven `ScourgeAppsRegistry`, the one tile face (`component/STile.qml`),
   `apps_generate` (`packages/common/apps.sh`) and the only injected block,
   `SCOURGE_LAUNCHER_CARD_260128` (it migrates the three cand-era markers).
   The launcher runs **first** in a combo (it is the host every package registers
   into), and its card is re-ensured **after the last stage** by
   `combo/launcher/card.sh`: on a first install the live file carries no SCOURGE
   marker yet, so the wifi/tweaks variant swap legitimately replaces it and the card
   would otherwise be gone until a second run.
2. **Done:** an app ships `apps/<id>.app` (id, title, detail, glyph, page, component,
   order, signalIcon). `battery`, `wifi` (two apps), `ambient`, `fake-engine` and
   `cand` ship one; their installers call `apps_install_bundle`, which registers the
   manifest and regenerates the catalog section of
   `HomeScreen/ScourgeAppsRegistry.qml` from everything it finds on the unit
   (ordered by `order=`, skipping any app whose page is missing).  The catalog
   lives inside the registry file on purpose: a separate generated type would have
   to be instantiated inside a `QtObject`, which has no default property — a QML
   error that took the whole home screen down ("always dark", 2026-12-03).
   A generated QML array is used because the unit's Qt has no
   `Qt.labs.folderlistmodel` and there is no python.
3. **Remaining:** the feature packages still install their OEM-grid tile as well.
   Their tiles/pages are now reachable from the launcher, so the next step is to
   drop the tile injection (and its variant slot) per package, on-car validated one
   package at a time. `cand` already defers: when the launcher card is present it
   installs only its own page/tile and reports `card=external`.
4. Field recovery: `packages/launcher/scripts/recover-no-ui.sh` (copy over
   `run_stuff.sh` on the stick, replug) reverts the card, clears the QML caches and
   restarts AppHomeScreen — a dark screen from a hub install needs no laptop.
5. Optional, later: a `scourge-components` daemon (next free port after 8095)
   serving `/components` and attaching/detaching app manifests, so an app can be
   added without a stick run.

Until step 3 lands, the verdict in section 3 is what protects the blocks: it keeps
a live home screen that owns something the bundle cannot put back, and says so.
