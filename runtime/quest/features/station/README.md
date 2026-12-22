# features/station: the equipment station's blank boxes (lane ST1, stages A and B)

**Not needed with the CDN's EchoCombat pack:** its station script has PC's layout (`runtime/tools/quest_packs/combat_libs.py`), and
the pins below do not match it, so this stands down. It is for the older evr-quest APK.

## What the owner saw
2026-12-21T03:37Z, worn, the fixed game app (evr-quest-2.apk, Ducky's VeilNet module on), our Rust server v0.7.8:
"there are blank boxes at the end of each list".

## Why (sources; labels as in the lane's return)
- The station script on Quest is Ducky's lift of EchoCombat 2.0.6's patched station script, `libe0fdfda9a944e8ff.so`.
  It lays out every grid cell (`max_icons`) and moves a cell off the canvas when its index is >= n, where
  n = `pg[0xED4 + type]` (type 0..2; 0 = not published) and `pg` is its cached page pointer (lib + 0x36788), filled once
  by `dlsym(RTLD_DEFAULT, "re33_ec_page")` = Ducky's page (READ ducky/libsrc/e0fdfda9a944e8ff/e0fdfda9a944e8ff.cpp:1703-1727;
  MEASURED in the shipped lib: objdump 0xfde0..0xfe28, 0x1021c..0x10238).
- MEASURED (objdump of the whole .text, 33,623 instructions): the lib touches the cached pointer at three places only
  (0xfdf0 read in execute_node_34396d3; 0x10238 / 0xfe2c the dlsym result and its `tried` flag), and reads ONE thing
  through it: one byte at pg + type + 0xED4, type <= 2. It never reads the layout bytes (+0xEF8..+0xEFD).
- Ducky's afk_ec (inside libvrapi.so) writes n = list count + 1 every 250 ms (READ ducky/runtime/native/afkxr/afk_ec.cpp:1696-1697,
  :2029-2033): items plus the "next slot" lock cell, whose picture the pack blanks (EchoCombat gear_icons.py:441-444; Ducky's
  W-5 recipe the same, READ ducky/tools/re26/EC_CLIENT_BOTS_HUD.md:40): one EMPTY BOX after the last item of each column.
- PC since 2026-12-20 writes n = count (items only) (READ runtime/src/combat/veilnet.cpp:2002-2016).

## Switches (game/switches.h row `station`, default OFF; `evr-disable` stops the whole runtime first)
| files in the EVR folder | what runs |
|---|---|
| none | one line `station off (...)`, nothing else |
| `evr-observe-station` | stage A: find the lib, check the pins once, log what the station reads (one line per change, at most 48) |
| `evr-on-station` | stage B (implies the look): see below |
| `evr-on-station` + `evr-off-station` | off (or stage A if `evr-observe-station` is there too) |

## Stage B
Once the lib is loaded and BOTH pins match in memory (execute_node_34396d3's first 16 bytes and the 72-byte cells
window at lib+0xfde0), the station's cached page pointer gets ONE guarded 8-byte release store (aligned, inside a
writable mapping by /proc/self/maps, read back) of the address of OUR page. Our page mirrors Ducky's page byte for
byte (all 4096 bytes, so every offset the lib could read follows his values) except the three cells, which hold his
n - 1, never below 0 (his 0 stays 0). The mirror is refreshed on every frame pass (he rewrites every 250 ms; his
redraw follows >= 400 ms after a change). If the lib's own first dlsym lands after our store (pointer = his page),
it is pointed back once more; any other value: stand down without writing. Pins are re-checked once a second; a
mismatch restores the original pointer (if it still holds ours) and stands down for good. Fail closed, said once
each: his page unresolved or unreadable, his n outside 0..32, the pointer not writable. No code patch, no hook into
Ducky's module, nothing sent. A restart is the undo.
Lines: `station armed: page pointer 0x.. -> 0x.. (ours); n his 9/8/8, ours 8/7/7`; `station n #k: his ..., ours ...`
(one per change, at most 16); `station stands down (<why>): page pointer restored to 0x..` (once).

## Stage B's redraw and the lib moving (lane ST2, after the owner's lobby round of 2026-12-21T06:59Z)
- Why: the station places its cells only when it lays out: at load (the level's autorun) and on the session event
  `delegate_onlobbysettingsreceived`, which Ducky's afk_ec raises once, >= 400 ms after it changed a station row or one
  of his cells, and only then (READ ducky/runtime/native/afkxr/afk_ec.cpp:1664-1698, :1756-1760; the listener list
  ducky/tools/re9/stationf.py:166). Our store lands up to a second after the lib loads (once-a-second lookup), so
  the layout made when the lobby loaded used his n, and nothing in the lobby changes his values afterwards: the box
  stays until some later list change (INFERRED; not seen on the headset).
- So after every (re)arm, on the next pass: ONE of his cells (the first column above 0) is nudged to n - 1 by a
  guarded one-byte compare-and-swap (written only if it still holds his value, only into a writable mapping). His
  next 250 ms pass sees a cell that is not count + 1, writes it back and raises the redraw himself; that redraw reads
  our page. While the nudge is pending our mirror keeps using his real n (no flicker). Not rewritten within 3 s, or
  a stand-down, or the lib moving: we put his byte back (if it still holds ours). At most 8 nudges a session.
- The lib is looked up again once a second (and when its pointer becomes unreadable): unloaded -> disarm without
  touching the old copy and look for the next one; loaded elsewhere -> pins checked again on the new copy before
  any write; a fresh copy at the same address (its pointer null again) -> pointed back, one more nudge. At most 8
  such lines a session. Before this, an unloaded lib made the next pin re-check fail and stopped stage B for good.
- Lines: `station redraw poke #k: his cell c 9 -> 8 until his next pass ...`; `station redraw asked: Ducky's afk_ec
  rewrote his cell c after N ms ...`; `station redraw poke ended (<why>): his cell c put back to 9`; `station lib
  unloaded / loaded again elsewhere: 0x.. -> 0x..`.

## Tests
`bash runtime/quest/features/station/tests/run_container.sh` in an arm64 container with --network none: core 11,
stand-in 28 (stage A and B against a fake lib image and a fake page through the real guard), twelve planted bugs
(floor, mirror bytes, pin re-check, sane range, follow within one pass; ST2: freeze, timeout, stand-down put-back,
poke cap, fresh copy, pins again on a new copy, stale base on unload), each failing exactly its own test, and the
static library with -Werror.

## Integrator lines (already in this clone)
- game/switches.h: `{"station", false, "evr-on-station", nullptr, nullptr},`
- game/game.cpp: `#include "features/station/station_quest.h"`; in the R15GameUpdate pass (x1 == 0), after veilnet:
  `evr::quest::station::OnFrame();`; after `veilnet::Install`: `evr::quest::station::Install(root);`
- CMakeLists.txt: `target_sources(evr-runtime PRIVATE features/station/station_core.cpp features/station/station_quest.cpp)`

## Worn round (headset lane)
Set `evr-on-station` in the EVR folder (no `evr-off-station`), launch, lobby, open an equipment station, then a
private Combat match and its station. Lines wanted: `station installed stage=B`, `station lib found`,
`station pins 2/2 ok`, `station armed: ... n his 9/8/8, ours 8/7/7` (or his values; ours = his - 1),
`station redraw poke #1` then `station redraw asked` (Ducky's own line `ec: RULES LOADOUTS: equipment stations told
to redraw` follows), no `stands down`. The owner should see no blank box after the last item of any gear list; items still equip.
Undo: delete `evr-on-station` and relaunch.
