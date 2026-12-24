# features/updates: the UPDATES card and panel on Quest (lane U1, 2026-12-20)

## Default (since 2026-12-21, game/switches.h)
At **stage B by default**: `evr-look-updates` puts it back to stage A (look only). stage B by default. `evr-off-updates` keeps its meaning: nothing at all, one line. `evr-on-updates` is still accepted and changes nothing. Off beats on when both files exist. The decision is made in ONE place, `runtime/quest/game/switches.h` (tested by `tests/switches_test.cpp`); where older text below says stage B needs `evr-on-updates`, read it as this default.


Port of `runtime/src/updates/updates_pc.cpp` (+ `updates_level.h`, `updates_panel.h`, used UNCHANGED) to libr15 md5
2b58d424. Labels: MEASURED (ran it: what), READ (`path:line`), INFERRED (from what), NOT FOUND (what was searched).
Lane outputs cited below are in `port-scratch/U1/`.

| File | What |
|---|---|
| `updates_pins.h` | no libr15 pin (the PC file has no game address either); the Quest level name and the loader's soname |
| `updates_status.h` | the loader's status JSON read without a JSON library (the Quest build has none; PC uses nlohmann) |
| `updates_quest.h/.cpp` | `evr::quest::updates::Install(root, loader=nullptr)`; callbacks `OnFrame`, `OnComponentEvent`, `FilterText` |
| `CMakeLists.txt` | `evr_quest_updates` (static); under `add_subdirectory` or standalone (then it builds resources + core itself) |
| `tests/` | `test_updates_quest.cpp` (stand-in registry + loader, the REAL Quest tables), `run_container.sh` |

Stages: A (default) observers + level edits as DRY RUNS (each logs whether the PC editor accepts the Quest table, serves
nothing). B (`evr-on-updates`): edits served, texts swapped as SetText writes them, the pop-up's buttons rewritten while
the panel is open, loader start/skip/relaunch, boot-ok. `evr-off-updates`: nothing.

## THE MAIN FINDING: the Quest level is the same layout under ANOTHER NAME
- The PC registers its edits for `mnu_master` = 0xAC360E41E4EDE056 (READ `updates_level.h:28`, checked MEASURED: our
  Symbol64 gives it). The Quest release pack (manifest 48037dc70b0ecab2) has **no resource of that name**; its 56
  menu-level rows are all named `mnu_master_lowspec` = 0xf927772b9e2aefb1 (MEASURED, `scan.py` -> `scan.out`). So the PC
  registration lines match nothing on Quest; this port registers for `mnu_master_lowspec` (`updates_pins.h`).
- The bytes of the four tables come from package `48037dc70b0ecab2_0`, which is NOT in the release folder (only `_1`);
  it is the headset's stock data, a copy at `game-server:~/evrq/base/stock/_data/5932408047/rad15/android/packages/`
  (MEASURED, `findpkg4.sh`). Extracted read-only by `scan2.py` (md5s in `remote_scan.out`): CR15PointerMeshCR 4,376 B
  (c2f69072...), CTransformCR 52,680 B (306e05dd...), CActorDataResource 24,448 B (34dc2a40...), CR15UIPage2CR 81,160 B.
- **Layout: identical to what the PC editors expect** (MEASURED, `probe.cpp` -> `probe.out`, the PC headers unchanged):
  pointer mesh flat, 80-byte entries x 54; transform flat, 176-byte entries x 299; actor data 207 headers, 74
  components, 200 actors (all four arrays agree); EditPointerMeshes, EditTransforms, EditActorData all return ok.
- The pack's row TYPE is `<class>Android` (CTransformCRAndroid 0xdc6d950e3793520c, named by echo-symbols, MEASURED
  `names.out`), the Quest counterpart of the PC's "Win10" seed. The registry matches the class symbol at res+0x28 (READ
  `features/resources/README.md:19-23`), so the PC type keys (`Symbol64("CTransformCR")` ...) are kept.
- The stock Quest card stands at (-4.5, 1.1, 4.4), rot y 0.9336 w 0.3584, mesh 2.1 x 1.05, scale 1 (MEASURED): visible
  in the stock place. On PC the friends panel first moves it 60 m down (READ `updates_level.h:2-3`); the Quest friends
  port does NOT carry those level edits (READ `features/friends/README.md` sec. 1, "NOT ported"), and where the Quest
  FRIENDS panel stands was not measured: so stage B's pose (-3.6, 1.31, 4.4), "just above the FRIENDS panel", is
  INFERRED right only once friends' level edits land. Until then stage B moves the stock card there and shrinks it.

## 1. Everything the PC feature touches, and its Quest answer
Game functions (the PC calls runtime primitives, not addresses; READ `updates_pc.cpp:297-308`):
| PC primitive (line) | PC use | Quest answer | Confidence |
|---|---|---|---|
| `RegisterResourceTransform` x3 (`:298-300`) | card mesh / pose / actor-data edits on mnu_master | features/resources registry (R1), name mnu_master_lowspec | registry: R1's stand-in tests; in the game NOT yet run |
| `OnFrame` (`:305`) | poll the loader every 10 frames, card show/hide, auto-open | game.cpp `DR15GameUpdate` 0x011fd81c, x1 == 0 (pins.h; F1) -> `updates::OnFrame()` | name + signature |
| `OnComponentEvent` (`:306`) | open event, LEFT/RIGHT rewrites, card sender = menu space | game.cpp `DSendComponentEvent` 0x01807264 (x0 space, x1 event) -> `updates::OnComponentEvent(a0,a1)` | name + signature; symbol at ev+0 INFERRED from PC events.h + B5's first-word logs |
| `OnUiTextSet` filter (`:307`) | stock texts swapped as written | features/wording `DSetText` 0x0139111c (x2 item, x3 text) -> `updates::FilterText(a2,text)` | name + signature (B6 measured the hook) |
| `PostUiText` (`:225`) | write our texts proactively | NOT ported: no Quest UI text writer (friends README: Find/RefreshCache pinned, not called) | waits |
| `SetActorEnabled`, `ActorIndex`, `EventSender`, `SendComponentEvent` (`:193-201,229,266`) | hide the card with no update; auto-open; know the sender | NOT ported: they read the space's actor table at PC offsets (events.h:19-22: +0x370/+0x80/+0xa8), not measured on Quest. Sender check replaced by the open->click window | waits |
| loader exports `EvrUpdate*` (`:86-97`, hid.dll) | status JSON, start/skip/relaunch/boot-ok | the same names and ABI in libevr_loader.so (READ crates/evr-loader-quest/src/lib.rs:240-310) | READ, not run |

CSymbol64 constants (checked in the four Quest tables MEASURED `consts.out`; echo-symbols' Quest list holds no actor ids):
| Constant | PC source | In Quest tables |
|---|---|---|
| card 0x27dfdb284b22a843 | updates_level.h:30 | yes: actor data x4, transform 1, pointer mesh 1, page 1 |
| news pop-up 0x777cf8ceec9bfd21 | updates_pc.cpp:133 | yes: actor data x4, transform x9 |
| open relay 0x08324e714b4a21aa | :137 | yes: actor data x2, page x7 |
| open key 0x6cfc99d2a9bda0df | :138 | NOT FOUND in the 4 tables (a script key; scripts not read) |
| evt_news_info_clicked 0xfb75d76107e450d8 | :136 | name confirmed by echo-symbols hash_lookup; in the game NOT yet seen |
| evt_left/right_btn_clicked, headertext, bodytext1, lefttext, righttext | :139-160 | in the pop-up's script (libf5a7322adb1df807.so). bodytext1 is written with SetText(SAssetElement), past our SetText hook: we write it again after opening |
| text 0xc8c33e482e7606a4 | :156 | yes: page x15 |
Resources edited: the three tables above, level mnu_master_lowspec. Requests: **the feature sends none itself**. The
PC panel fetches nothing; the loader checks the feed at launch (READ `updates_pc.cpp:11-13`). On Quest the loader's feed
check and download exist only in a loader built with `net-update` (off by default, READ lib.rs:15,224-225): that is
the absent-by-default address. `EvrUpdateStart` is called only in stage B on the player's UPDATE click.

## 2. Proven off the headset
- arm64 container `gcc@sha256:88d9a01a...` (gcc 14.4.0), lane script `ctest.sh` -> `ctest.out` (MEASURED 2026-12-20T05:3xZ):
  `updates_quest.cpp` 0 warnings (-Wall -Wextra); a probe .so calling `Install` links `--no-undefined` against the real
  resources registry; PC test `runtime/tests/updates/test_updates.cpp` UNCHANGED **10/10**; `test_updates_quest`
  **10/10** (status reader 3; off; stage A dry run on the real tables; stage B edits of the real tables incl. the PC name
  matching nothing; stage A never rewrites or calls the loader; stage B buttons; stage B texts + boot-ok; missing loader).
  **Planted bug** (stage A serves its edits): exactly ONE test fails, `StageARegistersQuestLevelDryRunsAndServesNothing`.
- NDK r27c (`evrq-ndk`, clang 18.0.3, arm64-v8a android-29), standalone, lane `ndk.sh` -> `ndk.out` (MEASURED): build
  exit 0, **0 warnings**, `libevr_quest_updates.a` 971,028 B (md5 34567f4f...); a probe .so with updates + createjoin +
  resources links `--no-undefined`.

Re-run (repo root; the four tables in `levels/`, streamed in because the container cannot mount /private/tmp):

    tar -cf - levels | docker run -i --rm --platform linux/arm64 -v "$PWD":/src:ro -v evrq-u1-b:/b \
      -e EVR_U1_LEVELS=/b/levels gcc@sha256:88d9a01a358648badc61610626de8e576d67aaa619f013159442fdb304cac595 \
      bash -c 'tar -xf - -C /b && bash /src/runtime/quest/features/updates/tests/run_container.sh'

## 3. What the integrator adds (exact lines)
`runtime/quest/CMakeLists.txt`, after resources' two lines:

    add_subdirectory(features/updates)
    target_link_libraries(evr-runtime PRIVATE evr_quest_updates)

and in `features/wording/CMakeLists.txt`: `target_link_libraries(evr_quest_wording PUBLIC evr_quest_updates)`.
`game/game.cpp`: `#include "features/updates/updates_quest.h"`; in `Work()` after `evr::quest::resources::Install(...)`:
`evr::quest::updates::Install(root);`. In `DR15GameUpdate`: `if (a1 == 0) { g_passes.fetch_add(1,
std::memory_order_relaxed); evr::quest::updates::OnFrame(); }`. In `EventCommon`, before `return Orig(id, EVR_PASS);`:
`if (id == kSendComponentEvent && a1) evr::quest::updates::OnComponentEvent(a0, a1);`.
`features/wording/wording_quest.cpp`: include `features/updates/updates_quest.h`; right after line 40
(`const char* text = reinterpret_cast<const char*>(a3);`): `if (const char* u = evr::quest::updates::FilterText(a2,
text)) text = u;` (wording's own TextToPass then sees ours, READ wording_quest.cpp:40-43; updates hooks nothing).

## 4. Check list for the headset lane (filter: our tag only)
One launch each, in this order, removing each file after:
1. **No file (stage A).** `[EVR] updates: loader exports via libevr_loader.so: status=1 start=1 skip=1 relaunch=1
   bootok=1` (settles: the exports resolve in the app; `RTLD_DEFAULT` or zeros = they do not) and `updates: ready,
   stage A ...; loader found; status <n>` (n = State: 0 checking, 1 none, 2 offer ...; a loader without net-update
   should give 0 or 1). Unworn: `updates: SetText item 0x... carries the stock text of 'card'` if the card's caption
   goes through SetText at menu load (settles that the PC stock-text match works on Quest).
2. **`evr-on-resources` (resources level 2), still stage A.** Three lines `updates: updates card ...: the PC editor
   accepts the Quest table (bytes=4376 | 52680 | 24448); stage A: not served`. Settles: the registry matches
   (class symbol, mnu_master_lowspec) in the real process and the bytes the game reads equal the pack's. A `not
   edited: <why>` names the difference.
3. **A person in the headset, stage A:** point at the UPDATE NEWS card and click, then LEARN MORE, then again and
   CONTINUE. Expect `updates: event open(evt_news_info_clicked) #1 words1-3=...`, `event left ...`, `event right ...`,
   and `carries the stock text of 'header' / 'news' / 'left' / 'right'`. Settles the event symbols, the text item ids,
   and (words2 low 16 bits) the sender index needed to port EventSender.
4. **`evr-on-updates` + `evr-on-resources`:** the card moves to (-3.6, 1.31, 4.4) at 0.6 size (`updates card ... served`
   x3). Texts change only while the loader reports an update (none without net-update, so expect stock texts).
   `start good after 600 passes: loader says 0` comes from game.cpp, whatever this feature does.
Display-only except the loader call on an UPDATE click (stage B, needs an offer, needs a net-update loader): never
run that against a real feed. Kill: `evr-off-updates`.

## 5. Since then (2026-12-21): what the PC has, the Quest has
Sections 1 to 4 are the record of the first port; where they differ from this section, this section holds.
- **Card hidden without an update**: `features/actors` (the Quest's `evr/actors.h` and `evr/events.h`) finds the card in the menu's
  actor table and turns it off, again when the game turns it on. With an update it is shown.
- **The panel opens by itself** 180 frames after the menu shows, for an update the player did not skip; tried up to 5 times until
  the pop-up writes its texts.
- **Sender check**: only clicks of the news pop-up count. If a sender cannot be read, a click counts only while our panel is open.
- **The open panel follows the download**, also inside one file (the loader reports every 64 KB).
- **The release's own picture**: `news/ui_mnu_news_latest.astc` of the installed version (ASTC 8x8 sRGB, 2048 x 1024, 12 mips, 699,104
  bytes, made by `runtime/tools/make_news_texture.py` without other tools). Another size: the stock picture stays.
- **RESTART NOW** starts the game again and ends this process (the loader, JNI).
- The loader has the feed check and the download built in (`net-update` is on by default since the kit).
- Beta testers who signed in by code get the beta channel too: the loader uses the stored session for Atlas's
  `/evr/runtime/channel`. On the very first start nobody is signed in yet, so that one start is `stable`.

Measured in the emulator (2026-12-21, real patched store game, release build of the loader with a throwaway key): no update, no
network, foreign signature, 404, damaged and missing file then a good retry, progress, restart by itself, new number, a version
that crashes (left after two starts, for the last good one or the app's own), a runtime Android cannot load, the workflow's own
output of a release where only PC code had changed, the beta channel after a sign-in by code, and the public feed over HTTPS.
The emulator never draws a menu: there a test runtime pressed the buttons.

Tests: `tests/test_updates_quest.cpp` (22) and `features/actors/tests` (8), arm64 programs. Not seen in a headset yet: everything
on this list that is drawn or clicked, the card's place beside FRIENDS, and the restart.

## Sources (facts, not code)
EVR-Runtime's own PC files (base). echo-symbols (type and event names; MIT code, data under its LICENSE-DATA). The pack
format of lane C2's packscan.cpp (CH/workspace/evr-cdn-lab/C2/tools/packscan.cpp:34-50: manifest header, 32-byte rows,
16-byte frames). Nothing from Ducky's tree or any other reference.
