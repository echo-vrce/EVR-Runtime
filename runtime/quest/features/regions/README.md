# features/regions: CREATE GAME's SERVER REGION from Atlas and the GUILD row, on Quest (lanes U2, U3, 2026-12-20)

Port of `runtime/src/menu/regions_pc.cpp` + `regions.h` (EVR-Runtime 0.10.4, commit 34a97cbb). The table rules
`runtime/src/menu/region_labels.h` and the guild rules `guild_row.h` are used UNCHANGED. Labels: MEASURED / READ /
INFERRED / NOT FOUND. Lane files: `port-scratch/U2/`, `port-scratch/U3/`;
the static read behind the pins: `port-scratch/F4/guild-row-finds.md` (lane F4).

| File | What |
|---|---|
| `regions_pins.h` | the wizard table's asset id and registry key (`kTableType`), the GUILD row's 3 pins (Pin format of `game/pins.h`) |
| `regions_logic.h/.cpp` | AskAtlas reply reading (best ping first, one label per name, AUTO last), the request body, the table edit |
| `regions_quest.h/.cpp` | `Install(root)`, the worker, the resources transform, `CodeForLabel`; the row's accessors (`RowArmed`, `GuildsNow`) |
| `guild_row_quest.h`, `guild_row_logic.cpp` | the GUILD row: `FilterEnable`, `OnLookup`, `OnRowFrame`, `ChosenGuild`, `CodeForShownRegion` (no libr15 dependency) |
| `guild_row_hooks.cpp` | `InstallRow(libr15, bias, root)`: resolves the pins, hooks LocLookup, hands CanvasName / CanvasSetText to the row |
| `guild_hint.h/.cpp` | `FilterText(item, text)`: the row's hint line, called from wording's SetText detour (self-contained) |
| `tests/` | `test_regions.cpp`, `test_guild_row_quest.cpp`, `data/` (the REAL Quest table, 795 B, and the 2338-B option resource), `run_container.sh` |

## 1. The table key (settled by reading; lane U3)
The registry matches buffer 0 on the class symbol at res+0x28 (READ `features/resources/resources_core.cpp:180-181`,
`resources_pins.h:56`). What the game puts there: lanes B7 and B9 MEASURED textures requested as type
0xb3ebe9e0bf0eb81f, which echo-symbols names `CGTextureResource`, the bare class, not the manifest's `...Android`
form (READ `returns/B7.md:27`, `returns/B9.md:27`, `echo-symbols/subsets/hash_lookup.json`). Lane F4 MEASURED that
`CncaGame::LocalizedText` asks the resource manager for the language table with type 0x1f081c92d7eea2e1 =
`CLanguageTableResource`. So `kTableType = 0x1f081c92d7eea2e1` (no fallback registered: the reading agrees on one
value). U2's 0x321319f39ee54ff6 was the wizard's option definitions (first word 0); 0x073874ec44073724
(`CLanguageTableResourceAndroid`) is the manifest row of the real table (package `2b47aab238f60515_0`, 795 B, md5
de4d27f8...). MEASURED (tests): the real table is accepted (31 strings, 11 stock slots), a 3-label edit keeps it
valid at 795 B; the 2338-B resource is refused. The headset settles it with `wizard table accepted (bytes=795`.

## 2. What the PC feature touches, and the Quest answer
| PC item (regions_pc.cpp) | Quest | Confidence |
|---|---|---|
| heap scan + in-place write (`FindTable`, `Frame`) | replaced: a resources transform on (0x1f081c92d7eea2e1, 0xbc825c6476dc43b9) edits the table as the game LOADS it | registry key: READ + MEASURED (above) |
| `AskAtlas` / `AskGuilds` (`invite/regions`, `invite/guilds`) | ported (`ReadRegions`, `RegionsRequest`, guild list main first) | |
| `LocLookupHook` 0x1404FF900 (mgr, table, id) | HOOKED by regions: `CncaGame::LocalizedText` 0x017fac90, x1 table, x2 id -> x0 text; pass-through, then `OnLookup` | name + signature (F4) |
| `ElementVisibleHook` 0x14071C820 (canvas, id, on) | `CUICanvasInstance::Enable` 0x01a66b2c, x0 canvas, w1 id, w2 on. **Owned by features/cosmetics** (its `Enable` stage A hook): NOT hooked again; `FilterEnable` is a callback from cosmetics' `DEnable` (section 4) | shape-matched (F4) |
| `CanvasAsset` (canvas+0x08 -> res+0x38) | CALLED: `CUICanvasInstance::CanvasName` 0x01a65ae0 (loads [x0+8], [+0x70], [x8]) | candidate: equals kRowCanvas? headset |
| `CUICanvasInstance::SetText` 0x140727F10 (called) | CALLED: 0x01a65c5c, x0 canvas, w1 id, x2 text; copies the text; NOT wording's function (0x0139111c) | name + signature (F4) |
| `HintFilter` via `evr::OnUiTextSet` | `guild_hint.h FilterText`, one line in wording's existing `DSetText` (section 4); no second hook | |
| `CodeForShownRegion` | ported: the last region key LocLookup saw, the labels last served | |
| element 28 rewrite after a guild switch (`Frame`) | NOT ported: the table is served at load, so a switch shows on the next load of the wizard | |

Requests (all `POST <address>/v2/rpc/<id>?unwrap`, `Authorization: Bearer <token>`, through features/invite's `CallRpc`):
`invite/guilds` `{}` and `invite/regions` `{"experience":"social"}` (+ `"group_id"` = `ChosenGuild()` when a guild
other than "" is picked), each worker round (30 s after an answer, 5 s after none, at once after a pick). Address:
first line of `evr-invite-service`; token: `SetTokenSource` (social). Both absent by default.

## 3. Stages
- **Stage A (default):** the transform only looks (`regions: wizard table accepted (bytes=N, 11 stock slots); stage A: not
  served` or `NOT accepted`); LocLookup passes through and logs each new wizard key once (`regions: LocLookup wizard key
  0x... (region k | value v | row r)`); `FilterEnable` logs row ids 21/49/53/55/57/59 only (`regions: row Enable
  canvas=0x.. name=0x.. id=N on=N [(row element)]`, first 24) and changes nothing; nothing sent.
  The install line names every missing piece: `regions: stage A: nothing is sent and the GUILD row only looks; missing:
  switch evr-on-regions, address (evr-invite-service), token (features/social)`.
- **Stage B (armed = `evr-on-regions` + address + non-empty token):** the worker runs, the transform serves Atlas's
  labels; for a game type with no AI the row's elements are kept shown (`regions: wizard row: GUILD`), the next frame
  pass writes `GUILD` into 51 and the pick's shown name into 52 (`regions: GUILD row shows MAIN GUILD` / `guild i of
  n`: never a name), arrows step the pick, the hint becomes "Choose the guild that hosts the game". `ChosenGuild()` is
  the pick's id only when it is the GUILD row AND the guild list arrived; else "" (main guild).
- `evr-off-regions`: nothing (no transform, no hook). `evr-nohook-LocLookup`: no LocLookup hook (the row then still
  works from Enable, with no `CodeForShownRegion`). The registry calls transforms only at its level 2 (`evr-on-resources`).
- Privacy: logs carry pointers, hashes, indexes, counts. Never a guild's name or id, a token or an address.

## 4. Integrator lines (outside features/regions)
In lane U3's second commit (applied in the clone): `runtime/quest/CMakeLists.txt` line 91 becomes
`target_sources(evr-runtime PRIVATE features/regions/regions_logic.cpp features/regions/regions_quest.cpp features/regions/guild_hint.cpp features/regions/guild_row_logic.cpp features/regions/guild_row_hooks.cpp)`;
`game/game.cpp`: `#include "features/regions/guild_row_quest.h"`; right after `evr::quest::regions::Install(root);`:
`evr::quest::regions::InstallRow(h, m.bias, root);`; in `DR15GameUpdate`'s x1 == 0 block, after `invite::OnFrame`:
`evr::quest::regions::OnRowFrame();`; `features/wording/wording_quest.cpp`: `#include "features/regions/guild_hint.h"`
and in `DSetText`, right after the `updates::FilterText` line:
`if (const char* g = evr::quest::regions::FilterText(a2, text)) text = g;`; wording's test links `features/regions/guild_hint`.
**NOT applied (outside U3's permitted paths), for the coordinator:** `features/cosmetics/cosmetics_quest.cpp`,
`#include "features/regions/guild_row_quest.h"` and in `DEnable`, before the `return OrigOf...` line:
`a2 = evr::quest::regions::FilterEnable(a0, a1, a2);`. Until it is in, stage A has no `row Enable` lines and stage B
cannot keep the row shown (LocLookup, the hint filter and the transform work without it).

## 5. Headset check list (in order)
1. Unworn, no file: `regions: stage A: ... missing: switch evr-on-regions, address (evr-invite-service), token
   (features/social)`, `regions: GUILD row pins 3/3, hooks 1/1`, `regions: hook LocLookup ok`, `regions: LocLookup
   #1..3 table=0x..` (proves the hook runs; the game looks text up at boot, INFERRED from F4's caller list).
2. A person opens CREATE GAME, with `evr-on-resources`: `regions: wizard table accepted (bytes=795, 11 stock slots)`
   (proves the key); `LocLookup wizard key 0x... (region k)` (proves picks pass the hook; absent = only ElementText's
   inlined copy reads them, F4 1a); with the cosmetics line: `row Enable ... name=0xa88246756dd350af id=49/53/57`
   (proves CanvasName = kRowCanvas) and `on=0` for a type with no AI.
3. Only then, tek's decision: ONE launch with `evr-on-regions` + an address in `evr-invite-service` + a token (social):
   expect `GUILD row armed`, `wizard row: GUILD`, `GUILD row shows ...`, the hint changed. Kill: `evr-off-regions`.

## 6. Not ported / waits
The cosmetics line (section 4, for the coordinator). Element 28's rewrite after a guild switch (needs the live table).
The live rewrite of an already loaded table (a /proc/self/maps scan, not done on purpose). Every pin is static
(F4): CanvasName == kRowCanvas and LocLookup seeing the picks wait for item 2 above.
