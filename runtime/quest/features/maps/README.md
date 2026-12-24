# features/maps: the Christmas lobby

**On by default; off with `evr-off-maps`** (needs cdn, which brings the pack).

The pack's resources are in the merged manifest but asleep. When a server is joined it is asked, as on PC
(`runtime/src/maps/lobby_ask_rules.h`), whether it hosts the Christmas lobby. Only then `maps_quest.cpp` wakes the pack in the
game's mounted manifest (`manifest_mem`, `lobby_swap.h`) before the lobby loads. No answer, another season, `config.json`
`"maps": false`, two crashes, or anything unexpected: the normal lobby.

Tests: `tests/test_maps.cpp` (with `../combat/tests/run_host.sh`), `tests/test_lobby_seam.cpp` (arm64). Measured off the headset.
On a Quest 3 (2026-12-22) the first try half loaded: the choice was made 3 s after the lobby had begun to load, so the lobby itself was the
normal one and the rooms after it the Christmas ones. It is now made at the start of `CncaGameSpace::LoadLevel`; **not seen on a headset yet**.

## What was wrong with the lobby and is corrected in the pack

`runtime/tools/quest_packs/xmas_fix.py` makes the corrections, `xmas_check.py` (run by `verify.py`) finds each of them.

| Seen as | Cause | Now |
| --- | --- | --- |
| Pieces inside each other, flickering | The normal lobby's columns, train ring, ceiling, floor, lamps and poster frames were still drawn a few mm from their Christmas copies: 183 m2 within 5 mm. PC took them out of its map; the Quest one was never corrected | 14 m2, all on pieces PC draws too |
| Christmas posters on top of the CDN's | 25 Christmas boards stood on the poster spots and the 16 normal boards were hidden | the normal boards, as on PC |
| Pieces that vanish | A model's table says how far it is drawn, and Echo multiplies that by the size a piece is placed at. 36 m for every present, as EchoCombat's tool writes it, was 11 to 30 m for 219 pieces, each still 1.7 degrees wide | each model drawn until its smallest piece is half a degree wide: at most 3 more draws in the widest views (computed; in game: not seen yet) |
| A hole where the combat wall is, without the combat pack | The Christmas lobby was made over combat's opened wall: 208 m2 missing | closed; open only when combat is in use |

The runtime also leaves out two puffs of the train's smoke as the lobby loads (`lobby_smoke.h`): they were simulated and drawn
wherever the player was. The other 16 new effects and the train's eight beams of light stay. All particles together were 0.2 to
0.4 ms of the game thread's 11 to 15 ms (Quest 3, 2026-12-22), so this is no big gain by itself.

Visibility is not the cause on Quest: every piece's bit is set in every cell (on PC it was).

## What it costs over the normal lobby

About 193 MB more data to hold (textures 76, models 36, collision 28), and 4 to 5 times the triangles: 124,000 become 450,000
to 610,000 if everything around the player is drawn. The corrections add less than 1 %. EchoCombat measured its own build of this lobby on headsets: 455 MB
free at the lowest on a Quest 2, about 69 to 72 fps there at the spawn, 86 to 90 on a Quest 3S.

## The GPU hang

On PC a Radeon RX 6950 XT hangs on the first frame of PC's map, every time (0.10.10 turns the lobby off there). Its cause is
not known. The Quest pack has none of that data: other shaders (Vulkan), models and lists of its own. EchoCombat saw a hang
of another kind while this lobby loaded: once in at least 286 starts, on a Quest 3, cause unknown. What we do about both:

* the load is noted on disk before it starts; a game that dies in the first 20 s twice in a row gets the normal lobby from
  then on, until a new pack comes (`evr-maps-guard.json`). A lobby left before it had loaded does not count, nor does a player
  who closes the game while it still draws (`Watch`: Android's oom_score_adj says the game is no longer in front). A picture
  that had hung for 5 s before that does count. **Not seen on a headset yet**: log `the player left the game in the Christmas lobby`;
* less than 400 MB free before the load: the normal lobby. That limit is chosen, not measured;
* the log has the free memory before the load, when loaded, and after 20 s.

If the picture freezes: hold the Meta button, quit the game, start it again.

## Test on a headset

1. A server that hosts it: `echo-rust-server --season xmas` (everyone gets it) or `ask`, the default (only who asks). It has
   to be the build of its `xmas-season` branch; an older one does not answer and the normal lobby loads. Join a social lobby on it.
2. The headset's date between 1 December and 7 January, and `config.json` without `"maps": false`.
3. No switch files. First with `evr-off-combat`, later without it.
   A pack that is not on the CDN yet: serve its folder from the PC (`python -m http.server 18480`, `adb reverse tcp:18480
   tcp:18480`) and set `"cdn_manifest"` and `"cdn_url"` in `config.json` to it (`http://127.0.0.1:18480/..`); take both out
   afterwards. `runtime/tools/quest_packs/manifest_entries.py` makes the manifest's entries.
4. Start once and wait until the pack is downloaded, then start again: the pack is only used from the next start.
5. In the log: `maps on`, then `maps: lobby: Christmas (the server hosts it, .. ms)`, `.. MB free before the Christmas lobby`,
   `the Christmas lobby is loaded, .. MB free`, `the Christmas lobby ran 20 s`. `stock (..)` says why it is not.
6. Look at: the three wooden columns around the train (no grey patches), the ceiling over the middle, the floor of the punch
   room; the ring, centre, door and wall posters (the CDN's pictures, inside their frames); the red bars of lamps and the
   garlands from the other side of the lobby (they stay); the combat wall (closed without combat, open with it).
7. fps and free memory at the spawn, in the middle and in the punch room, against the normal lobby.
