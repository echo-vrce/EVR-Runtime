# features/wording: the PC menu wording filter on Quest

## Default (since 2026-12-21, game/switches.h)
At **stage B by default**: `evr-look-wording` puts it back to stage A (look only). stage B by default. `evr-off-wording` keeps its meaning: the feature is off entirely (no hook). `evr-on-wording` is still accepted and changes nothing. Off beats on when both files exist. The decision is made in ONE place, `runtime/quest/game/switches.h` (tested by `tests/switches_test.cpp`); where older text below says stage B needs `evr-on-wording`, read it as this default.


A port of `runtime/src/menu/wording_pc.cpp`'s text filter onto libr15's own UI text function,
`CCanvasUICS::SetText(SCompactPoolHandle, CSymbol64 item, const char* text)` at libr15+0x0139111c (x3 = the text).
The table is the PC one, `runtime/src/menu/wording.h`, used unchanged.

| File | What |
|---|---|
| `wording_logic.h` | `TextToPass(text, stageB, &ours)`: what SetText is handed (tested) |
| `wording_quest.h/.cpp` | `evr::quest::wording::Install(libr15, bias, root)`: dlsym + vaddr check, the hook, the stages |
| `tests/test_wording_quest.cpp`, `tests/run_container.sh` | gtest; the container script (below) |

Stages: A (default) observes every call and logs `wording: match "<stock>" (stage A: stays; stage B would show
"<ours>")` for a text the table would replace (first 20), plus `wording: SetText #n item=.. len=..` for the first 10
calls and every 5000th (other texts are never logged, only their length). B (file `evr-on-wording` in the EVR
folder) hands SetText our text and logs `wording: "<old>" -> "<new>"`. `evr-off-wording` turns it off;
`evr-nohook-SetText` skips the hook. Display-only: nothing the game sends changes.

Not ported: the PC half that rewrites stock strings inside the script libraries for texts that skip the setter
(on PC "Arena Ties" is such a text). On Quest those libraries are `lib<16 hex>.so`; a port needs a load watcher.

## Measured (lane B6, 2026-12-20T00:04Z-00:06Z, Quest 3, nobody wearing it)
- Container (arm64, gcc 14.4, image below): `wording_quest.cpp` 0 warnings; a probe calling `Install` links with
  `--no-undefined`; the PC test `runtime/tests/menu/test_wording.cpp` UNCHANGED 7/7; `test_wording_quest` 3/3;
  positive control (stage B never replaces) fails `WordingQuest.OnPassesOurText`.
- Game, stage A: `wording: hook SetText ok at libr15+0x139111c (near); 3 table entries; stage B off (no
  evr-on-wording)`; no match line in 60 s. Stage B (with `evr-on-wording`): `... stage B ON (evr-on-wording)`, game
  ran 50 s with no crash, no match line. The unworn main menu shows none of the table's three texts through SetText,
  so no replacement was seen in the game; the mechanism is proven by the unit tests only. No entry was invented.

Re-run the tests (from the repo root, any arm64 Docker host):

    docker run --rm --platform linux/arm64 -v "$PWD":/src:ro -v evrq-wording:/b \
      gcc@sha256:88d9a01a358648badc61610626de8e576d67aaa619f013159442fdb304cac595 \
      bash /src/runtime/quest/features/wording/tests/run_container.sh

Integrated in `runtime/quest/CMakeLists.txt` (`add_subdirectory(features/wording)`, link `evr_quest_wording`) and
`game/game.cpp` (`evr::quest::wording::Install(h, m.bias, root);` after the game's own hooks).
