# Context-export — audio/DSP tab (mobile-4872542d), 2026-12-05

*A tab saját kontextus-kivonata bezárás előtt. A cross-tab archívumba (docs/36)
ez a szakasz emelhető be változtatás nélkül.*

**Tab:** mobile-4872542d · **Állapot:** read-only, idle, nincs aktív job, nincs
commitolatlan szerkesztés rajta kívül: `docs/37-audio-dsp.md` (új) + ez a fájl.

## Feladat

A user azt kérdezte: a bilradiospes-féle **BRS "TuneUp" DSP/erősítő pakett**
(Musway M6v4-512K, 630 W, P&P kábelköteg, Ioniq 5 Bose) — **megoldható-e
szoftveresen**, most hogy root van a fejegységen? Nem kért implementációt,
csak elemzést.

## Következtetés

- A pakett nem DSP-adalék, hanem a **Bose erősítő cseréje**: 6-csatornás Class D
  + 8-csatornás DSP, gyári hangszórókkal, előre behangolt EQ/crossover/time
  alignment.
- A gyári lánc: fejegység → **digitális (SPDIF-család)** → Bose amp (bal
  csomagtér) → analóg high-level → 6 hangszóró. A crossover, az up-mix, a
  limiter és a hangszóró-védelem **az ampban** fut.
- Ezért root-tal: a **hangolás** része részben megoldható (2-csatornás pre-EQ a
  kimenet előtt), a pakett **értéke nem**: wattot, hangszórókénti időzítést,
  aktív 2-utas frontot és az amp belső voicingját nem lehet szoftverből elérni.
- Három reális út: (A) pre-EQ beszúrás a fejegységen — alsa-lib pluginlánc vagy
  `snd-aloop` + userspace DSP; (B) digitális kivétel + SBC/8-csatornás DSP +
  6-csatornás Class D — ez a pakett "szoftveres" változata; (C) a micom audio
  interfészen keresztül elérhető rejtett amp-paraméterek kipróbálása
  (`AskAMPSupportInfo`, `AskSoundSetupInfo`, `SetAudioSetup`,
  `SetAudioSpeakerCtrl`) — ez az egyetlen út, ami *bemegy* az ampba.

## Bizonyítékok (ahogy a tab megalapozta)

| Állítás | Erősség | Hely |
|---|---|---|
| Az amp a micomon keresztül vezérelt, 16 audio-parancs | firmware-ből derivált | docs/15-micom-commands.md §audio |
| Az amp-link SPDIF | derivált, erős | `AskExternalSPDIFAMPVersion` 0x0206, docs/15:373 |
| Head unit → amp digitális; amp a bal csomagtérben; kimenet analóg high-level | közösségi (2021 NE Bose tulajdonosok) | diymobileaudio "IONIQ5 to Mosconi Pico" szál |
| Lejátszás megy a gyári kártyán (beep-út) | **car-observed** | packages/ambient/scripts/run_stuff.sh:58 |
| Csak mikrofon capture PCM-ek, loopback/monitor nincs | **car-observed** | docs/28-session-knowledge-base.md, "Ambient music reactive" sor |
| Az amp 2 csatornát kap és belül csinál 6-ot | **csak következtetés**, nincs mérve | SPDIF 2-csatornás volta miatt |

## Amit a tab NEM csinált

- Nem nyúlt az AA/vbtd/CAND/vbtd-shim vonalhoz, nem volt élő autó-session.
- Nem módosított egyetlen kód- vagy konfigfájlt sem; a repó only olvasva.
- Nem futtatott destruktív git parancsot; a `git status` read-only volt.

## Következő lépések (ha valaki felveszi a fonalat)

1. Autón: `cat /proc/asound/cards; cat /proc/asound/pcm; ls -l /proc/asound/devices`
   → hány playback PCM, hány csatorna, van-e SPDIF/HDMI node.
2. `lsof /dev/snd/*` zene közben → melyik vendor process, milyen PCM-nevet nyit
   (ha nevesített, `/etc/asound.conf`-ból becsomagolható binármódosítás nélkül).
3. `aplay -D hw:<n>,0 --dump-hw-params` → 2 vagy 6 csatorna az amp-feed.
4. `dbus-monitor --system` a `com.lge.car.micom`-ra szűrve, majd a gyári Sound
   settings végigkattintása; a `SetAudioSetup` payloadok naplózása, utána
   `dbus-send`-del való visszajátszás — derül-e ki a UI-n túli paraméter.
5. Csak ezután dönteni A (fejegység pre-EQ) és B (külső DSP) között, méréssel
   (UMIK + REW, cut-first).

## Kockázatok, amiket a doksi rögzít

- A DSP-beszúrásnak **fail-open**-nak kell lennie (pass-through), különben egy
  elszállt processz viszi a csengőhangokat és a telefonhangot.
- Alacsony basszus-emelés csak az amp limiter headroomját költi el.
- `SetAudioSetup`/`SetAudioSpeakerCtrl` írás: parkolva, egy paraméterenként,
  az előző payload mentésével.

## Fájlok

- Új: `docs/37-audio-dsp.md` — a teljes elemzés (állapot, bizonyíték-táblázat,
  útvonalak, probe-terv, kockázatok, nyitott kérdések).
- Új: ez a fájl — kontextus-export.
- Memória: `4c38b717` (project, gotcha) — a lényeg, hogy a következő kör ne
  vezesse le újra.
