# Quest handoff: everything the PC runtime does that the Quest runtime does not yet (2026-12-20, updated 2026-12-21)

For the Quest developer. Read with `QUEST-BUILD.md` (toolchain, loader), `quest/README.md` (build, pack, install,
check) and `runtime/quest/README.md` (the engine, the pins, the stages, the season check). `HANDOFF.md` is the PC
log; the sections named below are where each PC piece is explained in full.

Rules that still hold: no nEVR code; every feature works on PC AND Quest; pure logic goes in headers shared by both
(test it on the host); a hook is pinned against the known `libr15.so` (md5 `2b58d424ad2be76fb2cc1b9a50004a77`) and
installs nothing on any other build; parties are always on; no uncaught crash (every hook guarded, fail closed).
Test every build in the headset and read the `EVR` log before calling anything done.

## Where the Quest runtime stands

Done and measured in the game (Quest 3, `com.readyatdawn.afk`): loader in the APK, runtime pushed to the EVR folder,
AArch64 hook engine (self-check, near/far patch, Ducky's jump kept), identity check, platform layer (log file,
data dir, HTTPS), kill switch / `evr-nohook-<label>` / `evr-on-` / `evr-off-` files.

Ported but only **stage A** (observers / dry runs) by default, stage B behind `evr-on-<feature>`, most stage B paths
**not yet run in the game**. Each needs: turn stage B on in the headset, check it against the PC behaviour, then make
it the default (as on PC):

| feature | folder | what stage B still has to prove in the game |
|---|---|---|
| resources (serving files) | `features/resources` | serving our files through AsyncResourceIOCallback; every other feature that ships content needs it |
| cdn | `features/cdn` | the content client (it reads the game config: handle the password rule in its README) |
| cosmetics | `features/cosmetics` | rarity/colour/sprite behaviour; nothing has run in the game yet |
| createjoin | `features/createjoin` | serving the two menu cards (CREATE / JOIN) |
| regions + GUILD row | `features/regions` | live server regions (PC 0.10.4: from the server list, not fixed), GUILD row |
| invite | `features/invite` | sending invites and joining by lobby id (PC 0.10.4 fixed several invite bugs: `runtime/src/menu/invite_pc.cpp`, compare) |
| party | `features/party` | SNS party messages on the game's own login connection; parties must be on in every build |
| friends | `features/friends` | roster worker; the panel's level edits (pose not measured) |
| social | `features/social` | token + requests |
| earlyquit | `features/earlyquit` | the lockout rules (`runtime/src/earlyquit/lockout_rules.h`) |
| updates | `features/updates` | the UPDATES card and its pose (depends on friends' level edits) |
| wording | `features/wording` | replacing texts (`runtime/src/menu/wording.h`) |

## Not started on Quest

### 1. EchoCombat (the biggest piece)

PC code: `runtime/src/combat/` (`combat_pc.cpp` starts it; `veilnet.cpp`, `powerboost.cpp`, `dronefix.cpp`,
`content.cpp`). On PC it is on unless `"combat": false` in `plugins\config.json`. Quest needs all of it:

**a. The content pack (game data + scripts).** PC: `content.cpp` serves `plugins\versions\<ver>\content\echocombat\`
(content.json, 2 manifests, 2 packages, 19 script DLLs, each sha256-checked; "4 stock files served from the pack").
It redirects the game's opens of `_data\5932408047\rad15\win10\manifests\48037dc70b0ecab2` / `2b47aab238f60515` and
their new packages `_3` / `_1`, and loads the scripts through the module-loader hook.
- The pack is **win10 data**. Quest needs its own pack built for `rad15/android` from the Quest data (EchoCombat's
  Quest work: `J:\EchoVR-Tools-Launcher\echoquest-combat`, `J:\EchoVR-Tools-Launcher\quest_combat_port`). Scripts on
  Quest are not PE DLLs: every EchoCombat script patch (`EchoCombat/tools/fix_*.py`, `veil_fx.py`, `fix_vo.py`,
  `gear_icons.py`, `fix_station_cells.py`, `fix_station_layout.py`, ...) patches x64 code and must be redone for the
  Quest's ARM64 scripts, or replaced by runtime hooks.
- Serving it: through `features/resources` (or a file-open hook like PC's). PC lesson (2026-12-20): hook the REAL
  function. A MinGW DLL that writes `Real_X = X` gets its own import stub, so the hook never sees the game's calls;
  PC now resolves `CreateFileW` with `GetProcAddress`. On Quest the same trap exists with PLT/GOT: hook libr15's GOT
  slot (`hook/import_hook.*`) or the libc symbol, not a stub in our own .so.
- **Non-stock data (PC, 2026-12-21).** An installed manifest repacked by another mod no longer switches EchoCombat
  off: `runtime/src/combat/manifest_merge.h` (pure logic, host tests) lays only the pack's own resources (those in its
  added packages) over the installed manifest and serves the pack's packages under the next numbers. Reuse it as is
  on Quest; only the file reading / serving is platform code (`content.cpp` `MergeOver`).
- **Old standalone copies.** The PC loader no longer loads `plugins\local\` VeilNet / DroneFix / PowerBoost /
  EchoCombatContent / EchoMapLoader next to the built-in ones (two VeilNets fought). The Quest loader needs the same
  rule if it loads local plugins.
- **Servers without EchoCombat:** after 10 s with no answer the station shows the stock four of each list
  (LOADOUTS CLASSIC, `veilnet.cpp` `UpdateGearLists`).
- Pack build: `EchoCombat-nevr` (branch `nevr-pack`): `python tools/deploy_and_launch.py --stage-only`, then
  `python tools/make_release.py --install <stock install>`; `runtime/tools/make_combat_pack.py` checks and installs it.

**b. VeilNet, now over the game's broadcaster (PC, 2026-12-20).** VeilNet carries EchoCombat's gear events (UMBRAL
VEIL, CIRCUIT BREAKER (was NEUTRON), TRANSLOCATOR, OVERCHARGE, MEDIGUN) and the private-match RULES / LOADOUTS / PAUSE
/ map switch. It no longer sends its own UDP packets when the server answers over the game connection:
- message type `SEchoCombatVeilNet` = `0x034856d16f0cb56a` (`mat_sym` of the name, seed `0x6d451003fb4b172e`), body
  = the 16-byte VeilNet packet, reliable channel (`~0`), to `PEER_ALL_PEERS` (`0xfffffffffffffffd`), weight 1.0f;
- send: the broadcaster's send function (PC `0xf89af0`, args handle, type, mode, data, size, extra, extra_len, dest,
  channel, weight, key), handle `*(netgame+0x28c8)`, under the netgame spinlock `*(LONG*)*(netgame+0x30)`;
- receive: hook the broadcaster's delivery (PC `0xf80860(imp, type, user, sender, data, size)`); take only our type,
  only from our own netgame's broadcaster, not from `PEER_SELF`, size 16; everything else goes on to the game;
- client: hello over the game connection every 2 s; answered with 'A' = VeilNet goes that way and raw packets are
  then ignored; unanswered: 5 tries, then raw UDP (old servers);
- **the Quest already sees this layer**: `game/pins.h` has `STcpBroadcasterData::Raise` (0x024fb39c) as an observer.
  Find the Quest's broadcaster send / deliver and the netgame offsets (handle, lock), then port `veilnet.cpp`'s
  "broadcaster" block (search `VEILNET_MSG`). Also port the gates: `InCombatLevel()` (the session's game type must be
  a Combat game type AND the level a Combat map; fails closed), client packets accepted only from the server
  (`FromServer`), SERIES-10 ONLY and LOADOUTS only in Combat private matches (never Arena).
- Server side is done: EchoRustServer `src/engine/veilnet.rs`, `session.rs`, `mod.rs`, `msg.rs` (`VEILNET`), in both
  `EchoRustServer` (branch `suhtm-tests`) and `xmas-season` (the live servers run that build), both pushed to
  heisthecat31/Echo-RS. EchoCombat: `nevr-pack` (builds the pack) and `main`, pushed.

**c. PowerBoost, DroneFix** (`powerboost.cpp`, `dronefix.cpp`): OVERCHARGE, MEDIGUN, the drone (health, model, fx),
CIRCUIT BREAKER's effects on the follow update, Wine clock fix (servers only). Party guns are REMOVED from the release
(do not port them).

**d. Equipment station.** VeilNet publishes per gear column (RULES mailbox, `veilnet.cpp` `StationView`): +14h..+16h
the item count (the blank "next slot" lock is no longer drawn), +38h..+3Ah the grid's y offset in 1/8 cells (guns: 4),
+3Bh..+3Dh centre a short last row (1). The station script reads them (`EchoCombat/tools/fix_station_cells.py`,
`fix_station_layout.py`): on Quest that script patch has to be redone or done as a hook. Confirmed right on PC.

**e. Names and lines.** NEUTRON is now **CIRCUIT BREAKER**: the client's gear table (EchoCombat `fix_point.py`,
`gear_icons.py`) AND the server's gear list (EchoRustServer `src/engine/data/mp_equipment_echocombat.json`: the
station shows the SERVER's names). Its announcer line (`EchoCombat/assets/vo/point.wav`) is a work in progress: the
voice model is not good enough yet (training set ready in `voiceclone\dataset_hra2`, 321 clips).

### 2. Custom and seasonal maps (Christmas lobbies)

PC: `runtime/src/maps/` starts EchoConstruct's map loader (`EvrMapLoader.dll`, `"maps"` in config.json, default on),
FIRST of every hook (it refuses functions another hook changed). It loads `plugins\echomaps\maps\*.kfclvl`:
`mpl_lobby_b2` (Christmas social lobby) and `mpl_lobby_b_arena`. `mpl_lobby_b_combat` is held back (in
`plugins\echomaps\aside\`): with the EchoCombat pack it crashed the game (echovr+0xd3b40 from
CR15NetDamageableCS::vfunc_15, null global 0x20d3a98) because both change level cb9977f7fc2b4526. Fixed on PC (2026-12-21): `mpl_lobby_b2`
crashed on load where the game folder lacked the 18 Christmas script DLLs; they are now inside the .kfclvl
(`runtime/tools/add_map_scripts.py`). A Quest map must ship its own `lib<hash>.so` scripts the same way. Done on PC, wanted on Quest: the client asks the server
(VeilNet `X`, `runtime/src/maps/lobby_ask*`) for the Christmas lobby; a server that can host it (EchoRustServer) does, any other gives the default lobby and the
client keeps the stock level. Quest needs: a map
loader for libr15 (or the level overlays served through `features/resources`), Quest builds of the .kfclvl data, the
same "first hook" ordering, and the maps declared to Atlas at login (`LoaderVersion`).

### 3. Sign-in

PC: `runtime/src/login/` (Atlas login, the OVR platform stand-in, `ovr_diag`, `unlocks_probe`, the entitlement
bypass). The Quest app signs in through its own provider (`ProviderCreate` sees `pnsovr`, `pnsrad`); nothing of the
PC login is ported. Decide what the Quest needs (Atlas token for social/party/friends/invite is the main one:
`features/social/social_token.*`).

### 4. Menu pieces added on PC since the Quest features were written

- **CHANGE CONFIG** (`runtime/src/menu/config_switch.h`, `config_switch_pc.cpp`): the main menu's CHANGE LOBBY lists the
  player's saved config.json files (`/echo-config` in Atlas's Discord bot) and restarts on the picked one. New this
  build; tests `runtime/tests/menu/test_config_list.cpp` (pure logic in `config_list.h`, reuse it).
- **Live server regions + GUILD row** (0.10.4): `menu/regions_pc.cpp`, `regions.h`, `guild_row.h` (changed again in
  this commit); compare with `features/regions`.
- **Party invite fixes, menu order** (0.10.4): `menu/invite_pc.cpp`.
- **Queue gate** (`menu/queue.h`, `"queue_gate"` in config.json, off by default).

### 5. Crash safety and logs

PC 2026-12-21 (`core/crashlog_pc.cpp`): a crash in a local plugin's own code is recovered for the session (unwind to
the game's call, return 0) and listed in a notice when the game closes; the game's own crash filters (0x1401cef00,
0x1401cee70) are hooked so the guard answers first; a plugin lower on the stack of a game crash is NOT blamed (doing
so left a lock held and the game hung); the deadlock watchdog's crash logs the main thread's stack. On Quest the same
rules apply to the signal handler.

PC: `evr::InstallCrashLog()` (`[EVR.CRASH]` lines name the faulting module+offset) and `InstallFaultGuard()` (SEH
guards round every hook). Quest has the log; it needs the equivalent: a signal handler that logs the faulting
address as `libr15+0x..` / `evr-runtime+0x..` and guards (sigsetjmp or a check-before-read) round hook bodies that
read game memory, so a bad read never takes the game down.

### 6. Release

`.github/workflows/release.yml` has the `# build-quest` placeholder: build the loader with `cargo ndk` and the runtime
with the NDK CMake build, upload the `quest` artifact, and a `content-quest` release for the Quest EchoCombat pack and
Quest maps. A patcher for other players' installs (not only the repacked APK) is still to write (QUEST-BUILD.md).

## Order I would do it in

1. Crash safety (5), then turn on `resources` stage B and prove serving one file (everything else ships through it).
2. Sign-in / Atlas token (3), then party (always on), social, friends, invite, regions to stage B, one at a time.
3. EchoCombat: Quest pack (1a), VeilNet over the broadcaster (1b) against the live servers, then station / gear (1c-e).
4. Maps (2), with the combat-lobby conflict solved before shipping `mpl_lobby_b_combat`.
5. CI build-quest + content-quest (6).

## The CDN changed (2026-12-21): what Quest needs

- PC no longer reads Atlas's CDN index. Everything comes from `cdn.readyatdusk.com`, listed in
  `github.com/echo-vrce/cdn-manifest` (HANDOFF.md, top section). Quest uses `quest/prod/` (stable) and `quest/dev/` (beta).
- Reuse as they are: `src/cdn/cdn_manifest.h` (`ChannelFolder("quest", channel)`, `ParseManifest`), `cdn_pack.h`,
  `zip_read.h` (needs zlib), `ParseEntries` in `cdn_index.h`.
- To write: the Quest twin of `cdn_store_pc.cpp` (download, sha256 from the disk, in use at the next start). A pack's
  Quest package sets sit under `data/rad15/android/`. `features/cdn` still reads the Atlas index until then.
- Quest packs: `runtime/tools/make_cdn_pack.py --platform quest`.
