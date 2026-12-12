# launcher — developer guide

How the SCOURGE launcher package and its installer work, how to build and
test them, and how to add an app.  For the user-facing contract see
README.md (install, manifest) and SPEC.md (catalog/card rules); for the
App Store backend see STORE.md.  This note is the internals companion.

This repository (bRANC9/g5w-l-auncher) is the source home of the launcher
package.  bRANC9/hkg_SCOURGE still ships a vendored copy for MODE=all
combos until installing the launcher through the store is proven on a
car — keep the two copies in sync (packages/launcher/ there).  The shared
helpers the build needs (packages/common/) are vendored here too.

## Package layout

    apps/store.app                the App Store tile manifest (launcher's own)
    artifacts/qml/.../HomeScreen/ ScourgeAppsPage.qml, ScourgeAppsRegistry.qml,
                                  AppStorePage.qml
    artifacts/qml/.../component/  STile.qml (the one tile face)
    artifacts/assets/launcher/    store icons (scripts/make_icons.py)
    artifacts/systemd/            scourge-store.service
    src/store_daemon.c            the App Store daemon (STORE.md has the API)
    scripts/build_payload.sh      assembles the USB tree + manifest.md5
    scripts/run_stuff.sh          the installer (this guide, below)
    scripts/run_stuff_restore.sh  restore: card out, hub files out
    scripts/card.instance.qml     the injected carousel-card block
    scripts/card_page.sh          brace-matched injector (all-or-nothing)
    scripts/card.sh               card re-ensure step for the combo master
    scripts/recover-no-ui.sh      dark-screen recovery (becomes run_stuff.sh)
    scripts/make_icons.py         tile icon generator
    scripts/make_store_index.py   maintainer tool: zip -> index entry
    scripts/payload.sh            SINON payload.sh shim (delegates here)
    tests/test_launcher.py        installer/restore sandbox test
    tests/test_store_daemon.py    store daemon end-to-end host test
    STORE.md                      store daemon, index format, trust model
    SPEC.md                       app-package contract, catalog, card rules

Build order inside build_payload.sh matters: shared components are copied
(qml_shared.sh) and the daemon is compiled BEFORE manifest.md5 is
generated, so the digest covers exactly what ships.  The manifest covers
payload/ plus card.sh; run_stuff.sh at the tree root is renamed to
stage.sh by the combo stager and is not listed.

## The hub page at runtime

ScourgeAppsPage.qml is one carousel page of the OEM home screen: a tile
grid (306x249 tiles, 2 rows, columns from the screen width) plus a Loader
that instantiates the tapped app's page into the OEM overlay slot
(y = MENU_BAR_Y, height = DEVICE_HEIGHT - MENU_BAR_Y).

Catalog sources, in order:

1. The generated section of ScourgeAppsRegistry.qml (boot-time default,
   rewritten by every installer run).
2. apps/apps.json next to the page, polled every 5 s: a new app appears
   without a restart.  Each entry's page file is probe-loaded
   (Qt.createComponent) and dead tiles are skipped.

Page contract (see SPEC.md §2 for the app-package side):

- open() / close(), signal goHome(); the hub Loader sets launcherManaged
  when it hosts the page, and unloads on goHome/closed.
- The page owns visibility (requested flag synced with visible) — never
  bind visible directly, legacy hosts assign .visible (see the comment
  block in WifiPage.qml).
- Screen-change/app-manager auto-close must be guarded by
  !launcherManaged, or the hub can never reopen the page (this class of
  bug caused several rollout iterations; AppStorePage.qml is a reference
  implementation, as is FakeEnginePage in its package).

## The installer (scripts/run_stuff.sh)

Set -u is on: a block inserted before the variable definitions kills the
stage silently (result stays "missing").  Keep definitions above use.

Stages, in order:

1. Helpers: PATH/USB_DIR/RW_DIR/QML_ROOT/CARD_PATCHER defaults (below),
   log/result/fail functions, source install_io.sh + apps.sh +
   components.sh, verify manifest.md5 against the stick.
2. io_init, trap io_restore_root on EXIT, io_settle_root (remount rw only
   if / is ro; always restored ro afterwards — /etc and /app are ro).
3. LAUNCHER_MODE=card short-circuit: only re-ensure the carousel card
   (the combo master calls this after all stages, because battery/wifi/
   tweaks replace the shared menu file with their own variant).
4. QML files: copy NEW_FILES (hub page, registry, AppStorePage, STile)
   plus every payload component/*.qml (shared set + store page deps).
5. App manifests: register this bundle's apps/*.app, then apps_generate
   rewrites the registry GENERATED section and apps.json from every
   manifest found on the unit, ordered by order=, skipping apps whose
   page file is missing.
6. Carousel card: unless a no_card marker is on the stick, run the
   card patcher (card_page.sh) on QHMI_HomeScreenMain_Advanced.qml:
   backup first (io_backup_* retention in common), up to 3 tries,
   rc=4 means anchors missing (card=unavailable, OEM grid untouched).
7. App-store daemon: copy the binary via temp file + rename (safe for
   store self-update while the old daemon runs), install the systemd
   unit, write /rw_data/launcher/store.conf if absent, enable + restart.
8. Clear QML caches, write the result line, exit.

Result line (run_stuff_result.txt on the stick):

    status=OK|FAIL qml=files|absent|skipped apps=<n>
    apps_skipped=<ids|none> card=added|already|unavailable|skipped|
    no_patcher|no_home|failed restart=deferred|none store=on|off
    log=<path>

Failure reasons are machine greppable: io_helper_missing,
apps_helper_missing, manifest_missing, manifest, io_init,
root_read_only, qml_mkdir, missing_qml:<file>, qml_copy:<file>,
qml_component_copy:<file>, apps_registry_write.  The install log is
$RW_DIR/install.log (/rw_data/launcher/install.log on the car).

Environment overrides (used by the sandbox tests):

    LAUNCHER_PATH        installer PATH (default system dirs)
    USB_DIR              stick root (default /media/usb)
    LAUNCHER_RW_DIR      rw state dir (default /rw_data/launcher)
    LAUNCHER_QML_ROOT    AppHomeScreen root (default /app/share/AppHomeScreen)
    LAUNCHER_CARD_PATCHER  card patcher path override
    LAUNCHER_MODE        install (default) or card
    SCOURGE_DEFER_UI_RESTART=0  restart the UI now instead of deferring

Restore (run_stuff_restore.sh): stops/disables/removes the store unit
and binary, reverts the card from the patcher's backup, removes the hub
files (ScourgeAppsPage, ScourgeAppsRegistry, AppStorePage, STile).  App
manifests intentionally stay: they belong to the app packages, whose
pages remain installed for the stock launcher.

Dark screen recovery: copy scripts/recover-no-ui.sh over run_stuff.sh
at the stick root and replug — it reverts the card, clears caches and
restarts AppHomeScreen.

## The combo (MODE=) integration

- MODE=launcher: this installer only.
- MODE=card (internal): card re-ensure only.
- MODE=all: launcher runs first (app host), feature stages after, then
  the combo master calls card.sh to re-ensure the card (a whole-file
  menu swap by wifi/battery/tweaks can delete it).  Stage order and the
  registry live in packages/common/components.sh (docs/33 in
  hkg_SCOURGE).

## Adding an app (checklist)

1. Page file in HomeScreen/ implementing the contract above
   (reference: AppStorePage.qml for a hosted page, FakeEnginePage for a
   standalone one).
2. apps/<id>.app manifest (SPEC.md §3) copied into the payload apps/
   dir by the package's build_payload.sh.
3. Icon: generate 99x99 PNGs (scripts/make_icons.py pattern in the
   launcher/tweaks packages) or reuse a factory 99x99 icon URI.
4. After its files land, call apps_install_bundle (common/apps.sh) so
   the catalog regenerates in the same run.
5. Tests: manifest/catalog assertions belong in the package's installer
   sandbox test; visual check via tools/qmlrender (hkg_SCOURGE).
6. Store registration (optional, for store installs): follow
   REGISTERING.md in this repository (build, publish zip, index PR).

## Build, test, render

    sh scripts/build_payload.sh /tmp/launcher-out   # USB tree
    python3 tests/test_launcher.py                  # installer sandbox
    python3 tests/test_store_daemon.py              # daemon E2E (host cc)
    python3 ../common/test_apps.py                  # registry contract
    sh -n scripts/run_stuff.sh scripts/build_payload.sh

Visual checks use the qmlrender harness in hkg_SCOURGE
(tools/qmlrender/render.py --only launcher|store --geom 1920x720);
it reports geometry overflow and writes PNGs to out/preview/.

## Store daemon development

src/store_daemon.c is a single-file C program (no dependencies beyond
POSIX sockets): tiny HTTP server on 127.0.0.1:8097, forked worker
children for download/verify/install/uninstall, job state in
status.json under the work dir.  Config comes from store.conf
(PORT, WORK_DIR, INDEX_URL); see STORE.md for the API, index format
(releases array included), trust model and the USB/SINON bootstrap
paths.  Download transport: busybox wget, then wget, then curl, plus
file:// copies for testing.
