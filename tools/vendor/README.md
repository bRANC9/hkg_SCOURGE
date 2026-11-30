# Vendor-derived artifacts: ship the delta, never the vendor file

The head unit ships LG/Hyundai QML pages, daemons and firmware. Those files are
not ours to redistribute, and a modified copy of one is a derivative work: it
carries the vendor content, not just our change. What is ours — and therefore
redistributable under this repository's licence — is the *delta* plus the hashes
that pin the base it applies to.

So the rule for this tree:

| Artifact | How it is shared |
| --- | --- |
| New file written by us (our QML pages, `wifi_daemon.c`, shell, docs) | committed whole, AGPL-3.0-only header |
| Vendor file we modify (e.g. `QHMI_HomeScreenMain_Advanced*.qml`) | committed as a unified diff under `packages/<pkg>/patches/`, applied to the owner's own dump at build time |
| Vendor binary (e.g. `vbtd-51`, `bcmdhd.ko`) | never committed; `work/rootfs` stays git-ignored, and our notes carry addresses/offsets/hashes only |
| Reverse-engineering output (Ghidra scripts, extracted symbol lists) | ours, committed |

## Tooling

`tools/vendor/patchkit.sh`

```sh
# turn (vendor stock, our artifact) into a patch + pinned digests
tools/vendor/patchkit.sh mk work/rootfs/app/share/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.qml \
    packages/battery/artifacts/qml/AppHomeScreen/qml_eco3.0/HomeScreen/QHMI_HomeScreenMain_Advanced.qml \
    packages/battery/patches/advanced.patch

# apply it to the owner's own file; refuses when the base digest differs
tools/vendor/patchkit.sh apply <vendor-stock> packages/battery/patches/advanced.patch out.qml

# audit: list tracked artifacts that are byte-equal to, or derived from, a vendor file
tools/vendor/patchkit.sh check packages/battery/artifacts work/rootfs/app/share/AppHomeScreen/qml_eco3.0
```

Each `<name>.patch` sits next to a `<name>.patch.sha256` holding `base_sha256`
and `result_sha256`. `apply` fails closed if the base does not match: a
different firmware build must not be patched blindly, and the result digest
proves the patch reproduced our artifact byte for byte.

## State of this tree (2026-11-23)

- 25 tracked QML artifacts: **24 are new files of ours**, 1 is the derived
  `QHMI_HomeScreenMain_Advanced.qml` family (4 variants, 132-190 of 572 vendor
  lines differ). The patches for those four are in `packages/battery/patches/`
  and each one round-trips to the artifact byte for byte.
- `work/` (the decrypted vendor rootfs) is git-ignored, so no vendor blob is in
  the repository.
- Third-party code is vendored under `third_party/` with its own licence and the
  `config/third_party.lock` digests.

## Why not ship a patch instead of the whole page

A unified diff contains only changed lines plus a little context, so the vendor
substance never lands in the repository or in a release tarball; the user's own
dump supplies the base. For a page we wrote from scratch this is unnecessary —
there is no vendor content in it — which is why only the `Advanced` family
needs patches.