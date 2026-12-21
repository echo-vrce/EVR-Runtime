# features/createjoin: CREATE GAME / JOIN VIA CODE menu cards on Quest (lane U1, 2026-12-20)

## Default (since 2026-12-21, game/switches.h)
At **stage B by default**: `evr-look-createjoin` puts it back to stage A (look only). the edited tables are served by default (the CREATE / JOIN cards). `evr-off-createjoin` keeps its meaning: nothing registered. `evr-on-createjoin` is still accepted and changes nothing. Off beats on when both files exist. The decision is made in ONE place, `runtime/quest/game/switches.h` (tested by `tests/switches_test.cpp`); where older text below says stage B needs `evr-on-createjoin`, read it as this default.


Port of `runtime/src/menu/create_join_pc.cpp` (84 lines; `menu_page.h`, `menu_slots.h` used UNCHANGED). Labels:
MEASURED / READ / INFERRED / NOT FOUND. Lane outputs: `port-scratch/U1/`. The Quest level
finding (same layout, name `mnu_master_lowspec` not `mnu_master`, where the bytes came from) is in
`../updates/README.md`, section "THE MAIN FINDING"; it holds here too.

| File | What |
|---|---|
| `createjoin_pins.h` | no libr15 pin; the Quest level name and the three card actor ids |
| `createjoin_quest.h/.cpp` | `evr::quest::createjoin::Install(root)`: the PC's two transforms, stage A dry run |
| `CMakeLists.txt` | `evr_quest_createjoin` (static), integrated or standalone |
| `tests/` | `test_createjoin_quest.cpp` (stand-in registry, the REAL Quest tables), `run_container.sh` |

Stage A (default): both transforms registered for `mnu_master_lowspec`; on each read they run the PC editor, log once
whether it accepts the table, serve nothing. Stage B (`evr-on-createjoin`): served. `evr-off-createjoin`: nothing.
Display-only. The registry calls transforms only at its level 2 (`evr-on-resources`, READ resources README:34).

## 1. What the PC feature touches, on Quest
| PC item (create_join_pc.cpp) | Quest answer (MEASURED on the pack's tables: `probe.out`, `consts.out`) |
|---|---|
| `RegisterResourceTransform(CR15UIPage2CR, mnu_master)` (`:78`) | the page resource exists as `mnu_master_lowspec`, 81,160 B, 58 pages; `Decode` accounts for every byte; PLAY's element is on pages **24, 26, 27**: the same three pages the PC comment names (`:6`); neither card is on any page; `AddCards` gives pages=3, 81,160 -> 85,384 B |
| `RegisterResourceTransform(CTransformCR, mnu_master)` (`:80`) | 299 entries of 176 B; PLAY (0.73, -0.275, 5.817), CREATE (-2.15, -0.275, 5.53), JOIN (+2.15, -0.275, 5.53): one transform each, `SwapPoses` ok |
| card actors PLAY a3d3ef31..., CREATE ff5375e5..., JOIN 097b7853... (`:26-28`) | each: one transform, one pointer mesh (1.31 x 1.85), 4 hits in actor data |
| sprite values `tile_create`, `tile_join` (`:56-57`) | NOT FOUND in the 4 tables (the stock page uses tile_play, tile_tutorial, tile_lobby ... 10 values); whether the Quest sprite sheet has them was not searched: the cards may draw without a picture |
| home page script ui_mnu_main_page_home 991bbec0... binding create_card / join_card (`:3`) | the script's manifest row exists (MEASURED); its create_card/join_card bindings NOT checked (scripts not read): settles on the headset |
| texts "CREATE GAME", "JOIN VIA CODE", tips | written into the page rows (64-byte fields), as on PC |
Requests: none. Pins: none. The stock left-to-right order reads JOIN, PLAY, TUTORIALS, CREATE on PC (READ `:7`); on
Quest JOIN has the largest x and CREATE the smallest: the same order if the player faces +z (INFERRED).

## 2. Proven off the headset (MEASURED, `ctest.out`, `ndk.out`)
Container (gcc 14.4.0 arm64): `createjoin_quest.cpp` 0 warnings; probe .so links `--no-undefined` against the real
registry; `test_createjoin_quest` **5/5** (off; stage A dry run on the real tables; stage B adds both cards to exactly
pages 24/26/27, size +4,224; stage B swaps PLAY/JOIN poses and leaves CREATE; an edited page is refused the second time).
The PC has no platform-free test for create/join (`runtime/tests/menu/` holds only test_wording.cpp: NOT FOUND).
**Planted bug** (the page transform registered for the PC name mnu_master): the run fails (3 tests). NDK r27c
standalone: exit 0, **0 warnings**, `libevr_quest_createjoin.a` 776,246 B (md5 10512a0d...). Re-run: as in
`../updates/README.md` section 2, then `bash /src/runtime/quest/features/createjoin/tests/run_container.sh` in the same
container (it reuses that script's googletest).

## 3. Integrator lines
`runtime/quest/CMakeLists.txt` after resources: `add_subdirectory(features/createjoin)` and
`target_link_libraries(evr-runtime PRIVATE evr_quest_createjoin)`. `game/game.cpp`: `#include
"features/createjoin/createjoin_quest.h"`; in `Work()` after `evr::quest::resources::Install(...)`:
`evr::quest::createjoin::Install(root);`.

## 4. Headset check list
1. No file: `[EVR] createjoin: ready, stage A (dry run ...)`. 2. With `evr-on-resources`: `createjoin: cards accepted
pages=3 bytes 81160 -> 85384; stage A: not served` and `PLAY / JOIN VIA CODE swap accepted (bytes=52680)` (settles the
registry match in the game; another byte count = the game reads other bytes than the pack's). 3. Add
`evr-on-createjoin`: `cards added pages=3 ...`, `PLAY and JOIN VIA CODE swapped`; a person sees PLAY, JOIN VIA CODE,
TUTORIALS, CREATE GAME and clicks each new card (does the home script open create_page / join_page? does a tile show?).
Kill: `evr-off-createjoin`.

## 4b. 0.10.4 (lane U2, 2026-12-20)
Upstream 34a97cbb adds a second swap, TUTORIALS (0xd763e348e835f249) with CREATE GAME, so the menu reads PLAY, JOIN VIA
CODE, CREATE GAME, TUTORIALS; ported the same way (a refused second swap keeps the first). The TUTORIALS card has ONE
transform in the real Quest table (MEASURED, U2 `wiz.py`); the stage B test now checks both swaps on it. New lines:
stage A `createjoin: card places accepted (PLAY, JOIN VIA CODE, CREATE GAME, TUTORIALS) (bytes=52680); stage A: not
served`; stage B `createjoin: cards placed: PLAY, JOIN VIA CODE, CREATE GAME, TUTORIALS` (replace step 2/3's swap
lines above). A person checks the order on screen.

## 5. Not ported / waits
Nothing of the PC file is left out. What waits is evidence: the sprite tiles and the script bindings (step 3 above).
