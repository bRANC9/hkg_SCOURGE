# Cross-tab context archive — 2026-12-05

Purpose: preserve concise handoffs before closing completed/read-only tabs. This is a status snapshot, not an instruction to commit or delete. No repository changes were staged, committed, or discarded for this archive.

## Main checkout snapshot

- Initial inventory: 154 paths (117 tracked, 37 untracked). Snapshot before this docs refresh, after ee3ab1ac, e0f45476, afc10044 and c2825501: 134 paths (97 tracked, 37 untracked), no staged entries; HEAD is c2825501. Counts change as tabs work.
- No whole-tree cleanup was performed. Generated binaries and unconfirmed delete/re-add states remain in place.
- Unresolved: docs/26-firmware-260820.md is a worktree deletion but remains in HEAD; docs/35-wifi-projection-ui.md and packages/wifi/tests/test_projection_ui.py are untracked replacements of versions deleted in fc6c2ed3. The untracked packages/aa/aa_sessiond and tools/vm/bzImage.20261201 are generated artifacts; keep them out of source commits.
- Latest request: refresh Markdown and commit safe groups. WIP, generated binaries, uncertain delete/re-add pairs and the already-mixed fc6c2ed3 history are not being rewritten or swept into new commits.

## Current main-tab work

- REA/Ghidra on vbtd-51 and vbtd-63 confirmed the HSP2 ABI; further analysis of liblinux-head-unit.so/libreceiver-lib.so resolved the vendor WPP framing and field layout. The shim now defaults to body-only length and StartResponse status field 3; the fake phone and host vectors match. No real phone session is proven.
- Checks passed: make -C tools/aa check; make -C packages/aa check; git diff --check. These are host tests, not car validation.
- Component ownership and the already-applied install gate were committed as ee3ab1ac after component/combo tests and shell syntax passed. DSP handoffs were archived in e0f45476; OEM icon URI wiring/manifests were committed in afc10044 after the app registry test passed. CAND asset packaging was committed in c2825501 after its installer and daemon host suites passed; car validation remains pending.
- Wi-Fi AP status now distinguishes zero clients from unavailable station-table data and exposes a bounded MAC list; success-path radio diagnostics are trimmed. The changes remain car-unvalidated.
- Launcher app manifests use OEM AppHomeScreen image-provider URLs for color icons (afc10044). Manifest/launcher tests passed; the RIGIMG stick was not reflashed at the last check.
- docs/30-vbtd-aa-bootstrap.md and packages/launcher/SPEC.md were updated for RE evidence and OEM icon sources.

## Tab handoffs

### Android Auto frissítés — tab:t_mwrpu1ah_725c4w1k2z2p_3

- Owner reported idle/safe after handoff, and the tab is now absent from the live link list. No stage/commit/delete was performed by that tab during inventory.
- Component registry gap is closed in packages/common/components.sh, packages/common/test_components.py, packages/battery/scripts/run_stuff.sh and docs/33-components.md; component/combo tests and shell syntax passed.
- AA session-daemon/bridge/TLS additions are not certified complete. Wi-Fi UI/daemon/mode changes remain uncommitted and need device validation.
- WiFi1b wireless CarPlay work is research/offline validated, not an on-car-ready release. tools/aa_wpp_probe.py and tools/bt_aa_scan.sh are intentional text probes, not generated outputs.
- VM tracked harness changes were previously validated (13 scenario tests plus 10 AA package tests). VM probe/scenario files are source; bzImage.20261201 is a generated kernel test image.
- The docs/35 and wifi/test_projection_ui delete/re-add pairs are not confirmed as intentional.

### CAN daemon design — tab:t_mx3o71dy_1q1v5z0e6b02_1

- Owner says idle and safe to close after handoff; no active jobs and no inventory edits.
- Battery Owner-menu UART sequence is software-integrated but not car-validated. packages/battery/tests/test_can_source.py is intentional source; owner reported 7/7 host tests passed.
- packages/battery/src/can_sniff, can_uds and micom_tap are generated static-PIE binaries copied into payloads; do not treat them as source or delete without approval.
- CAND base is committed (6a861b3b); the remaining app manifest/build/run registration deltas appear complete.
- AmbientPage.qml is MM: the staged hunk uses OEM HomeThemeHelper colors and the unstaged hunk uses STheme palette tokens. Final palette choice remains unresolved. Fake-engine only has app-icon metadata changes.
- tools/qmlrender/setup_generic.cpp contains the owner’s completed render-fixture mocks for FONT_SIZE_39 and buttonBackClicked.

### Ioniq5 DSP szoftver — tab:mobile-4872542d

- Read-only Bose/Musway DSP assessment; no code. The tab wrote docs/37-audio-dsp.md and docs/38-ctx-audio-dsp-2026-12-05.md, released both file claims, and is now absent from the live link list; both handoffs remain in the repository.
- Conclusion: head-unit software can provide a two-channel pre-EQ, but crossover, time alignment, upmix, limiting and speaker protection remain inside the amp. The micom audio surface is an unproven software-control lead; external DSP/amp is the predictable hardware route.

### Ioniq5 mod review — tab:t_mwwbfpo3_020z1v1w431u_3

- Owner says idle and safe to close. The tab’s own edits were battery SPEC, Wi-Fi README and previously battery daemon/docs notes; the live bridge port was not completed.
- Next technical step from that review: validate the battery UART sequence on vcan/authorized car, then port the iAP2/SPP bridge into the Wi-Fi daemon.

### DMCA Git közzététel — tab:t_mx2zhcgi_0p5h2c6e3c3u_2

- The earlier cleanup/retention work is committed in 056c2350 and 4a06f947. The battery OEM purge and fork history rewrite are complete: fc6c2ed3 records the six OEM-path removals/policy cleanup; da3013b3 records the fork-only filter-repo mirror rewrite. Upstream history was not rewritten; owner reports a fresh fork clone with zero OEM objects (442 commits, 5.4 MB). The tab owner has no active jobs or edits and says it is safe to close.
- Important: fc6c2ed3 accidentally included staged hunks from other tabs (README/docs, components, launcher, Wi-Fi/UI/tests). Content remains in history, but feature attribution is mixed. No reset/split/revert has been done; the user must decide before any history cleanup.

### Drive Listing — tab:t_mwnrdb77_1q6k2d1e3a34_1

- Read-only research; no file edits, jobs or uncommitted work. Safe to close. Tab was removed from the live link list during this archive.
- Findings: missing tweaks QML bases are not separately published; reconstruct from package artifacts and stock firmware. A rooted head unit cannot stop the reported keyless-emulator theft attack; use VIN-based Hyundai security inquiry and independent physical protections.

### AndroidAuto EV/HUD — tab:t_mx69hr5y_4d6g4j6u124l_1

- Read-only review/SSH snapshot; no files, jobs or uncommitted changes. Safe to close; tab was removed from the live link list.
- Prior HU snapshot had the AA shim loaded and an RFCOMM listener, but no verified phone OPEN/WPP, wireless projection, EV-data handoff or HUD output. A later SDP/chooser update had not been car-tested in that tab.

### Repó értékfelmérés — tab:t_mwnth9sv_1q6k2d1e3a34_2

- Tab left the live link before a complete handoff. Its owner says prior Wi-Fi-daemon work is committed (50b06ef0 and follow-ups), and it did not own several current dirty files. Treat the rest as unknown owner/in-flight. Tab is no longer in the live link list.
- Preserved generated outputs identified by that owner: out/ui-screenshots/phone-projection.png and .raw; out/full-appchooser-20261202 (older bundle, not current); tools/vm/bzImage.20261201.

## Safe-close recommendation

- Drive Listing, Repó értékfelmérés, Ioniq5 mod review, AndroidAuto EV/HUD, Ioniq5 DSP, CAN daemon design, and Android Auto frissítés are absent from the live link list; their handoffs are recorded above. DMCA Git reports its work complete and no active jobs/edits, so it is also safe to close.
- The main tab cannot close peer top-level tabs: link tab_close returned not-your-child. No peer tab was closed from here; close safe tabs in the client UI.