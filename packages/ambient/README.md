# Ambience — ambient lighting for the Ioniq 5 Gen5W

An app for the SCOURGE launcher: reactive ambient lighting driven by the
NDG-derived `luce` daemon (GPL-3.0-or-later, LocalPaperAI/luce) - speed,
music (ALSA tap), charging, regen and safety-accent sync on the car's
own dual-zone cabin lights, with BCM EEPROM wear guard profiles.

```sh
sh scripts/build_payload.sh packages/ambient/out/usb   # zig glibc-2.25 build (luced + tap)
sh tests/test_luce.sh             # host daemon build + HTTP/sim smoke (needs zig)
python3 tests/test_qml_contract.py  # overlay rules + injection snippets
sh tests/test_installer.sh        # installer + injection round-trip
sh scripts/build_payload.sh packages/ambient/out/usb
sh scripts/package_release.sh 1.0.0   # hub release: tarball + sidecar in dist/
```

What it does, one line each:

- **modes** — dual (upper=speed, lower=music), speed, music, charge (SoC
  glow while charging), regen (signed motor power), off;
- **music** — lock-free ALSA extplug tap of `main_48k` (CarPlay/AA/USB/BT),
  3-band DSP + beat detection;
- **safety accents** — blind-spot/cross-traffic/door/hazard flashes with
  priority restore;
- **output** — the vendor AppSetup modelUsm setters via the tmpfs bridge
  QML (CAN 0x4AD/0x05F + mandatory idle reset), wear-guarded TX budget;
- **UI** — the native 1920x720 luce app as `AmbientPage.qml`, opened from
  the SCOURGE launcher tile only (no factory menu tile).

Status: **WIP — host tests pass; only a limited on-car install/restore and read-only capture have been exercised.** The 2026-11-28 USB install reported OK, but follow-up diagnostics found the daemon inactive and the restore returned PARTIAL. The 2026-11-29 D-Bus capture found no ambient-light command. No physical light output is validated; the factory frame layout remains unknown and no default MICOM template ships. See `SPEC.md` for the contract, `docs/HARDWARE.md` for current evidence and `docs/README_STICK.txt` for the guarded install steps.

Layout:

```
src/luced.c + src/pcm_tap.c     luce daemon (127.0.0.1:8790) + ALSA tap plugin
artifacts/qml/…                  AmbientPage.qml, AmbientTile.qml, AmbientSlider.qml
artifacts/assets/ambient/…       generated tile icons (scripts/make_icons.py)
artifacts/systemd/…              ambient-daemon.service
scripts/                         payload builder, installer, restore, QML injector
tests/                           host daemon + installer tests
```
