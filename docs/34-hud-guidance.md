# 34 — HUD / cluster guidance: what the shared mod does, what we have

Status: **analysis only** (no code).  Source: the owner's `ioniq5-mods-share`
(`hudnav/`, `owner-menu/om_precond.sh`), reviewed 2026-12-03.  Nothing from that
share is copied here — this is a map of the mechanism and of the gap.

## 1. The mechanism

The head unit draws turn-by-turn guidance on the cluster/HUD by writing frames to
**micom** (`/dev/ttyS1`), not by putting anything on a CAN bus itself.  Two wire
forms matter:

| Form | Layout | Used for |
|---|---|---|
| CAN id + 8 data bytes | `AA 04 00 0B <id hi> <id lo> 08 <d0..d7> <xor>` | navigation frames (below) |
| Text / lane message | `AA 04 03 <len(body)> <id hi> <id lo> <len> <msg…> 00 <xor>` | the micom runs ISO-TP itself |

The navigation frame set the built-in nav writes (from a capture
`can-20261129-171124.txt`, 272 frames over ~132 s):

| Id | Meaning (as the shared generator names it) |
|---|---|
| `0x4CC` | maneuver (the turn arrow) |
| `0x63E` | turn distances |
| `0x640` | distance + approach bar |
| `0x641`, `0x642` | related display fields |
| `0x4E8` | destination distance / ETA |
| `0x6E7` (F0/F2/F4) | text messages: road name, prompts |
| `0x680`, `0x681` (F1) | lane information |

`0x0C7` (station event) and `0x4ED` (route metadata) are **deliberately excluded**
from the replay: at a route start the nav sends `0x0C7 = (2,3)`, which is exactly
the battery **preconditioning** request (docs/07, `om_precond.sh`).  A HUD replay must
never look like a route to a charger — that is a real cross-check on our own precond
implementation, which uses the same two ids on purpose.

## 2. The flicker problem

While CarPlay guidance is on the cluster, the factory navigation keeps writing its
own "no guidance" frames, which **erase** the CarPlay arrow (it blinks).  The shared
mod solves it with a loaded-library shim into `micommanager`: the factory frames are
dropped while the foreign guidance is active; a reboot restores stock behaviour.

## 3. What we have

- `packages/aa`: navigation **channel** extraction (turn-by-turn out of the AA
  protocol) plus a HUD queue (`aa_bridge_runtime_hud_pending/peek/consume`) — offline
  only.  It has no micom writer: the delivery path is the missing half.
- `packages/battery`: `0x4E8` + `0x4CC` are already written, but as the **WiCAN
  countdown display** (distance/flags), not as navigation.  That is also why the
  daemon backs off when the head unit streams its own `0x4E8` — we are borrowing a
  navigation id.
- No text/lane (`AA 04 03 …`) writer, no suppression shim, no guidance state machine.

## 4. What it takes to close the gap

1. **A micom HUD writer** (own module, not a copy of the capture): the two wire forms
   above, a small queue, and a "guidance active / ended / blank" state so the cluster
   is cleared when guidance stops (the same rule we just applied to the battery
   countdown).
2. **Field layout**: the shared generator only *relays bytes* from a capture, so the
   meaning of `0x4CC`/`0x640`/`0x63E` data bytes is not documented there.  Deriving it
   needs our own capture (`cand`'s raw path or `can_sniff`) of the built-in nav while
   it is guiding, plus a replay to compare.  Until then the ids and the transport are
   known, the encoding is not — treat any HUD writer as **unverified** on the car.
3. **Suppression**: either the same shim idea (filter the factory "no guidance"
   frames while ours are active) or the cheaper rule "re-send our frame after every
   factory blank frame".  The second needs no library injection and no micommanager
   restart; the first is more robust but touches a vendor process.
4. **AA side**: feed `aa_bridge_runtime`'s HUD queue into that writer, so the AA
   navigation channel finally has a delivery path.

## 5. Getting the layout: `micom_tap` (read-only)

`packages/battery/src/micom_tap.c` (shipped in the battery payload, dormant) opens
`/dev/ttyS1` **read only** — it can never write a byte, so it cannot disturb the
navigation, the cluster or the micom — decodes both wire forms, verifies the XOR and
logs one line per frame with the id, its provisional name (`maneuver`,
`turn-distances`, `distance-bar`, `dest-eta`, `text`, `lane-*`,
`station-event`, `route-metadata`) and the raw payload.

Run it on a drive where the **factory navigation guides**:

```
# stick root: drop a file named "hud_tap"  (HUD_TAP_SECS caps the run, default 120)
# after the run the stick carries hud_tap.txt
/ ```

`station-event`/`route-metadata` in that log are the preheat pair — the factory nav
sends `0x0C7 (2,3)` when it starts a route, which is exactly what our battery
preconditioning does on purpose (docs/07).  Comparing the two is a free check of that
code path.

`micom_tap` also works offline: `--input <dump>` replays a byte dump, and
`packages/battery/tests/test_micom_tap.py` pins both wire forms, the checksum
rejection, resync after garbage and the `--limit` stop.

## 6. Open questions (car)

- Does the unit's HUD accept the frames while the factory nav is idle, or does it
  need an active route state first?
- Which `0x4CC`/`0x640` bits encode arrow type vs. distance, and does `0x4E8` ETA
  collide with the battery countdown while a preheat session runs?
- Does the factory nav overwrite the HUD between our frames (flicker) when CarPlay
  guidance is active — and if so, is suppression mandatory or is re-send enough?
