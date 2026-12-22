# runtime/quest/features/cosmetics: the cosmetics feature on Quest

## Default (since 2026-12-21, game/switches.h)
At **stage B by default**: `evr-look-cosmetics` puts it back to stage A (look only). stage B by default (still only where every pin it acts through is name + signature). `evr-off-cosmetics` keeps its meaning: the feature is off entirely. `evr-on-cosmetics` is still accepted and changes nothing. Off beats on when both files exist. The decision is made in ONE place, `runtime/quest/game/switches.h` (tested by `tests/switches_test.cpp`); where older text below says stage B needs `evr-on-cosmetics`, read it as this default.


A port of the PC feature `runtime/src/cosmetics/cosmetics_pc.cpp` (Story rarity in the item frames, the booth's
rarity label and source line) onto libr15's own functions, written the way `game/game.cpp` writes its hooks. Lane P1,
stage 3, 2026-12-20 (UTC). Proven OFF the headset only: nothing here has run inside the game yet.

| File | What |
|---|---|
| `cosmetics_logic.h` | Platform-free: the Story constants (same values as `cosmetics_items.h`, a test checks), the layouts, and the PC decisions (`FieldAt`, `BoothField`, `Frame`, `ElementRgb`, label, source line, selected-frame rarity, tint bookkeeping) over a `Reader`, so they run in a test. |
| `cosmetics_pins.h` | The pins, in `game/pins.h`'s `Pin` format (it includes `game/pins.h` and reuses the struct), each with a confidence, a hook flag and an x8-result flag; plus the item card script's two candidates. |
| `cosmetics_quest.h/.cpp` | `evr::quest::cosmetics::Install(void* libr15, uint64_t bias, const std::string& root)` and `SetSourceLines(...)` (the PC API). Stage A observers, stage B behaviour, the card-script worker. |
| `CMakeLists.txt` | `evr_quest_cosmetics` (static). Works under `add_subdirectory` and standalone (then builds `evr_quest_core` itself). |
| `tests/test_cosmetics_quest.cpp`, `tests/run_container.sh` | gtest over a fake memory; the container script (static library, PC test unchanged, this test, a planted bug). |

## Switches (files in the loader's folder `<root>` = `/sdcard/Android/media/com.readyatdawn.afk/files/EVR`)
- Stage A, default ON: pass-through observers on every hooked pin, first 10 calls each with their argument registers,
  then one line every 5000th call. `evr-off-cosmetics` turns the whole feature off (nothing hooked).
- Stage B, default OFF: the PC behaviour. Only when `evr-on-cosmetics` exists AND every pin it acts through resolved
  and hooked with confidence "name + signature". Pins below that are observer-only and logged as such.
- `evr-nohook-<label>` skips one hook (labels in the table), as in `game.cpp`.
- Nothing here talks to a server; the feature changes only what the menus draw (display-only, RULES-STAGE3 12).

## Every game function the PC feature touches, and its Quest answer

Quest vaddrs and sizes: MEASURED from libr15.so (md5 2b58d424...) `.dynsym` with `port-scratch/P1/sym.py`.
Registers: READ from each entry's disassembly (`objdump`, `P1/dis.py`, which also names every PLT call; output
`P1/dis1.out`). PC addresses and uses: READ from `runtime/src/cosmetics/cosmetics_pc.cpp:3-13,92-95,306-313`.

| PC function (VA) | What the PC code does with it | Quest symbol @ vaddr (size) | Argument registers (Quest) | Confidence |
|---|---|---|---|---|
| CR15ItemRarityFrameBehavior::SetItemRarity 0x140C46650 | hooked: Story -> Common sprite (+0x08) tinted #FC0087 | `CR15ItemRarityFrameBehavior::SetItemRarity(CSymbol64)` @ 0x020f2aa8 (648) | x0 this, x1 rarity (`str x1,[x20,#0x60]!` = PC's self+0x60); this+0x48 canvas, +0x50 element (id at +0x60), +0x58 sprites, Common at +0x08 (READ) | name + signature |
| CR15SelectedFrameBehavior::SetRarity 0x140C46850 | hooked: rarity of the item a2 resolves to; Story -> Common (+0x28) tinted | `CR15SelectedFrameBehavior::SetRarity(CSymbol64)` @ 0x020f6e3c (508) | x0 this, x1 item symbol -> `bl FindItem`; vtable +0x1d0 (PC +0x1c8) valid; same 0xd0/0xc0/0x100 walk, field 0x70; Common at +0x28 (READ) | name + signature |
| rarity label 0x140F50D40 | hooked: writes "Story" | `CR15NetRewardItemCS::RarityStr(SCompactPoolHandle) const` @ 0x02333f44 (448) | x0 this, w1 item (`and x10,x1,#0xffff`), **x8 = 64-byte result** (`mov x19,x8`); same booth walk, field 0x70 (READ) | name + signature |
| AssignmentStr 0x140F1B7E0 | hooked: CDN source line, else Story line | `CR15NetRewardItemCS::AssignmentStr(SCompactPoolHandle) const` @ 0x02334104 (592) | x0 this, w1 item, **x8 = result** (`mov x0,x8; mov w2,#0x40; bl CMemory::Fill`) (READ) | name + signature |
| CUICanvasInstance::SetColor 0x140727020 | called: tint / restore | `CUICanvasInstance::SetColor(SUIPrimitiveID, const C3Vector&)` @ 0x01a66018 (340) | x0 canvas, w1 id, x2 float[3]; elements +0x90 stride 0xe0, count +0xc0, rgb at +0x78 (READ) | name + signature |
| element visible 0x14071C820 | called: show the frame | `CUICanvasInstance::Enable(SUIPrimitiveID, unsigned)` @ 0x01a66b2c (232) | called by SetItemRarity as (canvas, id, 1) where PC calls visible(canvas, id, 1) (READ) | name + signature |
| element sprite 0x140727CE0 | called: set the Common sprite | `CUICanvasInstance::SetSpriteUV(SUIPrimitiveID, CSymbol64)` @ 0x01a66850 (348) | called by SetItemRarity as (canvas, id, sprite) (READ) | name + signature |
| resolve item 0x140CE0BD0 | called: ItemRef{obj, index} | `CR15NetRewardItemCS::FindItem(CSymbol64)` @ 0x021312b4 (276) | x0 item -> x0 obj, x1 index (SetRarity's own use) (READ) | name + signature |
| (none on PC: id is a plain u32) | Quest builds the element id | `SUIPrimitiveID::SUIPrimitiveID(unsigned)` @ 0x028a6ee4 (8), `operator unsigned()` @ 0x028a6f24 (8) | called, never hooked (8 bytes) | name + signature |
| card rarity getter, script +0x1f940 | hooked: notes the rarity per thread | `libf762837db44bc4ea.so` (= `ui_cst_inf_item_panel`, md5 2546979c...) `R15NETREWARDITEMEXPRESSION::Get(void*, long long, int, void*)` @ 0x3dae4 (116) | x0 node, x1 output symbol, w2 kind, x3 out* (READ); a node-graph getter, not PC's shape | candidate: settled by `card RewardItemGet ... output=` lines whose output symbol is the rarity output |
| card colour send, script +0x32a0 | hooked: grey 0.855 text -> pink | same script, `SETCOLORUINODE::Execute(EXECUTION_THREAD&)` @ 0x43be4 (452) | x0 node, x1 thread (by the mangled name) | candidate: settled by `card SetColorNode #1` appearing when an item panel opens |
| card default node +0x10ec0 | prologue check only | NOT FOUND: no 0.855 literal in the Quest script (searched every aligned word for 0x3f5ad000-0x3f5ae000: 0 hits, MEASURED) | - | not found |

Release chassis records (PC: `RegisterResourceTransform` on the item list, `AppendChassis`): no game function; NOT
ported (no Quest resource transform yet). The pure part (`ChassisItems`, `AppendCosmeticItems`) is platform-free and
its PC test passes on arm64 (below).

## The x8 result (read before touching RarityStr / AssignmentStr)
On PC the label functions take `char out[64]` as an argument. On Quest they return a 64-byte fixed string by value,
so AAPCS64 passes the buffer in x8 (READ: both entries copy x8 at once). game.cpp's generic detour (x0-x7 in, x0/x1
out) would lose x8. Here the detour and the original are both typed `Text64 (*)(uint64_t, uint64_t)`, so the compiler
receives x8 and passes a result address in x8 to the trampoline (INFERRED from AAPCS64; not yet measured in the game:
headset check 3 below settles it).

## What compiles, and where (all MEASURED 2026-12-20T04:52Z)
- arm64 Linux container (`gcc@sha256:88d9a01a...`, gcc 14.4.0): `cosmetics_quest.cpp` with `-Wall -Wextra`, 0
  warnings; `libevr_quest_cosmetics.a` 52,004 bytes; a probe `.so` calling `Install` links with `--no-undefined`.
- Build machine, `evrq-ndk` (NDK r27c, clang 18.0.3), this folder as a standalone CMake project with the Android
  toolchain (arm64-v8a, android-29): 8/8 ninja steps, `libevr_quest_cosmetics.a` 653,266 bytes (md5 6bc51351...),
  `Install` and `SetSourceLines` defined (`llvm-nm`), probe `.so` links with `--no-undefined`
  (lane scripts `P1/ndk.sh`, `P1/ndk_remote.sh`, output `P1/ndk.out`).
- Tests in the container (`tests/run_container.sh`, output `P1/ctest.out`): `runtime/tests/cosmetics/test_cosmetics_items.cpp`
  UNCHANGED 4/4 passed; `test_cosmetics_quest` 9/9 passed; planted bug (mid-table stride 0x60 -> 0x58 in a copy of
  `cosmetics_logic.h`) made 4 tests fail (BoothField, SelectedRarity, SourceLines, StoryLabel), exit 1.

Re-run (from the repo root, Apple-silicon Mac or any arm64 Docker host):

    docker run --rm --platform linux/arm64 -v "$PWD":/src:ro -v evrq-cos-b:/b \
      gcc@sha256:88d9a01a358648badc61610626de8e576d67aaa619f013159442fdb304cac595 \
      bash /src/runtime/quest/features/cosmetics/tests/run_container.sh

## What the integrator adds (exact lines)
`runtime/quest/CMakeLists.txt`, after the `add_library(evr-runtime SHARED ...)` block:

    add_subdirectory(features/cosmetics)
    target_link_libraries(evr-runtime PRIVATE evr_quest_cosmetics)

`runtime/quest/game/game.cpp`: with the includes

    #include "features/cosmetics/cosmetics_quest.h"

and as the last statement of `Work()` (after `log::Log("hooks %d/%d installed", ...)`; `h`, `m` and `root` are
already in scope there, and the identity check has passed):

    evr::quest::cosmetics::Install(h, m.bias, root);

## Headset check list (stage A only; open the customization menu / the booth so item frames show)
Filter: our tag only (`EVR`). Expected at start: `[EVR] cosmetics: symbols 10/10`, eight `hook <label> ok at
libr15+0x...`, `[EVR] cosmetics: stage A hooks 8/8 installed`, `stage B off (no evr-on-cosmetics)`.
1. `[EVR] cosmetics: SetItemRarity #n this=0x.. rarity=0x...` with rarity among the symbols RarityStr knows (READ
   from libr15 by `P1/rar.py`: Common 0x41d2c432172e0810 / 0x2fd38a995f615b9e, Fine 0xc8c33e483c7a10b5, Superb
   0x41d2d4280a26151c, Epic 0xc8c33e483f6317b3, Legendary 0x3a5ec345159d921d, Mythic 0x41d2ca240e2b0e1d; Story
   0xe32dc7c9cd8056a9 adds ` (story)`). Confirms the pin and x1 = rarity; any other value refutes the x1 reading.
2. Each SetItemRarity followed by `Enable ... on=1` and `SetSpriteUV ... sprite=0x..` on the same canvas: confirms
   the two helpers' roles (PC visible/sprite). SetColor lines show rgb in 0..1 (confirms x2 = float[3]).
3. `[EVR] cosmetics: RarityStr #n this=.. item=N -> "Legendary" record-rarity=0x3a5e...`: a readable label and a
   record rarity equal to the label's symbol confirm the x8 result handling AND the booth walk (0xd0/0x100/0xc0,
   stride 0x60, 664-byte records, field 0x70). A crash right after the first RarityStr line refutes the x8 handling:
   create the files `evr-nohook-RarityStr` and `evr-nohook-AssignmentStr` in `<root>` and report. A Story item reads "Unsupported" today.
4. `AssignmentStr ... symbol=0x.. -> "<line>"`: symbol = the item's internal-name hash (name it offline with
   echo-symbols); confirms field 0 = symbol. `SetSelectedRarity item=X` then `FindItem item=X -> obj=.. index=..`
   (same X) confirms the resolve.
5. `cosmetics: card hooks 2/2` once the item panel script loads; `card SetColorNode #1` when a panel opens and
   `card RewardItemGet ... output=` lines settle the two candidates (or refute them if no line ever appears).

## In the game (lane B6, 2026-12-20T00:04Z and 00:05Z, two unworn launches of 60 s and 50 s, stage B off)
Integrated with the lines above (plus `game/pins.h` no longer hooks SetItemRarity, SetRarity and SetColor itself:
two hooks on one entry would refuse). MEASURED, both launches: `cosmetics: symbols 10/10`, eight `hook <label> ok
at libr15+0x... (near)`, `cosmetics: stage A hooks 8/8 installed`, `stage B off (no evr-on-cosmetics)`; no crash.
Against the check list, with nobody in the headset (the main menu only, no item frames):
1-4. NOT SEEN: SetItemRarity, SetSelectedRarity, RarityStr, AssignmentStr 0 calls, so the x8 handling is still
   untested in the game (no crash, but also no call). Seen: `Enable` (10, `on=0`), `SetColor` (3, `rgb=1.000,1.000,
   1.000`: x2 = float[3] fits), `SetSpriteUV` (2, the SetColor canvas and id right after), `FindItem` (first
   `item=0x81869f816d19265b -> obj=0x72684597c8 index=387`: a resolve outside SetSelectedRarity).
5. NOT SEEN: no `card hooks` line within the launch (the card script did not load in 60 s unworn).

## References
No fact here comes from a reference project: every Quest fact is READ from libr15.so / libf762837db44bc4ea.so with
lane P1's scripts; the card script's asset name `ui_cst_inf_item_panel` is from echo-symbols
(`subsets/echo_vr-quest.json`, hash 0xf762837db44bc4ea, tier "inferred").

## Remainder (not done here)
- Stage B is written and compiled but never run: it waits for the headset lane's stage A lines to agree with the table.
- Card text colour: ported 2026-12-21 behind `evr-on-scriptpatches`. The rarity getter is `expression_2eeb386c_condition` (+0x408b0), the
  grey default `execute_node_5b70d02f` (its 0.855 is a `mov`/`movk`, so the word search above missed it). Not seen in the game yet.
- Release chassis records: needs a Quest resource transform (item-list rewrite) first.
- Element types holding rgb at +0x78: types 1-3 kept from PC (INFERRED); Quest's SetColor has a 7-way switch that
  was not decoded case by case (only the +0x78/+0x7c/+0x80 store case was READ).
