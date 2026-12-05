# 12 — Safety, legal posture, and responsible use

## Safety first

- **Your own hardware only.** SCOURGE is right-to-repair / own-device
  tooling. Never run any of it against a vehicle you do not own or are not
  explicitly authorized to modify.
- **Parked and off-road.** The TOCTOU run, the update flow, and any
  package that sends commands (battery preconditioning, charge door) are
  for a stationary vehicle with an adequately charged 12 V battery. Never
  interact with these tools while driving.
- **Never interrupt an update.** A firmware update writes the inactive A/B
  slot; interrupting it (unplugging, power loss) is the main brick risk.
  The A/B fallback and the rig (docs/04) are the recovery paths.
- **Weston is watchdog-protected.** A Wayland crash triggers a MICOM
  watchdog reset of the whole head unit (docs/ui, Mode G). Any UI
  experiment follows the phased, parked-car procedures in the UI docs.
- **The failsafe is a root channel.** Any stick with a changed
  `run_stuff.sh` executes as root on the unit. Treat your USB sticks like
  root keys; do not plug in sticks you do not control. Change the default
  SSH password and prefer keys (docs/07).
- **OTA discipline.** Do not install OEM updates while rooted without
  checking this repo / the Discord first — an update may close the
  TOCTOU and will revert `/app` customizations. The Tweaks OTA blocker
  exists for this reason and is off by default so USB updates keep
  working.

## Legal posture

*This section describes the posture SCOURGE is designed around. It is not
legal advice; you are responsible for compliance with the laws that apply
to you.*

SCOURGE's design choices, in order to sit squarely within the classic
reverse-engineering exceptions for **error correction** and
**interoperability** (in the EU, the Software Directive 2009/24/EC
Article 5(1) use-including-error-correction and 5(3)
interoperability-decompilation bases; implemented in the Netherlands in
Auteurswet art. 45h ff.; comparable doctrines exist elsewhere):

1. **Purpose.** The project's documented purposes are fixing defects and
   long-standing annoyances in firmware the owner lawfully acquired with
   their vehicle (the DST handling, the night-mode resets, the disclaimer
   flow), and achieving interoperability with the owner's own software,
   network, and devices (running owner code, SSH/WiFi, CarPlay with the
   owner's phone). The docs and README frame the work accordingly —
   because that is what it genuinely is.
2. **Lawful acquirer.** Every tool operates on firmware the vehicle owner
   already lawfully possesses. The repo says so prominently, and the tools
   are useless without the owner's own package + key.
3. **No redistribution of OEM material.** The repo ships **no** firmware
   images, no OEM binaries, no OEM-derived artifacts. Everything
   OEM-derived is generated at build time from the user's own package.
   Patches are expressed as programmatic patchers operating on the user's
   own files, not as redistributed diffs of OEM content.
4. **No third-party code redistributed.** Dependencies (the TOCTOU repo,
   the public TE2 tooling, nudl, dropbear, tzdata) are fetched at
   setup/build time from their upstreams, pinned and hash-verified
   (`config/third_party.lock`). Where a modified upstream tool was
   needed, the delta ships as a patch, never a whole file.
5. **No secrets.** The TE2 content key is fetched from public community
   tooling at setup time, never committed. It is a symmetric content key —
   it cannot forge signatures, which is precisely why the project needed
   the TOCTOU approach rather than any signing capability.
6. **No OEM private key is used or forged anywhere.** The signed manifest
   stays byte-identical; the boot images stay genuine.
7. **Information minimization.** Unused vulnerabilities (e.g. the USB
   automount command injection) are deliberately not published. Platform
   behavior that blocks owners (the AppLauncher `.sign` verification) is
   documented as documentation, not weaponized.

## What is published, and what never is

The published set is the *method*, never the OEM material it operates on:

- **Committed:** first-party source (daemons, patchers, tests), the patch
  series against fetched upstreams, fetch pins and hashes
  (`config/third_party.lock`, `config/firmware_locks*.env`), and the docs.
- **Never committed:** firmware packages and decrypted rootfs trees, OEM
  binaries and libraries, **verbatim OEM QML**, captured `base/` snapshots,
  TE2 key material, credentials, and logs carrying personal data. They live
  in gitignored `input/`, `work/`, `out/` or in the owner's own capture
  directory; `policy_check.py oem` enforces the list on every commit.

The bar a module has to clear before it is pushed:

1. **Fetch, do not vendor.** Third-party or community code enters through a
   pinned, hash-verified fetch into `third_party/`; the repo carries the pin
   and our delta as a patch (`packages/hudnav`, `packages/projection` are the
   worked examples).
2. **Patch, do not redistribute diffs of OEM content.** A page or binary is
   changed by a program that reads the owner's own file, verifies its hash and
   writes a new one — the artifact is generated locally, never committed.
3. **State provenance in the file.** Every first-party QML page and component
   carries the SPDX header; an artifact without it is treated as OEM bytes.

**Purged (2026-11-30).** The verbatim stock QML that entered the tree before
this rule existed — `packages/tweaks/base.unowned-20261122/` and the battery
`backup/` + `QHMI_HomeScreenMain_*` artifacts (commits `a5604d3`, `6a0090d`) —
is no longer tracked: the paths are gitignored, a checkout that still has them
keeps them as local references, and the battery payload now resolves them from
the owner's own capture (`BATTERY_VARIANT_DIR`, `BATTERY_STOCK_QML`,
falling back to `packages/battery/base/`) and fails closed without one. Nothing
tracked ships OEM bytes, so `policy_check.py oem` has no backlog left to warn
about. The already-pushed history still contains them, and rewriting it
(`git filter-repo` + force-push) breaks every clone and fork — which is why it
was done on the fork only: `filter-repo --invert-paths` over these paths
(`packages/battery/{backup,patches}`, `packages/{wifi,tweaks}/patches`,
`packages/tweaks/base.unowned-*`, and the battery `QHMI_HomeScreenMain_Advanced*`
variants) followed by `git push --mirror --force` to the fork, 2026-11-30:
442 commits, `main`/`dev` 4cd1a23 → fc9ca3f, and a fresh clone of the fork
carries none of those objects. The upstream history is untouched until its
owner decides; every clone that predates the rewrite (including this checkout)
keeps its old objects, and publishing from one of those needs a fresh clone of
the rewritten remote.

## If a rights holder complains

The posture above is designed so that a complaint has a factual answer, but a
complaint is answered, not argued with:

- **Contact first.** A takedown or a letter goes to the maintainer's GitHub
  address and to the Discord listed in the README; it is acked within a few
  days, not after the platform forces the issue.
- **Take the specific item down first.** The disputed path is removed from
  `HEAD` immediately (and from the release artifacts), then the claim is
  assessed. Do not re-add it while a claim is open, and do not move it to a
  mirror — a counter-notice is about the material removed, and re-posting it
  converts a copyright question into a bad-faith finding.
- **Answer on the merits.** Where the material is genuinely ours, the answer
  is the record already in this repo: what was committed and when, that no OEM
  bytes are distributed, that every artifact is generated from the owner's own
  lawfully acquired firmware (docs/12 above, AGENTS.md rule 2), and — where it
  applies — that the use is by the owner of a lawfully acquired copy for
  error correction, interoperability or repair. Where the claim is right, the
  material stays out.
- **Keep the rebuild path working.** Because the repo ships method, not
  material, a removal of an artifact must not break the owner's ability to
  regenerate it locally from their own package; a takedown that would take
  down the tooling itself is the point at which publishing stops and the
  project goes read-only pending advice.
- **Never re-litigate a settled one.** A removed item is not smuggled back in
  through a "sample", a fixture or a test vector; that is what the `oem` gate
  exists to catch.

## Warranty and disclosure

- Modifying your head unit can void warranties and, done wrong, brick
  hardware. Everything here is **zero warranty** (AGPL-3.0, see LICENSE).
- If you discover a security-relevant issue in this repo's own tooling,
  report it in the repo's issues or on the Discord rather than publishing
  exploit material.
- SCOURGE is not affiliated with, authorized, or endorsed by Hyundai,
  Kia, HKMC, or LG Electronics. All trademarks belong to their owners.

## Attribution (AGPL-3.0 TL;DR)

SCOURGE is licensed under the GNU AGPL 3.0 (LICENSE) **with two
additional terms under Section 7 of that license**, stated at the top of
the LICENSE file:

1. **Attribution (7b).** Conveyors of SCOURGE or works based on it must
   preserve the SCOURGE project attribution — the copyright notices in
   the source files (`SPDX-FileCopyrightText: 2026 The SCOURGE Project
   contributors`) and the LICENSE notice — and include the project line
   in Appropriate Legal Notices where such notices are displayed.
2. **Marking modifications (7c).** The origin of the material must not be
   misrepresented; modified versions must be marked as different from
   the original.

In short: you may use, study, modify, and redistribute SCOURGE,
including commercially, as long as you carry the license forward,
**keep the credit**, mark your changes, and — because it is the *Affero*
GPL — if you offer it as a network service, you must offer its source to
those users. Improvements flow back to everyone. The full terms are in
LICENSE; this summary is not a substitute for them.

(One deliberate exception: the three files under `payload/rootfs/` carry
no SPDX header — their bytes are baked into the firmware image and pinned
by the known-good hash table in docs/03, so they stay byte-identical to
the validated build. The project-level LICENSE notice covers them.)
