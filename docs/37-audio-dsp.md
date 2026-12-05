# 37 — Audio path and the DSP question (Ioniq 5 Bose)

**Status: desk research, nothing car-validated.** This note answers one question
asked on 2026-12-05: *the aftermarket "TuneUp" DSP package for the Ioniq 5 Bose
(e.g. [bilradiospes BRS DSP](https://bilradiospes.no/tuneup/brsdspioniq5/lydpakke-til-hyundai-ioniq-5-hyundai-ioniq-5-2021-2026-med-bose))
— can it be done in software now that the head unit is rooted?*

Short answer: the **tuning** half partly, the **package's value** no. Root gives
us the head unit's PCM path, not the amplifier's outputs.

Cross-links: [docs/15-micom-commands.md](15-micom-commands.md) (amp control
surface), [docs/28-session-knowledge-base.md](28-session-knowledge-base.md) (the
on-car audio probe result), [docs/12-safety.md](12-safety.md).

## 1. What the package actually is

| Item | Value |
|---|---|
| Amplifier | Musway **M6v4-512K** — 6-channel Class D + 8-channel DSP, 6 × 80 W @ 4 Ω, 6 × 130 W @ 2 Ω, 3 × 260 W bridged, 6 high-level inputs with EPS, 2 AUX RCA, **optical stereo PCM input**, 6 speaker outputs + 2 RCA pre-outs |
| Harness | plug & play ISO loom, mounted under the rear seat |
| Speakers | factory ones (front doors, rear doors, centre, sub) |
| Delivered state | EQ, crossovers and time alignment pre-tuned by the vendor |
| Claimed gain | more power per channel, real low-end, "bigger" stage |

So the package is *not* a DSP add-on: it **replaces the Bose amplifier** and puts
its own 8-channel DSP in front of a stronger 6-channel amp. That distinction is
the whole answer below.

## 2. The factory path

```text
  SoC audio (Linux, ALSA)  ──digital, SPDIF-family──▶  Bose amp (left trunk)
        ▲                                                     │
        │                                                     ▼
   vendor media/projection apps                       analog high-level
   (GStreamer, `mfxsink` is video-side)              ▶ 6 drivers incl. sub
        │
   micom (`com.lge.car.micom.audio`) owns amp power, volume, mute, setup
```

The crossover, the up-mix (Bose `Centerpoint`-class processing), the limiter and
the speaker protection all live **inside the Bose amp**. The head unit feeds it a
digital stream; whatever we do in software only changes what goes *into* the amp.

## 3. Evidence, and how strong it is

| Claim | Label | Where |
|---|---|---|
| The platform has an external amplifier controlled by the micom | Derived (firmware) | `com.lge.car.micom.audio`, 16 commands, [docs/15](15-micom-commands.md) §audio |
| That amp link is **SPDIF** | Derived, strong | `AskExternalSPDIFAMPVersion`, opcode `0x0206`, docs/15-micom-commands.md:373 |
| Head unit → amp is **digital**, amp sits in the left trunk, amp output is analog high-level | Community (owner reports, 2021 NE with Bose) | diymobileaudio thread "IONIQ5 to Mosconi Pico", 2025 |
| Playback works from the unit's own card (beep path) | Car-observed | packages/ambient/scripts/run_stuff.sh:58 |
| **Only microphone capture PCMs** were visible; no loopback/monitor PCM | Car-observed | [docs/28](28-session-knowledge-base.md) executive table, "Ambient music reactive" row |
| The Bose amp receives 2 channels and does the 6-channel crossing/up-mix internally | **Inferred** | follows from SPDIF being 2-channel; not measured |

The last row is the one that decides how much a software DSP could do, and it is
not measured. Confirm it before building anything (§6 step 1).

## 4. The hard limits

1. **No watts.** The head unit has no power stage; the amp has. EQ cannot add
   headroom, it can only spend it.
2. **No per-driver processing.** Crossovers, per-channel gain, per-driver delay
   and the up-mix run after the digital link, in the amp. On a 2-channel feed we
   can shape the *sum*, not the individual drivers.
3. **No access to the amp's voicing.** The factory "Bose sound" is the amp's
   tuning; software upstream cannot un-tune it, only pre-compensate it.
4. **The audio path is safety-relevant.** Chimes, warning tones, AVAS and phone
   calls go through the same path, and the vendor apps own it (docs/12).

## 5. What a rooted head unit can still do

| Route | What it buys | Cost / risk |
|---|---|---|
| **A. Pre-EQ insert** — wrap the vendor PCM with an alsa-lib chain (`plug` → `ladspa`/`equal`) or `snd-aloop` + a userspace DSP (CamillaDSP built static for glibc 2.25) | Real parametric EQ, gentle shelves, loudness curve, stereo handling; a measurable improvement over the factory voicing | +5–20 ms latency, one more process that can fail into silence, EVEN `/etc/asound.conf` applies only if the vendor app opens a name we can re-define |
| **B. Digital tap + own DSP amp** — take the SPDIF, run 8-channel DSP on an SBC (the Pi rig already exists), feed a 6-channel Class D | The honest software version of the package: full crossover/delay/EQ, freely tunable, factory speakers kept | Real hardware again (SBC + amp), vehicle-side wiring, no vendor tuning |
| **C. Hidden amp parameters via micom** | The only *software* path that reaches inside the amp: `AskAMPSupportInfo`, `AskSoundSetupInfo`, `SetAudioSetup`, `SetAudioSpeakerCtrl` (docs/15:543–554) | Unproven; may expose nothing beyond what the Sound settings UI already sends. Cheapest first probe |

Route A is the "yes, in software" answer; route B is the "and here is what it
takes to match the package"; route C is the only way to change the amp's own
behaviour without opening the trunk.

## 6. Probe plan (in this order, read-only first)

1. **Audio map on the car.** `cat /proc/asound/cards; cat /proc/asound/pcm;
   ls -l /proc/asound/devices; ls /dev/snd`. Answer: how many playback PCMs, how
   many channels each, is there an S/PDIF or HDMI playback node, is capture
   really mic-only (docs/28 says it was).
2. **Who owns the device.** `lsof /dev/snd/*` / `fuser -v` while music plays;
   identify the vendor process and the PCM *name* it opens (`hw:0,0` vs a named
   ALSA PCM). Only a name we can re-define in `/etc/asound.conf` makes route A
   possible without touching binaries.
3. **Channel count of the amp feed.** `aplay -D hw:<n>,0 --dump-hw-params` on
   the node the vendor uses; if the amp feed is 2-channel, §3's inference holds
   and route A is capped at a stereo pre-EQ.
4. **Amp parameter sweep (route C).** `dbus-monitor --system` filtered to
   `com.lge.car.micom`, then walk the factory Sound settings page and every
   fader/position/centre/advanced item while logging `SetAudioSetup` payloads.
   Replay the same calls with `dbus-send` to see which parameters the UI never
   reaches. Keep raw traces out of the repo (docs/13 policy).
5. **Only then** decide between route A (head-unit insert) and route B (external
   DSP), and tune with a measurement mic (UMIK + REW), cut-first.

## 7. Risks

- A DSP insert that dies mid-drive takes chimes and phone audio with it; it must
  fail **open** (pass-through) and be startable/stoppable from a package, not
  from a shell.
- Boosting below 60 Hz spends amp headroom the Bose limiter will simply take
  back; a boost-heavy tune can sound worse than stock at high volume.
- `SetAudioSetup`/`SetAudioSpeakerCtrl` are amp configuration writes. Wrong
  bytes are at best a mute amp and at worst a speaker-protection mismatch — do
  them parked, one parameter at a time, with the previous payload recorded.

## 8. Open questions

- Is the head-unit → amp link 2-channel or 6-channel? (§6 step 1/3)
- Does the Bose amp answer any richer parameter set than the UI exposes? (§6 step 4)
- Is there a mute/amp-on line the micom toggles that a userspace DSP would have
  to mirror to avoid pops?
