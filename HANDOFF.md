# EVR-Runtime handoff

Updated: 2026-12-21 (top section: the new CDN); older sections from 2026-11-17/18. This is the one handoff for the whole stack: **EVR-Runtime** (this repo), **atlas**
(`J:\EchoVR-Tools-Launcher\atlas`, the Nakama fork) and **EchoRustServer** (`J:\EchoVR-Tools-Launcher\EchoRustServer`,
the Rust game server and launcher). Nothing is committed in any of them; all work is in the working trees.

- Section 0: what is running, what works, the open bugs and the parties work, across all three.
- Then the runtime sections (what EVR-Runtime is, what is proven, early-quit lockout, parties on PC).
- Appendix A: the full atlas + EchoRustServer handoff (local test stack, atlas changes, Rust server, restarts,
  next steps). The same text also lives in `J:\EchoVR-Tools-Launcher\EchoRustServer\HANDOFF.md`.

## 2026-12-21: the CDN is cdn.readyatdusk.com now (0.10.7), combat pack and map loader in the release

- **Source:** the manifest `github.com/echo-vrce/cdn-manifest` (`manifest.json`, path -> sha256, 2 approvals), files at
  `https://cdn.readyatdusk.com/<path>`, uploaded on publish.readyatdusk.com. The Atlas CDN index is no longer read on PC.
- **Folders:** `<pc|quest>/<prod|dev|base>/`. Loader channel "stable" -> `prod`, anything else -> `dev`; `base` is the
  installers'. **The name says what a file is:** `*.kfclvl` = a map (any name; the level is read from the file);
  `posters*.zip` / `posters/*.zip` and `cosmetics*.zip` / `cosmetics/*.zip` = a pack. Anything else is ignored (logged).
- **Code:** `cdn/cdn_manifest.h` (names, folders), `cdn/cdn_pack.h` (pack members), `cdn/zip_read.h`, all pure and tested
  (`tests/cdn/test_cdn_manifest.cpp`); `cdn/cdn_store_pc.cpp` (download, check, install); `cdn/cdn_pc.cpp` serves packs.
- **Flow:** the worker waits for the channel, reads the manifest, downloads what is missing (6 MB/s at most, resumable
  `.part`), hashes it from the disk. The next start's `Prepare()` (before the map loader) moves maps to
  `plugins\echomaps\maps\<level>.kfclvl` and reads packs from `plugins\cdn\packs\<sha256>`. A path gone from the manifest
  is taken out of use the same way. A map the player put there themself is never replaced (a warning says so), unless it
  is byte for byte the CDN's file: then the CDN takes it over. State: `plugins\cdn\cdn.json`.
- **config.json (dev):** `"cdn": false`, `"cdn_channel"`, `"cdn_manifest"`, `"cdn_url"` (a local server).
- **Packs:** `runtime/tools/make_cdn_pack.py`. The Lone Echo chassis set (`c96127ee5f10ed19`) travels in `cosmetics.zip`,
  so releases carry no package sets any more.
- **Release:** `EvrMapLoader.dll` (`runtime/maploader`, prebuilt) and the EchoCombat pack (`runtime/combatpack`) are now
  committed and copied by `release.yml`; nothing depends on `plugins\local`.
- **Trust:** maps carry script DLLs, and the manifest is not signed: its GitHub approvals and HTTPS are what protect players.

### Next steps (2026-12-21 04:35)

1. **Done: 0.10.7 checked in game on H:** against a local stand-in CDN: folder choice, wrong hash refused, missing file
   skipped, resume after a dropped connection, map and packs in use at the next start, combat 3/3, Christmas lobby loaded,
   and a map taken off the manifest removed again. H: is back to its own maps and `plugins\local`.
   Found and fixed on the way: the first start with a new map crashed ("Deadlock detected!"), as the map loader unpacked
   690 MB while the game waited and the game's watchdog allows 10 s. The CDN worker now unpacks a map before it is
   installed. **A map copied into `maps\` by hand can still hit this on a slow disk** (EchoConstruct, `map_loader.cpp`:
   `verify_adds` waits for the warm-up thread); starting again does not help when the unpacking never gets 10 s.
2. **Done:** `DevTest` pushed (0.10.7).
3. **Check the `v0.10.7-beta` release** (the `beta` environment may wait for a reviewer): it must have
   `EvrMapLoader.dll`, `evr_ovrplatform.dll`, `PowerBoost.ini` and the `content__echocombat__*` files.
4. **The user uploads to the CDN** from `dev\cdn-upload\` (git-ignored): `xmas.kfclvl`, `xmas-arena-wing.kfclvl`,
   `posters.zip`, `cosmetics.zip`, each to `pc/dev/` and `pc/prod/`; `manifest-entries.txt` there holds the JSON for the
   PR. Until the packs are live, 0.10.7 shows no custom posters, item fixes or Lone Echo chassis (the Atlas CDN is gone).
   `prod` only matters once `Main` ships this runtime.
5. **Then test against the real CDN** (no overrides in config.json).
6. **EchoRustServer: server-owned props and the disc still glitch** (known issue in v0.7.9, pushed). Leads: near the Fury
   objects 28 and 29 were "knocked" again every ~4 frames; `knock` tests only the centre line; ownership handover; send
   rate (every 3 ticks at 120 Hz against native's ~45 Hz). First get a recording of a glitching prop to compare with
   native. Also check that the v0.7.9 release run finished.
7. **Quest:** the twin of `cdn_store_pc.cpp` (QUEST-HANDOFF.md, last section).
8. Not started: "mods off" mode; EchoReplay's `+0x4b030` fix. Not tested: stock and Christmas players side by side.
   `mpl_lobby_b_combat` (Christmas combat wing) is held back: it crashes with EchoCombat.

## 2026-12-20 (late): EchoCombat fixes: content race, party guns out, SERIES-10 Combat-only, VeilNet source checks (NOTHING committed)

- **Why combat was missing (18:50 and 20:01 runs):** `[EchoCombatContent] loaded too late` -> content off -> DroneFix /
  PowerBoost / VeilNet off. The pack hashed its 23 files (2+ s, behind the map loader) before hooking, and the game
  opened its data first. `combat/content.cpp` now hooks first and verifies behind the hooks: an open the pack would
  serve waits (max 30 s) for the check (`VerifyPack`, `ServedAfterWait`). Test run 21:52: checked in 31 ms, content
  and gear 3/3 on.
- **Party guns removed from the runtime:** every CONFETTI / BUBBLE / MONEY GUN path in `combat/powerboost.cpp` (input
  pulse, gun fire, bullet spawn, damage drop, slot -> Pulsar, PFX swap, catalogue hooks, RULES mailbox writes) and
  VeilNet's `kPartyGuns` (a saved party gun is now "not a gun -> PULSAR"). The pack (2.0.10) never had them
  (`PARTY_GUNS = False`, stock Pulsar script). The EchoCombat repo still has `tools/fix_party_*.py` (not built).
- **SERIES-10 ONLY is Combat-only, three layers:**
  - client `InCombatLevel()` now needs the session game type (client lobby `*(netgame+40h)+6A0h`, verified in game:
    social lobby reads 042d9cf9cfddcf76) to be echo_combat / _private / _public_ai / _private_ai AND the owner level a
    Combat map; fails closed. Logs `[VeilNet] session: game type ..., level ...` on every change.
  - client: a server 'G' with the S10 bit is ignored outside Combat, and the shown rule is cleared on leaving Combat.
  - servers: C++ VeilNet (`g_combat_private`) and EchoRustServer `src/engine/veilnet.rs` (`combat_private`, new test
    `series_10_and_loadouts_are_combat_only`, 15/15 pass) refuse SERIES-10 ONLY and LOADOUTS outside Combat private.
    The Rust server is built/tested only: NOT redeployed (the running echo-rust-server.exe is the old one).
- **VeilNet client hardening:** a client takes VeilNet packets only from the game server it is playing on, on the game's
  own socket (`FromServer`); before, 'K' (drone killed), 'M' (MEDIGUN) and the gear events were taken from anyone who
  could reach the port. Drops are logged (first 5, then every 1000th).
- **VeilNet client never worked inside the runtime (fixed 22:00):** `Real_sendto = sendto` in a MinGW DLL is the DLL's
  own import stub, so the hooks never saw the game's traffic: no server, no hello, EchoCombat tac mods hidden. Now
  resolved from ws2_32.dll (`sendto 00007ff... (WS2_32.dll)` in the log). Test 22:06: server found, rules arrived.
- **VeilNet over the game connection (started):** message type `SEchoCombatVeilNet` = 0x034856d16f0cb56a carrying the
  16-byte packet as a reliable broadcaster message. Client: `HookedDeliver` (0xf80860) takes it (only from the game
  broadcaster's remote peer), sends via 0xf89af0 under the netgame lock (+30h) to PEER_ALL_PEERS; once the server
  answers there, raw packets are neither sent nor taken. EchoRustServer: `msg::VEILNET`, `Session::veil_inbox`,
  `veil_over_game` / `veil_send`, mod.rs `veil_from_games`, raw packets from such a game dropped. Built + tested
  (16/16), NOT deployed: the running dist\windows\echo-rust-server.exe is old, so clients use the raw fallback.
  **Working end to end 22:20**: the live server is built from the `xmas-season` worktree
  (J:\EchoVR-Tools-Launcher\EchoRustServer-arena; the main tree's build lacks `--season`), so the change was ported
  there (scratchpad port.py), 16/16 tests, copied to dist\windows\echo-rust-server.exe (previous kept as
  echo-rust-server.1928.exe), launcher restarted: 8 servers registered. Client: "server answered over the game
  connection"; server: "VeilNet over the game connection". NOTE: the same edits are also uncommitted in the main
  EchoRustServer tree (suhtm-tests).
- The EchoCombat pack's files were served in every run since 20:21 (also the runs the user called fine); what changed
  at 22:06 is that VeilNet works, so the station shows the EchoCombat items with the pack's placeholder icons
  (gear_icons.py copies stock icons) and the padlock slot. 2.0.10 is the newest pack.
- **Open (user, 22:0x):** missing assets / changed audio + textures with combat on; the padlock slot in every station
  row pushes icons onto a second line. Leads: the pack's package _3 rewrites tables of the combat lobby
  cb9977f7fc2b4526 (FIX_TYPES x LEVELS: models, texture streaming ...) which the Christmas map loader also overlays;
  the side package's UMBRAL VEIL sound bank; gear_icons.py only blanks LOCK's texture (slot stays) and new items still
  have placeholder icons.
- **EchoCombat's data was never served inside the runtime (fixed 22:26):** same MinGW import-stub bug as VeilNet:
  content.cpp hooked its own `CreateFileW` stub, so only the pack's scripts loaded (module loader), against stock data:
  the "missing logos / audio / icons". Now kernel32's CreateFileW/A (log "hooking CreateFileW at ... (KERNEL32.DLL)",
  and per-file "... -> ...\content\echocombat\..." lines).
- **Crash with the pack's data + the Christmas combat lobby:** echovr+0xd3b40 from CR15NetDamageableCS::vfunc_15 ->
  0xd0e350 (a null global 0x20d3a98), ~16 s in, when mpl_lobby_b_combat (cb9977f7fc2b4526) loads. The pack rewrites
  that level's tables (FIX_TYPES x LEVELS) and the Christmas overlay replaces the level. `mpl_lobby_b_combat.kfclvl`
  moved to `plugins\echomaps\aside\`: no crash, Christmas b2 + arena lobbies still on. TODO: rebuild the Christmas
  combat lobby on top of EchoCombat's version of the level (or drop the pack's cb9977f7 tables).
- **Station "next slot" boxes:** VeilNet now publishes only the item count to the station script (mailbox +14h..+16h,
  fix_station_cells.py), so the blanked LOCK cell goes off the canvas. Not seen in VR yet.
- **NEUTRON renamed CIRCUIT BREAKER (2026-12-20):** EchoCombat fix_point.py / gear_icons.py (both trees), new callout
  assets/vo/point.wav from the fine-tuned F5 Hera model (voiceclone\Lib\ckpts\hra\model_1200.pt, ref "Energy Barrier."),
  set to -23.4 LUFS like the stock equip callouts (the old NEUTRON line was -16.7, far too loud). Pack rebuilt from
  EchoCombat-nevr (deploy_and_launch.py --stage-only, which now also runs fix_station_layout.py; make_release.py) and
  installed with runtime/tools/make_combat_pack.py. Old pack: scratchpad echocombat.pack-before-cb.
- **Pulsar manual vent: NOT found/fixed.** Ruled out: the pack's Pulsar script (stock in 2.0.10), PowerBoost's input
  hook (trigger only, MEDIGUN / party only), MEDIGUN heat writes (COMET only), VeilNet's DCE hooks (only drop cease-fire
  events while paused), mp_weapon_settings merge (only smg/chain/magnum changed). Needs a repro: which gun/button, Combat
  or Arena, with combat off (`plugins\config.json "combat": false`) does it vent?
- Installed: `plugins\versions\0.10.1\evr-runtime.dll` (old: `evr-runtime.dll.pre-combatfix`). 138 unit tests pass.

## 2026-12-20: Christmas lobby (mpl_lobby_b2) fixes + EvrMapLoader warm-up (in game, user testing; NOTHING committed)

Where we are: the cosmetic-area poster fit (old open item 1) is built and installed as `+evr-framefit`, NOT yet seen in
VR. Previous installed map kept as `plugins\echomaps\mpl_lobby_b2.kfclvl.pre-framefit`. Atlas + siteproxy were not running
at hand-off, so no launch was done.

### Files and how to rebuild the map
- Build script: `H:\EVR\EVR-Runtime\dev\xmtools\posterfix.py IN OUT` (durable copy; `dev/` is git-ignored; the old
  scratchpad `J:\TMP\claude\s\987322748759\scratchpad\xmtools` is stale now). Earlier copy: `posterfix_v_ring.py`.
  Also in `dev\xmtools`: `map_loader.*.orig`, `handoff_xmas.md`. Run from `H:\EVR\EVR-Runtime\dev` (helpers use
  relative `xmtools/...` paths); OUT = `dev\out\mpl_lobby_b2.kfclvl`. kfclvl2 lives in `echoquest-combat\tools\xmas\layer`.
  - IN (always): `H:\EVR\ready-at-dawn-echo-arena\bin\win10\plugins\echomaps\mpl_lobby_b2.kfclvl.pre-posterspots`
  - OUT: `scratchpad\out\mpl_lobby_b2.kfclvl`, then `kfclvl2.py check OUT`, copy to `...\echomaps\maps\`.
  - Run with `python -X utf8 -I` from the scratchpad folder. Tools from `J:\EchoVR-Tools-Launcher\echoquest-combat\tools`
    (part_graft, firstlight, kfclvl2, re49/vis_extend, re49/minimap112).
  - Current installed version string: `...+evr-stockring+evr-nonwood+evr-ringscreens+evr-backings+evr-wingvis+evr-framefit`.
- What the script does (lists at the top of the file):
  - RESTORE_ACTORS: stock poster actors the layer hid (scale back), incl. ring back pair 3f027dcc / ec1dc211 and centre
    screen ebea426d.
  - RESTORE_FRAMES: stock statics put back, incl. the 3 central_screen_backing 982067d2 / 9f2ef0ba / 90f836e1 (were
    see-through). The 4 projector frames f933ad05 / 543d26b2 / 2186f476 / 2ef4ebba stay OUT (Christmas wood frame there).
  - XMAS_POSTER_STATICS removed: 2018 posters, the Happy Holidays screens 0e169bad / 7cadc6be / 074afe84 and the
    Christmas layer's own 416-tri screens on all 6 ring spots + centre (7d180838, 87e9682d, 4a900038, f4c3dad8,
    16bbb127, 62aed9b6, 17836a0b). Stock ring (backings, projectors, curved screens) is fully stock now.
  - STOCK_UNDER_XMAS removed: 6 light fixtures; train room circular_structure_a 6258941a; train-room columns d22ad56d /
    dfd17c75 / 2eee9db1 (poked through the wood pillars). circular_structure_b c8f00378 must STAY (light ring hangs
    from it; hiding it = "missing model").
  - MOVE_OUT: mute/VoIP posters 3f1ede54 / c2c852ad moved 6 cm along wall normal (-0.0956,0,0.9954).
  - Vis grant: every Christmas static's PVS slot set in ALL 40 cells (incl. Arena wing 22/24/26, else the tree seen
    through the Arena-wing window vanished). Fixes floor switching wood/stock.
  - Placeholder swap: "XMAS Lobby" textures b4bd0d5a -> evr_lobby_poster 85c8a8ec, 20271bae -> a240a4bc (2k array).
- User rules for this map: Christmas on top; where stock and Christmas wood overlap hide the non-wood (stock) piece,
  but only if Christmas rebuilds it (check holes). Do NOT hide the train doorway grips (a098c759, a2e64583, d7e391e7),
  grips wrapped in snow/lights, the big lobby columns (ribbon wrap only), ceiling cstm_floor_b, launch tube frames.
  Posters always come from the CDN (PCVR-Posters.zip / Quest-Posters.zip via atlas stockfix + zz-default-lobby-poster).
- Analysis helpers in `scratchpad\xmtools\`: render2.py (z-buffer render, stock red / Christmas green, HIDE env to
  hole-check), pierce.py (stock edges through Christmas tris), dup2.py (share of stock rebuilt by Christmas, incl.
  underside), near.py / planes.py / info.py / gone.py (stock statics missing from the map), actscale.py, pmodel.py.

### Open
1. Cosmetic-area poster fit: BUILT, needs a VR look (mute/VoIP pair, "Find your style", the x -17 / -11 posters, the
   x -13.2 pair). What was found and done (`xmtools/fit.py PRE LEVEL` prints each stock poster vs its frame opening):
   - The stock posters' real mesh is the first qword of their per-actor CInstanceModelCR row (row = mesh, -1, 4 floats,
     flags, model `poster_default` 80011e8d, actor, ...): mostly `prp_itt_screen_poster_lobby_flat_di` fe34e923
     (x -1.937..1.941, y 0.061..2.171 at scale 1, origin at the bottom edge).
   - Frame opening = bbox of the 2018 poster in the pre-posterspots map. Results: door tops ae23b469 / 1e160d3d, e2747ae0
     and 76a6384e already fit (<3 cm).
   - posterfix.py `FIT`: mute pair 3f1ede54 / c2c852ad shifted 13.1 cm left along the wall, top down 17 cm, bottom up
     10.4 cm (size already right; the 6 cm MOVE_OUT stays). c8d28884 (x -17.05, frame 7f427f96) and c5ed4efa (x -11.23,
     frame 97f4cbc7) scale 1.0 -> 0.9 and shift +-11 cm (frames 3.49 x 1.91 m vs poster 3.88 x 2.11).
   - posterfix.py `MESH_SWAP`: ef4bbc9e (top poster at x -13.22) used the curved `large_central_di` 80c7c7e9 (2.51 x 1.12 m
     at 0.7) in a flat 2.71 x 1.49 frame (7b8f2177); swapped to flat_di fe34e923, which at 0.7 fits exactly like
     e2747ae0 below it. If that poster renders wrong (blank / wrong texture), drop MESH_SWAP and use non-uniform scale.
   - Not touched: bottom door posters 3aeb597b / 629eca1f (no 2018 frame there), 5th poster d0194ead (stays hidden), the
     corner screens.
   - If something is off by a few cm in VR, adjust the (dx, dy) in FIT and rebuild; dx is along the wall, dy is up.
2. FPS drops / ~40 s texture streaming in the Christmas lobby: not measured; no frame-time logging exists. Suspect the
   all-cells vis grant (more draws). Needs an in-game measurement.
3. Collision: hidden stock statics keep their collision (train-room columns are inside wood, ring structure is
   overhead, so low risk).
4. Quest: none of this is ported to the Quest map.

### EvrMapLoader warm-up (EchoConstruct worktree `J:\EchoVR-Tools-Launcher\EchoConstruct\.claude\worktrees\evr-runtime-host`)
- `loader/plugin/map_loader.{hpp,cpp}`, `dll_main.cpp` (uncommitted; originals in scratchpad `map_loader.*.orig`):
  - new `LoaderOptions::warm_in_background` (game host sets it): a thread hashes the maps, prunes old builds under
    `cache\<map>\<sha>` and pre-extracts the package; cache_mutex_ serializes with the level-load path; thread joined
    in ~MapLoader. Tests keep the old synchronous path (`identify_maps()`).
  - Result in game: first level load waited 0.8 s instead of 4 s; boot->lobby 13.6 s vs 15.9 s; cache 6.5 GB -> 659 MB.
  - Build: vcvars64 + ninja in `build-evr` (`EvrMapLoader.dll maploader_host_test.exe`); host test 925/925 pass.
  - Installed to `plugins\versions\0.10.1\EvrMapLoader.dll` (old kept as `EvrMapLoader.dll.pre-warm`).

### Also uncommitted from this session
- Atlas poster pack / stockfix / fallback-tier changes (`server/evr_assets_posterpack*.go`, `evr_atlascdn.go`,
  `evr_assets_stockfix.go`, `evr_assets_site.go`); running `HOWTOBUILD/local/atlas.exe`.
- EchoRustServer xmas-season branch (cube sat, train whistle, snowballs, Fury, map orientation).
- The user has not said yes to any commit.

## 2026-11-18: guild asset site, lobby poster texture, CDN cosmetics (built and tested locally; NOT tried in game)

Nothing committed.

**03:40 DEPLOYED for in-game testing (user asked):**
- Atlas:
  - `atlas.exe` is now `atlas.assets0340.exe`: the full working tree, so /beta, the channel route and the asset site.
    Previous: `atlas.beta0313.exe`.
  - Started detached through WMI with `logs\atlas.0345.stdout.log`. The log shows "asset site serving", astcenc on,
    and 43 slash commands registered.
- `data/nakama.yml` (backup `nakama.yml.pre-assets`) gained:
  - `EVR_ASTCENC` = `HOWTOBUILD/local/tools/astcenc-avx2.exe` (copied from the Texture Editor);
  - `EVR_ASSETS_SESSION_KEY` (random);
  - `EVR_ASSETS_PUBLIC_URL=http://127.0.0.1:7350`;
  - `EVR_ASSETS_DEV_LOGIN=1`;
  - a commented `DISCORD_CLIENT_SECRET`.
- Runtime: `plugins\versions\0.10.0\evr-runtime.dll` is now the local build (`runtime/build`, Release, party OFF).
  - It is CI 0.10.0 plus the CDN catalog work plus the uncommitted LoaderChannel change in `login_pc.cpp`.
  - The CI DLL is kept as `evr-runtime.dll.ci-0.10.0`. The loader does not re-hash at boot, so the swap loads.
  - The ATLAS CDN key pinned in the build matches the running atlas.
- Checked on the real atlas:
  - Dev login as he_is_the_cat (`/evr/assets/auth/dev?discord_id=800101527305846855`) lists "he_is_the_cat's server"
    (why: owner).
  - The guild's index is signed at serial 0, with no entries yet.
  - A dev login carrying `Cf-Connecting-Ip` gets 404.
- Cloudflare: `proxiedRequest` (in `evr_assets_site.go`) refuses the dev login whenever any proxy header is present,
  because cloudflared connects from 127.0.0.1. There is a test for this.
  - The tunnel config and steps are in `HOWTOBUILD/local/cloudflared/` (`config.yml` publishes only `/evr/assets/`,
    plus `README.md`).
  - Not set up yet: it needs the user's Cloudflare login and domain, cloudflared installed, and the OAuth secret and
    redirect.
- 04:00:
  - The loader moved to **0.10.1** from the beta feed: the /beta tester through Atlas, which is CI with parties on and
    without the CDN catalog. The game then lost the tint.
  - `versions\0.10.1\evr-runtime.dll` is now the local `runtime/build-party` build (parties ON, like the beta CI). The
    CI DLL is kept as `evr-runtime.dll.ci-0.10.1`.
  - The next beta release will overwrite it again, until the CDN work is committed to DevTest.
  - Atlas `atlas.assets0400.exe` fixes the Owners search, which showed "no account" for owners and for players without
    the guild's member role:
    - search results take any linked account;
    - `IsMember` also accepts the Atlas group (owner, admin or member) or the Discord server;
    - server avatars now load.
- Bug to fix (not mine): `login_pc.cpp` `LoaderChannel` uses the string `"\hid.dll"`. `\h` is not a valid escape, so
  GetModuleHandle fails and the code falls back to `g_channel`. Harmless, but the loader channel is never read.
  Use `"\\hid.dll"`.

### Stock fixes: STUB icons and "S7?"/"Store 5?"/"??" names (04:20)
- What: the game ships 15 emissives with work-in-progress names ("S7? Lancer", "Store 5? Borealis", "?? Dawn") and
  13 items (10 emissives, `rwd_tint_0019/0026/0027`) with a STUB placeholder icon. Atlas fixes them for everyone.
- How (atlas `server/evr_assets_stockfix.go`): at boot, one global AtlasCDN asset per item, kind `stock_fix`, id
  `stockfix-<item>`, PC only:
  - a spec `{"internal_name","display_name"}` of type `evr_cdn_stock_fix` (name = the item's symbol);
  - for a STUB tint/emissive, its icon drawn from its own colours (`colourItemIcon`), B8G8R8A8_UNORM_SRGB, served
    under the stock icon's own texture name (the `icon` hex in the catalogue).
  - STUB = an icon picture that several texture names share. Names lose the prefix regex in `cleanStockName`.
  - Synced each boot (unchanged: no serial bump; no longer needed: deleted). `EVR_ASSETS_STOCK_FIXES=0` removes them.
  - The site's All cosmetics tab shows the clean names and drawn icons (`game_name` keeps the game's).
- Runtime (`cdn_catalog.h`): `StockFix`, `ParseStockFix`, `ApplyStockFixes` (renames in place, list size unchanged);
  `TextureNames` skips kind `stock_fix` (the stock packages already list those names, no placeholder). `cdn_pc.cpp`
  collects `kStockFixType` specs and `PatchItemList` applies them (also when there are no CDN items). Test
  `CdnCatalog.StockFixesRenameInPlace`; the names-set test covers the skip.
- Catalogue: `stockcat` now exports `colors` for tints and emissives (131 items). `HOWTOBUILD/local/catalog/catalog.json`
  replaced (old: `catalog.json.pre-colors`); icons unchanged.
- Emissive icons have two styles in `evr_assets_thumbs.go`: `splat` (default; the newer stock look: vertical gradient,
  first colour on top, white splat + shadow from `evr_assets_thumbsplat.png`, fits the stock splat icons to 1-11/255
  when the colour order matches; the game's own order is inconsistent) and `classic` (horizontal). One colour: plain tile.
- Generated stub icons for review: `H:\EVR\generated-emissive-icons\` (with `_comparison.png`).
- Quest: not covered (no Quest runtime reads stock fixes).

### Lone Echo chassis (Delta-13, Jack), Story rarity, live profile refresh (2026-11-18 16:50, local only, uncommitted)
- Runtime `src/cosmetics/` (new): `cosmetics_items.h` (pure, PC+Quest) has the two chassis records (template
  `rwd_chassis_body_s11_a`, rarity story, models at +632/+152/+584/+144) and the Story constants; `cosmetics_pc.cpp`
  appends them to the item list ONLY when set `evr_newcosmetics_chassis` (`c96127ee5f10ed19`) is mounted, ports
  EchoBits&Bobs StoryRarity (frames, label, card text pink; IsReadable instead of SEH; card script DLL pinned), and
  now owns the AssignmentStr hook (CDN source lines via `SetSourceLines`, Story line "Lone Echo Story Character").
- `content_pc.cpp` reads one block per resource (not the whole package) and drops our copy once the set wins;
  `evr_content::SetMounted`. `BuildPackageSet(..., allow_empty)` (the models list 4 zero-byte payloads).
- Tool `evr_make_set <data root> <set name> <tree> <list>`; list = scratchpad `chassisset/files.txt` (208 files from
  NewCosmetics `out/input-pcvr`). Output: manifest 3 KB + package 212 MB (488 MB raw). Game-derived: never commit.
- Updater (`crates/evr-updater`): a file the installed/pending/last_good version has with the same sha256 is copied,
  not downloaded (only for loaders built after this). Release workflow: pulls sets from the release `content-pc`
  (assets `<16hex>` and `<16hex>_0`; create it with `--prerelease --latest=false` so the feed's latest is unchanged).
- Deployed: `versions .10.1` (build-party) and `0.10.0` (build) DLLs (backups `.pre-chassis`); the set is in
  `versions .10.1\data
ad15\win10`. NOT yet seen in game.
- Atlas: `releaseStockItems` (both chassis, kind chassis, rarity story, grantable); icons drawn into
  `HOWTOBUILD/local/catalog/icons/{57c8bcce0355ae83,d61eb3df90c1f617}.png`; rarity "story" (#FC0087) for site items;
  `evr_profile_live.go`: after SetOwned the player's login sessions get LoggedInUserProfileSuccess again; "everyone"
  changes refresh every online player. Unverified whether the client applies an unsolicited profile. Deployed as
  `atlas.chassis.exe` (backup `atlas.pre-chassis.exe`); WSL Postgres had stopped and was restarted with a keep-alive.
- **Bug fixed 17:00:** `cdn_index.h` only accepted kinds poster/cosmetic, so every index with a `stock_fix` entry was
  refused ("index refused: entry stockfix-...") and stock fixes NEVER reached the game (also in pushed 0.10.1).
  Story frame: the "7" sprite draws white; now the Common sprite tinted #FC0087 (the plugin ini's real setting).
  Atlas `stockNames`: rwd_tint_0026 = Royal Jade, rwd_tint_0027 = Mirage. Deployed `atlas.chassis2.exe` + both DLLs.
- **17:20 visor + boosters:** Jack/Delta glass (Faceplate/Visor groups) now uses a renamed copy of Series-11's visor
  glass (NewCosmetics `blend_import.STOCK_VISOR_GLASS = False`; the stock glass takes the player's tint, the copy
  should not; emotes on the visor are expected to stop). Built with scratchpad `build_novisortint.py` into
  `nvt_out`, files by `chassisset/select2.py` (also the two boosters): set now 244 resources, package 227 MB. Runtime
  `ChassisItems()` also appends `rwd_booster_le2_delta_a` / `rwd_booster_le1_jack_a` (template rwd_booster_default,
  model at +632 only, material +144); Atlas `releaseStockItems` lists them. Deployed (`atlas.boosters.exe`). Not seen in game.
- Quest: no Quest runtime build exists yet; the item/rarity logic is in pure headers ready for it, but the chassis
  assets are PC only (Quest needs converted models: ASTC textures, decimated meshes).

### More kinds and "Everyone has it" (04:28, deployed as `atlas.kinds2.exe`)
- New site kinds: banner (`rwd_banner_s1_basic`, cropped 1024x2048), medal (`rwd_medal_s1_arena_bronze`, 512x512),
  pip (`rwd_pip_0001`, 1024x512). Each is one 2D texture like a decal (checked in the stock packages); the loadout code
  already equips those categories. Each kind shows its size hint in the dialog.
- Not added (not one picture): title, emote (frames), goal FX, chassis/booster/bracer (models; the model pipeline is
  still to do).
- "Everyone has it": `CDNItem.Everyone`; set at create (checkbox) or on the card ("Give everyone" /
  "Only given players", `POST assets/<id>/everyone`). `evr_assets_everyone.go` keeps a process-wide set rebuilt from
  the store (boot, create, delete, toggle) and `cosmeticDefaults` merges it into arena and combat.
- Full `go test ./server/`: everything passes except two flaky tests in committed files this work did not touch:
  `TestMatchStart_SuccessfulStartCommitsTheLabel` and `TestSyncJournalAndProfileWithRetry_KeepsLocalEditOfSharedRecord`
  (each fails about 2 runs in 5 even alone).

### Lobby poster used to show the UPDATE card: cause and fix
- Cause: atlas `evr/config_success.go` `DefaultActiveBattlePassSeasonConfigResource` sets
  `marketing.lobby_poster_start_texture` and `lobby_poster_upsell_texture` to `ui_mnu_news_latest` (`4bc2590a55dc5b9e`).
  `main_menu`'s `news.sentiment.texture` uses that same texture for the UPDATE card. `ui_mnu_news` (`86300ac728482baf`) is referenced
  only by canvas `823b3b24cdd697ff` in scene `mnu_master`.
- Fix: a new texture name, `evr_lobby_poster` (`85c8a8ec5d6c774a`).
  - Atlas `evr_pipeline_config.go` `applyRuntimeLobbyPoster` rewrites those two keys, only for `RuntimeKind() == EVR` sessions and only
    when the value is still `ui_mnu_news_latest`, so stock clients are unchanged.
  - The runtime (`cdn_pc.cpp` Boot) mounts a names set `evr_cdn_names` (written under `plugins\cdn\set\rad15\win10\`) that lists
    `evr_lobby_poster` plus every texture in the cached signed index. The game only loads names a mounted package lists.
  - Default: the runtime captures the stock `ui_mnu_news_latest` bytes and serves them as `evr_lobby_poster` (`PosterDefault`). A guild
    poster in the CDN index overrides it.

### CDN cosmetics (runtime)
- `runtime/src/cdn/cdn_catalog.h`: a CDN asset of type `evr_cdn_cosmetic` (`857950dab19ceafb`) is a JSON spec. The runtime appends it
  to `CR15NetRewardItemCR` (type `32f30fe361939dee`, name `43934c379cf1e366`, 664-byte entries) as a copy of a stock template entry,
  overriding the name, rarity, thumbnail, texture and colours.
- Templates: decal `rwd_decal_ramen_a`, pattern `rwd_pattern_s1_a`, tag `rwd_tag_0027`, tint `tint_neutral_a_default`, emissive `rwd_emissive_0014`.
- Boot now runs before the worker. It opens the cached `plugins\cdn\index.signed.json` (30-day grace), so items and textures exist on
  the first menu. Refresh saves that file.
- Tests: `tests/cdn/test_cdn_catalog.cpp` (7). The runtime build and ctest pass.

### Atlas guild asset site, `/evr/assets/`
- Files: `server/evr_assets_site.go`, `evr_texture_convert.go`, `evr_assets_web/` (embedded UI), `evr_assets_site_test.go`, and
  changes to `evr_atlascdn.go`. `RegisterAtlasCDN` now takes the discordgo session; the call is in `evr_runtime.go`.
- Sign-in: Discord OAuth through the bot's application. Managers: the Discord role **Asset Manager**, plus the guild owner, auditors and
  global operators. The CDN's own admin check also accepts the role now.
- What a manager can do:
  - Cosmetics: name, description, rarity, kind (decal / pattern / tag / tint / emissive). The item PNG is asked for unless it is a tint
    or an emissive, which take colours instead. A thumbnail is always asked for.
  - Lobby poster: 2048x1024, cover-cropped.
  - Share: other guilds can "Add to guild" from the Shared catalog.
  - Owners: search the guild's members and give or remove an item. This writes wallet keys `cosmetic:arena:<item>` and
    `cosmetic:combat:<item>`, the same keys VRML entitlements use.
  - Signed index tab: the index EVR-Runtime gets, checked against the atlas key.
- Conversion matches EchoVR-Texture-Editor:
  - PC: DDS DX10 B8G8R8A8 with a 256-byte descriptor.
  - Quest: raw ASTC 8x8 with a 248-byte descriptor.
  - Quest is encoded with `astcenc` when `EVR_ASTCENC` is set (for example the Texture Editor's `Settings\astcenc-avx2.exe`). Without
    it, Quest gets a solid average colour.
- Env settings:
  - `DISCORD_CLIENT_SECRET` is required for real sign-in.
  - `DISCORD_CLIENT_ID` (defaults to the bot's user id).
  - `EVR_ASSETS_PUBLIC_URL` or `EVR_ASSETS_REDIRECT_URI`. Add the redirect `<public>/evr/assets/auth/callback` in the Discord dev portal.
  - `EVR_ASSETS_SESSION_KEY`.
  - `EVR_ASTCENC`.
  - `EVR_ASSETS_DEV_LOGIN=1` enables `/evr/assets/auth/dev?discord_id=N`, from loopback only.
- Proven:
  - `go build ./...` passes, and the site, CDN, texture and config tests pass.
  - The full `go test ./server/` had two failures, `TestMatchStart_SuccessfulStartCommitsTheLabel` and
    `TestSyncJournalAndProfileWithRetry_KeepsLocalEditOfSharedRecord`. Both pass when run alone (flaky, not touched by this work).
  - Local end-to-end run in the browser through the dev harness (`EVR_ASSETS_DEV_SERVE=127.0.0.1:7361 go test ./server/ -run
    TestAssetSiteDevServe`), with fake guilds:
    - A decal was created and converted (astcenc), with the right sizes in the signed index.
    - A poster landed under `85c8a8ec5d6c774a`: PC 8 MiB, Quest 512 KiB.
    - The second guild added the shared decal.
    - Giving an owner worked.
    - The phone layout has no sideways scroll.
- NOT tried in game, or still needed:
  - The names set mount, the poster default capture, the item list append, and the config rewrite effect.
  - Whether a new item shows in the booth and can be equipped.
  - The pattern template's 8-byte image extra data.
  - Thumbnail gamma: B8G8R8A8 is written without sRGB conversion.
  - Posters have one mip.
  - Quest has not been tried at all.
  - Create the "Asset Manager" role in each Discord server, set the OAuth secret and redirect, rebuild and restart the real atlas, and
    deploy the new runtime DLL. Coordinate the DLL deploy with the session that owns `plugins\versions`.

## 2026-11-18: release channels — Main = stable, DevTest = beta (built and unit-tested; not tried end to end)

User decisions: the GitHub default branch stays **`Main`** (capital M). A second branch **`DevTest`** carries beta builds.
Only players a global operator puts in with Atlas's Discord command `/beta` get them.
- `.github/workflows/release.yml`: runs on pushes to `[Main, DevTest]`. Main -> channel `stable`, release
  `v<ver>`, marked latest, environment `release`. DevTest -> channel `beta`, prerelease `v<ver>-beta`, environment
  `beta`, and its `manifest.signed.json` is copied (`--clobber`) to the rolling prerelease **`devtest`**. The publish
  job now signs with `evr-sign build --label RELEASE` (key: secret `EVR_SIGNING_KEY` on each environment). Next-steps
  items 1 and 2 below (branch name, pipeline gaps 1-4) are done by this section.
- Loader (`crates/evr-loader`): `DEFAULT_FEED` fixed to `echo-vrce/EVR-Runtime`. Before the feed check the worker
  calls `resolve_channel`: reads `..\..\_local\config.json` (apiservice_host + discordid/password, like the runtime),
  `POST /evr/runtime/token`, then `GET /evr/runtime/channel`; beta -> uses Atlas's feed with channel `beta`, anything
  else (no config, Atlas down, old Atlas) -> stable. `plugins\config.json` `feed`/`channel` still override (Atlas not
  asked). Log lines `channel: ...` in `plugins\evr-loader.log`. Pure parts in `crates/evr-updater/src/channel.rs`
  (3 tests; workspace tests all pass).
- Atlas (`J:\EchoVR-Tools-Launcher\atlas`, uncommitted): new system group **"Global Beta Testers"** (created at
  start with the core groups); `GET /evr/runtime/channel` (`server/evr_runtime_channel_http.go`, 3 tests), beta feed
  from runtime env `EVR_BETA_FEED` (default `.../releases/download/devtest/manifest.signed.json`); Discord
  `/beta action:add|remove|list player:<...>` (`server/evr_discord_appbot_beta.go`, global operators only, audit
  logged, player autocomplete shared with /lockout). Not rebuilt into `HOWTOBUILD/local/atlas.exe` and not tried.
- The repo is now **public** (user, 2026-11-18): Actions are free and players can download release assets.
- CI now builds everything: job `build-runtime` (MSYS2 MINGW64 GCC, CMake "MinGW Makefiles", Release, party OFF,
  `ctest`) uploads `evr-runtime.dll`; `build-pc` builds `hid.dll` with `EVR_RELEASE_BUILD=1`, which makes
  `crates/evr-loader/build.rs` leave the DEV key out (local builds keep DEV). `publish` signs with label RELEASE and
  fails if the runtime or the secret is missing. Every push to Main/DevTest needs a new `version` in Cargo.toml
  (the tag check refuses a repeat). Not run on GitHub yet.
- Release key generated 2026-11-18: public half pinned as `RELEASE` in `keys/pinned.txt`; secret half in
  `H:\EVR\release-key\release.key` (outside the repo, never commit). The user pastes it as `EVR_SIGNING_KEY` into
  the `release` and `beta` environments, keeps an offline copy, then deletes the file.
- Two-person lock (GitHub settings, user does them): ruleset on Main (PR required, 2 approvals, dismiss stale,
  last-push approval, no force push, no bypass), DevTest similar with 1; `release` environment with required
  reviewers + "Prevent self-review", deployment branch Main only; `beta` environment, branch DevTest only.
- 03:05: first GitHub run (DevTest `efe86e9`) passed after the secret was set: `v0.1.0-beta` + rolling `devtest`
  published; the downloaded manifest verifies with RELEASE for channel beta (stable refuses it) and the runtime's
  sha256 matches. 03:10: workspace bumped to **0.10.0** (`aa7dafd`, DevTest) so it is above the 0.9.0 dev installs.
  The user kept the release key that was shown in a screenshot (re-ran instead of rotating).
- 03:13: `HOWTOBUILD/local/atlas.beta0313.exe` = atlas HEAD `8f461aa` + ONLY the /beta changes (built in a temporary
  worktree, now removed), so the asset-site session's uncommitted atlas work is NOT in it. vet clean, channel/token/
  lockout tests pass.
- 03:21: SWAPPED IN. `atlas.exe` = `atlas.beta0313.exe` (previous = `atlas.2347.exe`), started detached through WMI
  (`cmd /c atlas.exe --config data/nakama.yml > logs\atlas.0321.stdout.log`, survives the Claude session). Startup
  done, 0 error lines, 43 slash commands registered (incl. /beta), channel route answers 401 without a token and
  `{"channel":"stable"}` for the user's account. The asset-site session's atlas work is NOT in this build: the next
  full-tree atlas build carries both. `v0.10.0-beta` is published (run on `aa7dafd` passed).
- 03:23 "login authentication failed": NOT Atlas. The user pressed UPDATE on the old dev feed's **0.9.1** test
  release (`dev/upload`), whose evr-runtime.dll predates `login/provider_redirect`; without the redirect the game
  used pnsovr (`OVR-ORG-0`, "Must call get_signature first") and failed. 0.9.0 has the redirect (its run at 03:22:59
  logged in as DMO fine).
- 03:27: INSTALLED the GitHub `v0.10.0-beta` (CI build, MSYS2 GCC; first CI-built DLL in game, has the redirect):
  `hid.dll` = release loader (RELEASE key only; previous kept as `hid.dll.0118-dev`), `versions\0.10.0\` =
  evr-runtime.dll + manifest.signed.json (verified), `state.json` installed 0.10.0 / last_good 0.9.0, and
  `config.json` lost its dev `feed`/`channel` overrides so the loader asks Atlas (backups `*.pre-0.10.0`). The
  local DEV-signed feed no longer works with this loader (restore `hid.dll.0118-dev` for dev feed tests). The 0.10.0
  build has no magenta test set (stock UPDATE card / lobby poster). Not launched yet.
- 03:26 user launch of 0.10.0 (VR, no -noovr): pnsovr -> pnsdemo redirect, DMO login, `channel: beta (Atlas)`
  (user had run /beta), up to date, boot ok, played a match. PARTY tab "currently disabled": expected, CI built
  with EVR_PARTY=OFF.
- 0.10.1 (`01083dc`, DevTest, pushed 03:3x; CI run 44231301262): DevTest CI builds with `-DEVR_PARTY=ON` (Main stays
  OFF); new loader export `EvrUpdateChannel` (channel decided after asking Atlas, 0 until then), used by the
  runtime's `evr_runtime|channel` login declaration (it said stable for beta testers). The runtime falls back to
  config.json's channel with an older hid.dll, so the fix only shows with the 0.10.1 hid.dll installed by hand.
  03:40: run passed, `v0.10.1-beta` verified (RELEASE, beta, sha ok, party code in, reads EvrUpdateChannel) and its
  `hid.dll` INSTALLED in the game (previous `hid.dll.0100-release`). Runtime still 0.10.0: the in-game UPDATES card
  should offer 0.10.1 (first real beta-channel update).
- OVR login: the Oculus platform refuses every call for this app ("Must call get_signature first (1971051)":
  GetAccessToken, friends, IAP, rich presence, room invites); the logged-in Oculus user is unavailable (OVR-ORG-0).
  A real OVR-account login needs Meta's service to accept Echo VR again. Faking a token would give every player
  the same OVR-ORG-0 identity. The VR/Oculus launch itself works: the provider redirect logs in as DMO.
- Still to do: a removed beta tester stays on the beta version until a newer stable one ships (no
  downgrade). Beta release assets are public on GitHub (prerelease): the gate is who the loader offers them to.

## Current state (2026-11-18 01:40) — read this first; section 0 below is older (21:45)

**Running / installed**
- Atlas: `HOWTOBUILD/local/atlas.exe` (= `atlas.2347.exe`), started 00:48 as a background process of the 2026-11-18
  EVR-Runtime session (dies with it); log `logs/atlas.0050.stdout.log`. WSL Postgres/Redis and siteproxy (:4280) were
  already up. Game servers / launcher: not started.
- Dev update feed: `python -m http.server 8765 --directory H:/EVR/EVR-Runtime/dev/upload` (PID 19060). `dev/upload`
  offers **0.9.1** (a test release; skipped in game at 01:07). Kept: `dev/upload.090` (the 0.9.0 test release) and
  `dev/upload.080` (the original 0.8.0 feed: move it back to restore). Dev-only, never commit `dev/upload*`.
- Game: `plugins\state.json` installed = **0.9.0** (installed through the in-game UPDATES panel at 00:50; last_good
  0.8.0). `versions\0.9.0\evr-runtime.dll` = the 01:09 **non-party** build of `runtime/build` (shared tree: includes
  the other session's `login/provider_redirect` and this session's content probe, off unless `"content_probe": true`).
  Kept there: `evr-runtime.0110.dll` (the other session's 01:06 build), `evr-runtime.prev.dll` (the 00:50 party build
  that the update installed). 0.8.0's DLL is the 23:58 party build (copy `evr-runtime.0048-party.dll`).
- `versions\0.9.0\data` holds the **two-texture magenta test set** (below). `versions\0.8.0\data.content-test` is the
  first test set, renamed so 0.8.0 is stock. `plugins\config.json` = pre-test content (no content_* keys).
- Another session works in this repo and game folder at the same time: "Echo VR launch error"
  (local_83f2378d-41c3-42e2-91b8-02e40e901684, cwd `H:\EVR`; `runtime/src/login/provider_redirect*`, login without
  -noovr). It moved `plugins\dump.off` to `bin\win10\dump.off`. Coordinate before replacing DLLs.
- User note: with `-mp` the game skips the update page. Launch update tests **without** `-mp`.

**Done: shipping `_data` package sets with an update — WORKS ON SCREEN (user saw magenta, 01:17)**
- `runtime/src/content/` (`content_sets.h` pure, `content_pc.cpp`): the version folder is the folder evr-runtime.dll
  was loaded from; every `<version dir>\data
ad15\win10\manifests\<16 hex>` set (packages `...\packages\<id>_<n>`) is
  checked and mounted with AddPackage after the stock sets. Log: `[EVR.CONTENT] set 0x... added|NOT added`.
- A set mounted after the stock sets **wins**: the game reads our copy of a (type, name) the stock data also has, and
  builds the texture from it (probe: CGTextureResource deserialise, `texture_before=0 ... result=0`).
- Safety net: each resource of a mounted set gets a transform that logs once `[EVR.CONTENT] content <type>/<name>
  read: game got OUR copy (set wins) | ANOTHER copy (stock wins)` and in the second case serves ours.
  `"content_override": false` only logs. `"content_mount": "before_stock"` (dev) mounts first; not tried.
- The AddPackage hook moved into core (`include/evr/packages.h`, `src/core/packages_pc.cpp`); friends uses it too.
- Release side: `evr-sign build` puts `pc/data/...` in the manifest as `data/rad15/win10/...`, `apply: relaunch`; the
  updater writes them to `versions\<ver>\data\...` (test `package_set_lands_in_the_version_data_folder`). End to end
  at 00:50 with the DEV key: offer 0.9.0 -> Update -> Restart now -> set mounted from `versions\0.9.0\data`.
- Tests: runtime 90 pass + 11 canvas skips (7 new in `tests/content/`); evr-updater 7, evr-manifest 5.

**Why the card first looked stock (found 01:15): the UPDATE card shows TWO textures**
1. `ui_mnu_news` = `86300ac728482baf` (2048x1024 BC7, DXGI 99, 1 mip): the card's built-in default, shown first.
2. `ui_mnu_news_latest` = `4bc2590a55dc5b9e` (2048x1024 BC1 sRGB, DXGI 72, 12 mips, payload 1,398,268 B): named by
   Atlas's `main_menu` config (`news.sentiment.texture`, config type 0x1509EE27440E1D7B, game log `[CONFIGS]
   ConfigSuccessCB`), loaded by the game's DynLoadTexture ~1 s later and swapped onto the card. Same art.
   Replacing only (1) gave "magenta, then stock"; replacing both stays magenta.
- **Simpler route for server-side UPDATE art:** ship the picture as a NEW texture name in a release's set (or the
  CDN), and have Atlas's main_menu config name it in `news.sentiment.texture`. No stock texture is overridden. Atlas
  serves that config (atlas session's area). The AtlasCDN texture path is the same resource hook and should work too.
- Engine facts found: CGTextureResource RTTI type descriptor 0x142063400, COL 0x141e5fa68, vtable 0x141c2ff48;
  deserialise = vtable+0x38 = 0x1405491c0 (skips when `[resource+0x78]`, its texture, is already set), called from
  0x140fa261f (the resource job 0x140fa2510, queued by AsyncResourceIOCallback). The renderer is **D3D12**
  (`d3d12.dll` delay-imported by ordinal), not D3D11.
- Dev tool: `runtime/build/evr_make_test_set.exe <data root> [<name hex>=<payload.dds> ...]` (set `evr_content_test`
  = `54b96321fb9b6ed8`). The current 0.9.0 test set was made from two magenta payloads in the stock formats, built in
  the session scratchpad from the dump's DDS headers (game-derived: never commit or ship them).

**Git (2026-11-18 01:40)**
- Committed and on GitHub: `8f6d713` (loader: game exe names, another agent's work) and `9a5f7bb` (release package
  sets, shared AddPackage hook, login without -noovr via `login/provider_redirect`, another agent's). Uncommitted on
  purpose: `dev/upload.080/`, `dev/upload.090/` (dev feed copies).
- The user renamed the GitHub branch `CatBranch` -> **`Main` (capital M)**; it is the default branch. Local branch is
  `main`, tracking `origin/Main`. Older mentions of `CatBranch` below are history.
- EchoRustServer has another agent's uncommitted combat work on its `main` (gear.rs, session.rs, agent.md; 123 tests
  pass). The user said not to commit it from this repo's work; leave it to that repo's session.

**Next steps (in order)**
1. **Branch name vs the release workflow.** `.github/workflows/release.yml` runs on `push: branches: [main]`; GitHub
   matches branch filters case-sensitively, so pushes to `Main` never start it. Either rename the GitHub branch to
   lowercase `main` (Settings -> Branches, or the branch's "Rename"), or change the filter to `[Main]`. Ask the user
   which; lowercase is the usual choice and matches the local branch.
2. **Release pipeline gaps** (section "2026-11-18 — Release pipeline", items 1-5): build `evr-runtime.dll` (CMake +
   MinGW) and run `ctest` in CI; sign in `publish` with the release key from the `release` environment; fix
   `DEFAULT_FEED` (`heisthecat31/EVR-Runtime` -> `echo-vrce/EVR-Runtime`) in `crates/evr-loader/src/lib.rs`; generate
   and pin the release key (drop DEV from release loaders); branch protection and required reviewers on GitHub.
   Releases can now carry `pc/data/rad15/win10/...` package sets (no workflow change needed: evr-sign takes the tree).
3. **UPDATE art from the server:** Atlas's `main_menu` config (`news.sentiment.texture`) picks the card's second
   texture. Ship the art as a NEW texture name in a release set (or AtlasCDN) and have Atlas send that name; no stock
   override. Atlas side belongs to the atlas session.
4. **Rollback check:** from 0.9.0 back to 0.8.0 (no set) and see the stock card. No in-game rollback button: set
   `installed` to 0.8.0 in `plugins\state.json` with the game closed (dev mode turns boot-failure counting off).
5. **Restore the dev test state when done:** remove the magenta test set from `versions\0.9.0\data` (or roll back),
   move `dev/upload.080` back to `dev/upload` for the original 0.8.0 feed.
6. `Serve` larger than the stock buffer leaks the stock buffer once (resources_pc.cpp); fine for menu art.
7. Quest: the content module is PC only (Quest data dir is `rad15\android`).
8. Older open items still stand: the "Next" list under "Where we are now" (JOIN VIA CODE typed code, refusal texts,
   region/mode mapping, ...) and the party tab test with two clients ("Parties on PC").

## 0. Whole stack: current state (2026-11-17 21:45)

**Running**
- Atlas: `HOWTOBUILD/local/atlas.exe` = `atlas.2130.exe` (PID 16176 since 21:22). Older builds kept as `atlas.2059.exe`,
  `atlas.2037.exe`, `atlas.2011.exe`, `atlas.1944.exe`; their logs as `logs/atlas.<time>.stdout.log`.
- Rust game servers: `dist/windows/echo-rust-server.exe` (20:07 build, `server_mute`), 8 of 8 registered.
- Game: Echo VR PC with EVR-Runtime `plugins\versions\0.8.0\evr-runtime.dll` = a **party-free** build from 21:26
  (made from a copy of the runtime tree in this session's scratchpad with `src/party` left out). Previous DLLs kept as
  `evr-runtime.2120.dll`, `.2115`, `.2055`, `.2034`, `.pre-earlyquit`. **Do not install `runtime/build/evr-runtime.dll`**:
  it contains the party code, which has never run in the game.
- The user is a Global Operator in the local Atlas DB (system group "Global Operators").

**Working (seen in game)**
- `/lockout` (Discord, member autocomplete or username/EVR ID/Discord ID/account ID): LOCKOUT NOTICE with working OK,
  countdown bar on tablet and main menu, and the countdown now also arrives at login after a rejoin.
- Atlas refuses public Arena/Combat finds during a moderator lockout ("You are locked out of matchmaking for …"; the
  client shows KICKED FROM LOBBY GROUP).
- EARLY QUIT INFO loyalty values, server `/mute-player`, "Echo Friends" wording (built in; party tab not re-checked).

**Open bugs (EVR-Runtime, early-quit area)**
1. **FIND MATCH bar after a lockout.** Once a lockout has been shown in a lobby visit (cleared or run out), Find Match
   enables bar actors #32/#31/#30 (20207787fbccf88d / 9ada32d27410ed7b / f4411ba1efc9b76d) and ~35 ms later, right
   after `evt_ar_tablet_enable_started` (bbe776aa91c346e0, sender #16, key b9aee8d7a6daf176), they are disabled. A good
   find gets the bar's own `delegate_onactorenabled` (0d70b6bd637bb91c) first. Not caused by feature bit 1 (the two
   bit-1 nodes in 17d77f27d465760b are already stock in memory). The actor log's caller field (`by <lib>+0x…`) came out
   empty in the 21:26 run: the stack walk finds no frame inside a script library, so a different way to name the
   disabler is needed (e.g. log the return address into echovr.exe and map it, or hook the script's actor-disable
   node). Repro: `/lockout` yourself, clear it, press Find Match in the same lobby.
2. **Main menu EARLY QUIT card during a /lockout.** The user wants it hidden for moderator lockouts. The patch at
   c18bafab7b6faa62 RVA 0x6958 (condition of `earlyquit_quit_notice_page`) is applied in memory (read back from the
   running game at 21:28) but the card still shows, so that node is not what draws this card. Next: find the card's
   own actor/condition (likely another node reading lockoutcountdownactive), or hide it from Atlas's side.

**Status at 21:45, per the user: BOTH early-quit bugs are still open; the next agent should fix them.**
- **EARLY QUIT card still shows on the main menu during a /lockout** (screenshot 21:27). The installed build's gate on
  `earlyquit_quit_notice_page` (c18bafab7b6faa62 RVA 0x6958) is applied ("EARLY QUIT page node found" at 21:33:40, bytes
  read back from memory), so this card is drawn by something else. Find the card's actor and what enables it while
  lockoutcountdownactive is true; hide it unless Atlas reported an early quit (`g_atlasReportedQuit` in lockout_pc.cpp).
- **Lockout/FIND MATCH bar still doesn't show when queueing after a lockout.** The 21:40 workaround (re-raise the
  penalty event when bar actor #32 bounces) fired at 21:35:53.349 but the bar did not come back, so it does not work;
  remove or replace it. New evidence from the caller log: the bar actors are enabled AND disabled by engine code,
  not by a script library: `enable` by echovr.exe+0x4edece and `disable` by echovr.exe+0x4ed17e (the Enable/Disable
  bodies), both called from **echovr.exe+0x1d3742** (VA 0x1401d3742), which is called from +0x51931c < +0x517984 <
  +0x50be59 (the game loop). Next: disassemble around 0x1401d3742 (likely the AR tablet / tablet-enable component's
  per-child enable pass that reapplies a stored visibility state), find the state it reads for #30–#32 and what
  the lockout path left in it, and reset that state when the lockout ends.

**21:47 build (installed, NOT tried in game yet)**
- `plugins\versions\0.8.0\evr-runtime.dll` = the 21:47 build of the real tree (previous kept as `evr-runtime.2126.dll`).
  83 tests pass. Party code is now a CMake option, `-DEVR_PARTY=ON`, off by default, so a normal build is party-free;
  `runtime/build` is configured with it OFF.
- FIND MATCH bar: 0x1401d3742 is not a tablet pass. It is the engine's deferred-command queue drain (lock-free list,
  `call [r8]`). The scripts' enable/disable thunks (0x1404eda40 / 0x1404ecd30, reasons = 1) are pushed by
  0x1403faee0 (queue, context, thunk, actor ident) from ~50 sites, so the stack can't name who queued the disable.
  The 21:40 event re-raise is removed. New workaround: after a lockout was shown, if bar actor #32 goes off within
  250 ms of going on, the next frame switches #32/#31/#30 back on with `evr::SetActorEnabled` (log line
  "find-match bar switched off right after it came on: N of 3 bar actors switched back on"). If that still fails,
  hook 0x1403faee0 and log the return address when the thunk is 0x1404ecd30 and the actor is a bar actor.
- EARLY QUIT card during /lockout: not changed. Next: repro with the actor log on and read the `[EVR.ACTOR] enable`
  lines when the card appears, to find its actor.

**22:05: user test of the 21:47 build, and the next build (installed, NOT tried in game yet)**
- User confirmed (21:55): the FIND MATCH bar now shows after a lockout (log: "3 of 3 bar actors switched back on").
- Still wrong then: the EARLY QUIT card on the main menu (the user wants it NEVER shown, lockout or not), and the
  bar's estimated time reads 00:00.
- EARLY QUIT card: it is library `346ee5436c2e559e` ("View Early Quit and Loyalty Info"), not the main menu library
  (whose only bit-5 test is the page node). All 7 of its feature-bit-5 tests (JE at 0x519f/0x5247/0x52f4/0x53c8/
  0x5494 -> JMP; MOVZX at 0x6211/0x62d1 -> XOR EAX,EAX) now read "off" (`ApplyCard`, lockout_pc.cpp; log line
  "EARLY QUIT card library at ...: 7 of 7 bit-5 tests set to off"). Bit 5 stays on for the notice and the bar.
- 00:00 estimate: the game never called Atlas's `ready_at_dawn/join_queue` (no "matchmaker queue request" in the
  log) because login settings had no queue. echovr.exe reads `matchmaker_queue_mode` (0x140180590; "disabled"
  default, "testing", "enabled_for_requests", "enabled_for_ccu", "enabled") and `match_type_specific_matchmakers`
  {name: {queue_id, match_types[], queue_heartbeat_interval, queue_accepted_timeout}} (0x1401807c0). Queueable
  types (0x1401b9300): social_2.0, social_2.0_npe, social_2.0_private, echo_arena, echo_arena_public_ai,
  echo_combat_public_ai, echo_demo_public (no public combat). Atlas `server/evr/login_settings.go` now sends mode
  "testing" and one matchmaker `public_arena` (queue_id echo_arena, match_types [echo_arena], 5 s / 30 s).
  "testing" because modes 2/3 make matchmaking wait for the queue to accept (0x140180781), which ours never does.
  If the bar still shows 00:00, check the atlas log for "matchmaker queue request"; next try mode "enabled".
- Installed: `evr-runtime.dll` = 22:00 build (previous kept as `evr-runtime.2147.dll`); `atlas.exe` = `atlas.2210.exe`
  (previous `atlas.2130.exe`, its log `logs/atlas.2150.stdout.log`). 8 of 8 servers registered.
- Restart note: Atlas, WSL (Postgres/Redis) and the keep-alive were started from Claude sessions and die with them.
  At 21:49 they were down (the user saw "application didn't respond"); restarted from this session, and the
  launcher had to be restarted for the game servers to reconnect.

**22:16: slow lobby loads fixed; estimate still 00:00**
- User confirmed the EARLY QUIT card is gone.
- Lobby (level 0x3F9915D3001DC28E) went from ~0.9 s to ~9 s from the 21:26 run on. Cause: the actor log's caller
  stack walk (`ScriptCaller` in actors_pc.cpp, RtlCaptureStackBackTrace + module lookups per logged actor change,
  on while `log_events` > 0). Proven by timing: no loader 0.8 s; `log_events` 0 0.9 s; walk removed, `log_events`
  6000: 0.94 s. The walk is removed (the bar no longer needs it). Atlas and the drive were ruled out (old atlas
  8.9 s, warm cache 8.9 s). The 21:20 runtime DLL (`evr-runtime.2120.dll`) deadlocks in a lobby load: don't use it.
- Also removed: the EVR_TMP_DUMP resource dump (resources_pc.cpp). Its folder (1.1 GB, 13,479 files, from 21:29) is
  renamed to `plugins\dump.off`, not deleted.
- Estimate gate found (22:25, offline): `+0x28d0` is the player's account id (`<platform>-<n>`, formatter
  0x14060d640; platform types BOT/STM/PSN/XBX/OVR-ORG/OVR/DMO). The queue runs only for types 4/5; our players are
  `DMO-`. New `runtime/src/menu/queue_pc.cpp` NOPs the three JAs (0x1401805be, 0x140168669, 0x140180720; log
  "[EVR.QUEUE] matchmaker queue platform gate: 3 of 3 sites open"). Built and installed, NOT tried in game. Check:
  atlas log "matchmaker queue request" on an Arena find; the handler needs `access_token` and `queue_id` (400
  without them).
- 22:23: CRASHED in game. Gate open (3 of 3), login fine, lobby loaded in 0.93 s, then the game died right after
  "Find social lobby 0x042D9CF9CFDDCF76" / "Requesting search for a public session" (social_2.0 is a queueable
  type; only echo_arena has a matchmaker in Atlas's settings). No atlas queue request was made. `evr_queue::Install()`
  is now commented out in runtime_main.cpp and the DLL without it is installed. Next: find where a find with no
  matching queue (or a DMO id) faults on the path 0x140168681 -> 0x1401b9300 -> 0x1401788f0, or try adding a
  social_2.0 matchmaker in Atlas, before turning the gate on again.
- 22:30: crash explained (offline): after its lookup the join wrapper writes `[rbp+0x68]` (0x1401b9485) where rbp is
  the current queue object, with no null check; a find for a queued type with no matchmaker leaves it null. Atlas
  (`atlas.exe` = `atlas.2230.exe`, previous `atlas.2210.exe`) now gives all 7 queued types their own matchmaker
  (`QueuedMatchTypes`, `DefaultMatchmakers`, test `TestDefaultMatchmakersCoverEveryQueuedType`). The runtime gate is
  back on and installed. Rule: never open the gate against an Atlas that doesn't queue all 7 types. NOT tried in game.
- 22:28: STILL CRASHED at the same point (first social lobby find), with all 7 queues in the login settings (r14 log
  confirms). So the null queue object is not (only) the cause. Gate OFF again (`evr_queue::Install()` commented out),
  that DLL installed. The game writes no minidump ("Unable to find MiniDumpWriteDump"); next step is a runtime crash
  logger (vectored exception handler logging the faulting address and stack) to name the fault before trying again.
  Atlas 2230's queue settings are harmless with the gate off (a DMO client ignores them).
- That run's lobby load was 8.7 s again (launched `-windowed -noovr`, no -mp); the 22:16 timing with the stack walk
  removed was 0.94 s. Unexplained, check again.
- 22:40: crash logger added (`include/evr/crashlog.h`, `src/core/crashlog_pc.cpp`, installed first in
  EvrRuntimeStart): a vectored handler logs `[EVR.CRASH] exception ... at <module>+0x.. (VA 0x..)`, the faulting
  access, registers and the unwound stack (max 6 distinct addresses; first-chance faults the game recovers from also
  show). The queue gate is now behind `"queue_gate": true` in `plugins\config.json` (default off). To reproduce:
  set it, launch, let it crash on the first social find, read the `[EVR.CRASH]` lines, set it back. Installed.
- 22:45: QUEUE WORKS (social lobby, my -noovr -windowed -mp run). Crash 22:36 (logger): Join read [0+0x30] from the
  token source 0x140176370 (null without the Oculus platform). Then the queue went to Oculus: its HTTP client base
  URL is hardcoded "https://graph.oculus.com" (0x1416e3858, set via 0x1401f60c0 from 0x140173eed) -> 400 "Invalid
  OAuth 2.0 Access Token". queue_pc.cpp now (1) hooks the base-URL setter and swaps exactly that string for
  apiservice_host from `_local\config.json` (no gate without it), (2) hooks the token source to return a zeroed
  stand-in (empty access_token), (3) opens the 3 platform jumps. Atlas (`atlas.exe` = `atlas.2245.exe`) accepts an
  empty token, keyed "addr:<host>" (test `TestMatchmakerQueueAcceptsEmptyToken`). Result: join_queue + polls, 200 OK,
  estimate 55 -> 35, lobby joined in ~1 s. `queue_gate: true` is now set in the user's plugins\config.json.
  Not yet seen: an Arena find's bar (should read ~01:00), and the game never sends leave_queue after joining the social
  lobby, so the estimator gets no samples from social; it keeps polling there.
- C: was full (0 bytes) at 22:44; `go clean -cache` freed 6.3 GB. Build atlas with `GOCACHE=H:/EVR/.gocache`.
- 22:47 (user run): Arena find joined queue `echo_arena`, Atlas answered 60 then 55 (game log "matchmaker queue
  response ... 200 OK"), but the bar still shows 00:00. So the queue works; the bar's number comes from somewhere else.
  Known: the reply's estimate is stored at queue+0x60 (0x1401c4978) and raises
  delegate_onmatchmakerqueueestimatedwaittimechanged (0x1416e3700) only on change; the dispatcher 0x1401a9f50 has no
  mode check. The bar library 17d77f27d465760b reads an `estimatedwaittime` pin (code at 0x46f6) from the game's
  NetMatchmakerQueueExpression, which I could not locate (RTTI .?AVCR15NetMatchmakerQueueExpression@... at
  0x14203e7f0 has no COL hit by my search). Five more platform checks exist (0x14015b857, 0x140162157, 0x14017d4bd,
  0x14017dbfd: also need mode 2; 0x1401bb67d: mode 2/3, a find path). Suspect the expression needs mode 2/3 or
  reads another field. Next: find the expression's operator (e.g. the vtable via the type descriptor's COL with a
  wider search, or the bar library's 0x46f6 call target), or log the expression's output at run time.
  The social queue keeps polling after the lobby join (never leaves); harmless. `queue_gate` is still on.
- Estimate 00:00: the game got the queue settings (r14 log 22:03:00) but never joined. A second gate before reading
  `matchmaker_queue_mode` (0x140168661 and 0x140180712: `[[netGame+0x910]->+0x28d0]` handle type & 0xF must be 4 or
  5) is closed on our setup. Not forced: the join then uses that object, which may be null. Next: find what
  +0x28d0 is and when it is set.
- Test launches: `echovr.exe -noovr -windowed -mp` (the user asked for -mp).

**Parties (moved back into this session at the user's request)**
- Design: 10-player parties; the leader queues and all matchmake and join together; in 4v4 public Arena 8 play and 2
  spectate. Client: our own Social stand-in so the stock PARTY tab works (code in EVR-Runtime `src/party/*`,
  `tests/party/*`, `social AccountId()`, party lines in CMake and `runtime_main.cpp`; builds, never run).
- Handed back at ~21:35 (details in `H:\EVR\EVR-Runtime\HANDOFF.md`, "Parties on PC"). Written and built, NOT deployed:
  - EVR-Runtime: `runtime/build/evr-runtime.dll` is a party build of the current tree (80 tests pass, 11 canvas skips).
  - Atlas: `HOWTOBUILD/local/atlas.party.exe`: SNS and RPC party size 10, `party/names` RPC, a public Arena/Combat
    party bigger than 4 skips the matchmaker and gets its own lobby (`lobbyCreateForParty`), seated by `partyRolePlan`
    (leader's team, other team, then spectators; `PartyOverflow` reservations join as spectators). New tests pass;
    the full `go test ./server/` was rerun by the main session (see below).
  - Never run in game: whether the PARTY tab leaves "disabled", the callback ABIs, the dispatcher thread, a null
    SendToPeer buffer, and 10 members following the leader. First test needs two accounts and the party DLL + atlas.

**Not deployed / not done**
- Nothing is committed anywhere. Commit only when the user asks; never commit `HOWTOBUILD/` or this file to atlas.
- Early-quit ladder settings (`enable_early_quit_penalty`) stay off locally by the user's choice; `/lockout` works
  without them.


## What EVR-Runtime is

It updates Echo VR on PCVR and Quest in-game, with no third-party app and no APK redownload.

- **Updates:** signed releases from GitHub. Skip / Update is offered in the menu, and downloads go to a loose-folder loader.
- **Menu extras:** our own rewrite of what nevr-runtime offered (CREATE GAME / JOIN VIA CODE cards), plus the FRIENDS tab and our own party tablets.
- **CDN:** cosmetics and lobby posters only.
- **Rule:** no code is copied from nevr-runtime. Everything is remade our own way. The user's own FriendsMenu files are the exception: they are theirs, and only their nevr-specific parts were rewritten.

Game folder layout (`bin\win10`):

- `hid.dll`: the loader.
- `plugins\`:
  - `config.json`, `state.json`
  - `versions\<ver>\` (each holds `evr-runtime.dll`)
  - `content\friends_panel\`
  - `evr-runtime.log`
- `CDN\`

## Done (proven in game on PC)

1. **Signed manifest** (`crates/evr-manifest`). It is an ed25519 envelope checked against pinned keys and a signature threshold, plus schema, channel, expiry, loader ABI, safe paths, and sha256 and size of every file. 5 tests pass.
2. **Updater** (`crates/evr-updater`). It handles check, decide, skip and stage. It boots with pending promotion and rolls back after 2 failed boots. A version becomes `last_good` only once it is marked `ok`. 3 tests pass.
3. **Signing tool** (`crates/evr-sign`). It has two commands, `keygen` and `build`. `build` writes the flat assets and `manifest.signed.json`.
4. **PC loader** (`crates/evr-loader`, builds `hid.dll`):
   - It forwards all 43 HID exports to System32.
   - It patches the exe entry point so `early()` runs before the game. `early()` runs the updater, then loads `evr-runtime.dll` and calls `EvrRuntimeStart`.
   - Setting `dev: true` in `config.json` turns off boot-failure counting.
   - The full chain works end to end: offer, download, verify, stage, relaunch and rollback.
5. **C++ runtime** (`runtime/`; TDM-GCC 10.3 with MinGW Makefiles, static, MinHook):
   - Core: log, memory checks, `HookVA` with a prologue guard, WinHTTP, paths.
   - `Symbol64`: the game's CSymbol64 hash, verified against 100k strings.
   - Resource hook on `AsyncResourceIOCallback` (0x140FA16D0): transforms and overrides by (type, name).
6. **FRIENDS panel, stage 1:**
   - The user's FriendsMenu sources are in `runtime/src/friends/`, repathed to our core through `evr_compat.h`.
   - All 7 menu resource edits are served.
   - The pictures set is mounted with AddPackage (result 0).
   - The panel renders with a header, 5 empty rows with avatar slots, and INVITE FRIENDS. The user confirmed this with a screenshot.
   - UPDATE NEWS and SUPPORT & SOCIAL are hidden.
7. **Atlas:** `_local\config.json` points at the local Atlas: `ws://127.0.0.1:7350/ws?format=evr&token=...`, with publisher_lock `echovrce`. The headset is linked with a Discord 4-digit code, and login works.
8. **Dev loop:** `tools\dev-run.ps1` kills the game, copies both DLLs, relaunches the game (`-noovr -windowed`) and prints the log. A local feed is served with `python -m http.server 8765` from `dev/upload`.
9. **FRIENDS panel, stage 2:** the token is issued, all three event senders are hooked, the roster loads (0 friends on
   the test account) and INVITE FRIENDS enters select mode. Rows, the profile pop-up and avatars are not seen yet: they
   need an account with at least one friend.
10. **CREATE GAME / JOIN VIA CODE** (details below): the cards show, CREATE issues an Atlas invite code, SHARE CODE
    shows it, and JOIN puts the player into the match through the menu's own connecting screen.
11. **In-menu updates** (details below; replaces the desktop MessageBox): the UPDATE card shows above FRIENDS only
    when a release is offered, its panel opens by itself, and SKIP / UPDATE / RESTART NOW work. The user ran
    offer -> UPDATE -> download -> RESTART NOW -> 0.3.0 booted, and SKIP persisted (2026-11-17).

## Early-quit lockout (2026-11-17 20:25, from the EchoRustServer session)

Our own remake of nevr-runtime's lockout support (no code copied; addresses re-read from this echovr.exe, timestamp
0x6452dff6). Files: `runtime/src/earlyquit/lockout_rules.h` (pure decisions), `lockout.h`, `lockout_pc.cpp`, tests
`runtime/tests/earlyquit/test_lockout_rules.cpp` (7, pass; whole suite 51 pass). Installed from `runtime_main.cpp`
after `evr_login::Install`.

- Why: the stock client never shows the LOCKOUT countdown. Its penalty setter (0x1401ae2e0) always writes -1 as the
  countdown end (netGame+0x64828), the penalty expression (0x140d96190) hard-codes "countdown active" to 0, and the
  feature-flag callback (0x1401618b0) stores `flags & 0xdd`, dropping bit 1 (lockout timer, FIND MATCH lockout) and
  bit 5 (EARLY QUIT INFO pages). Atlas sends 0x23 (bits 0, 1, 5).
- What it does: after the setter takes an update (its stamp gate passed), writes the update's expiry (+0x20) as the
  countdown end, sets flags bit 45 (the game clears it at expiry), and re-raises the penalty event
  (0xA2E48B35C7CD078F, read from the game's own word at 0x1416dcdb0, through 0x1401a9fe0). The expression's active
  output follows the seconds left. The mask byte at 0x1401618b9 is patched from 0xdd to 0xff (one byte, not a
  callback replacement). Only Atlas's stamp-and-expiry layout is read; nevr's legacy layout is not supported.
- Proven: deployed into `plugins\versions\0.8.0\evr-runtime.dll` (old one kept as `evr-runtime.dll.pre-earlyquit`);
  the boot log shows `installed setter=1 expression=1 flags=1 redispatch=1`, and the login update was read.
- Not yet seen: a countdown in game. Test with `/lockout` from Discord (global operators only; the user was added to
  Global Operators on the local atlas). Log lines: `[EVR.EARLYQUIT] penalty update ... lockout_s=N` and
  `countdown on (N s left)`.
- **Proven in game (20:26):** `/lockout` showed LOCKOUT NOTICE with the running timer; level 0 cleared it.
- **Notice OK fix (built 20:34, NOT deployed; the game must be closed to swap the DLL):** the tablet's ReturnToHome
  (script `scripts\18000621255c6ea5.dll`, node `dfb343f6` at RVA 0x8f60) goes home only when feature bit 5 is off;
  with it on it goes to a notice (`b46d4b72` = lockoutcountdownactive: true -> `181010cc` LOCKOUT NOTICE, false ->
  `6a1e8fcb` EARLY QUIT NOTICE). Read from the DLL's next-node switch; the nevr doc had the two notice targets swapped.
  So OK (`right_button_press`, key 0x3375a9c5ccdcc06a, seen in the event log) always came back to the notice. Bit 5
  stays on (it drives scoreboard loyalty and early-quit labels); instead the node's select (`cmove rax,rcx` at
  +0x5a) is swapped for `mov rax,rcx; nop` unless a notice is pending. Pending: set when an update starts a lockout
  or raises the early-quit count; cleared by OK or INFO on the notice (event listener, before the game handles the
  click). Applied every frame against whatever load of the library is current. Tests: 3 more (54 pass).
- **Notice OK proven (20:41):** `/lockout` -> LOCKOUT NOTICE -> OK went home (`notice dismissed (OK)`).
- **Unwanted EARLY QUIT page in the main menu (fix built 20:5x, NOT deployed):** the main menu library
  `c18bafab7b6faa62` shows `earlyquit_quit_notice_page` when feature bit 5 AND `showearlyquitwarning` (flags bit 46)
  are set (read from its node at 0x18000692a: bit 5 via the feature-flag expression, the other input bound to the
  penalty expression's `showearlyquitwarning`). After a failed lobby join (no game servers running, nothing charged
  by Atlas, count still 0) the page appeared, so the client sets bit 46 itself; the setter is not found (the flags
  object tests bits through a virtual call, e.g. echovr.exe 0x1413e87de `mov edx,0x2e; call [rax+0x18]`, so a byte
  scan cannot tell a setter apart). Fix: the frame callback keeps bit 46 only while Atlas has reported a new early
  quit (an update whose early-quit count rose sets it, after the stock setter cleared it); a bit 46 the client set
  on its own is cleared and logged ("set by the client without an early quit from Atlas: cleared"), and the page's
  Continue clearing it ends the report ("acknowledged"). The log line gives the moment the client sets it, if the
  real setter is wanted later. Tests: 55 pass.
- **Loyalty page "0/10 GAMES, QUIT -- / COMPLETE --":** correct for the account (atlas has 0 completed matches). The
  atlas side had a bug: the loyalty tier was never re-derived when matches completed. Fixed in atlas (see
  EchoRustServer HANDOFF 3f).
- Atlas locally has `matchmaking.enable_early_quit_penalty` off, so the lockout is not re-sent at login and real early
  quits are not counted; `/lockout` sends its update directly regardless.

## Started (partly built)

- **UI text writer:** `evr::PostUiText(actor, item, text)` is in use (it calls `SetItemText` at 0x14037D470,
  `runtime/src/core/ui_text_pc.cpp`), and `evr::OnUiTextSet` filters the game's own writes (hooked). Every menu
  canvas shares one pool.
- **Release workflow** (`.github/workflows/release.yml`): the draft is in place. The signing step and the Quest build are TODO.
- **Quest files** (`runtime/src/quest/...`): the user's sources were copied in but not adapted.

## Where we are now (2026-11-17, night)

Login works. The client's `_local\config.json` has the user's own `discordid` and `password`; never print them.

Dev settings: `plugins\config.json` has `"dev": true` and `"log_events": 6000`. The original file is backed up in the
Claude scratchpad. `log_events` > 0 turns on all the dev logs (`[EVR.EVENT] seen`, `[EVR.ACTOR]`, and the full
wizard click lines). Set it back to 0 for normal play and before a release.

### FRIENDS panel, stage 2: working in game

- Events: our own SendComponentEvent hook (`include/evr/events.h`, `src/core/events_pc.cpp`) on the three senders,
  all `(space, const SComponentEvent*, u32 flags)`: `0x14050FB60` (one space), `0x14050FCD0` (all spaces),
  `0x14050FED0` (loaded spaces). SComponentEvent is 0x28 bytes: +0 symbol, +8 `*(space+0x58)`, +0x10 sender word
  `0x0000FFFFFFFF0000|actorIndex`, +0x18 key, +0x20 ~0. Real call sites pass flags = 1.
- Friends from Atlas (`src/social/`): the token from `POST /evr/runtime/token`, the roster from `GET /v2/friend`.
  `CallRpc(id, json)` is a generic `/v2/rpc/<id>?unwrap` call that returns Atlas's refusal message as `error`.
- **Party invite:** the atlas parties + cosmetics session built `POST /v2/rpc/party/invite?unwrap {"user_id"}`
  (uncommitted, in `HOWTOBUILD\local\atlas.new.exe`, which the user swaps in). The runtime already sends exactly this.
  Its refusals are `not_in_game`, `not_in_party` (no SNS party made yet) and `target_offline`; the profile pop-up still
  shows "INVITES SOON" for any of them.

### Actor enable / disable hook (dev aid)

`include/evr/actors.h`, `src/core/actors_pc.cpp`. `Enable(space, ident, u8 reasons)` at `0x1404EDA50`, `Disable` at
`0x1404ECD40` (the thunks at `0x1404EDA40` / `0x1404ECD30` pass reasons = 1, as scripts do). The per-actor disable
mask is a byte at `[space+0x378]+index`; 0 means on. Exposes `SetActorEnabled` and `ActorIndex`. Logs `[EVR.ACTOR]`
while `log_events` > 0.

### CREATE GAME / JOIN VIA CODE: working in game (user confirmed)

`src/menu/`, our own code. nevr-runtime was read for understanding only; nothing was copied.

1. **The cards.** The card actors (`ff5375e5a4dee29d` create, `097b785350a61c5f` join) and their tiles are stock, but
   the stock mnu_master page resource (`CR15UIPage2CR`, name `0xAC360E41E4EDE056`) has no page elements for them.
   - `menu_page.h` (pure) decodes the page format and adds both elements (sprite `tile_create` / `tile_join`, text,
     tip) to **every page that holds PLAY**: pages 24, 26 and 27. Page 24 alone draws nothing.
   - `menu_slots.h` (pure) swaps the poses of PLAY (`a3d3ef315cb999db`) and JOIN in the level's `CTransformCR`, so the
     menu reads PLAY, JOIN VIA CODE, TUTORIALS, CREATE GAME (the user's choice).
2. **The wizard's signal.** The wizard calls no service; its only output is a click-metric JSON line passed to the
   remote-log submit `0x140113960 (line, length, ...)` with `"panel_type":"deep_linking"`. `invite_pc.cpp` hooks it:
   - `create_game_review_settings` / `create_invite` -> Atlas `invite/create`
     `{"experience":"social","region":"default","expires_s":N}`. The code goes into the wizard's code fields (item
     `35e290123dfa9c72` on actors `a9bd0cb4e6f2004c`, `e28a9b96434eeff4`, `fab58d7fa959be3b`), EXPIRES (actor
     `0ec8e16986ef88c8`, item `d38c12d22d3552eb`) shows local time, and the code is copied to the clipboard.
   - `create_game_summary` / `join` -> joins the created match.
   - `join_via_code` / `join` (`join_code`) -> Atlas `invite/resolve {"code"}`, then the same join. **Not tried yet.**
3. **SHARE CODE.** The INVITE LINK button (`98be8277516da28c`) opened a page pointing at a dead link. We write its title
   "SHARE CODE", one line on how to use the code, the code and the expiry (page actor `c3f9f167b2a06043`). CLOSE
   (`evt_close_link_clicked`) brings back the summary, which writes `<notset>` again, so we re-write the code for 90
   frames afterwards.
4. **Joining** (our reading of `BeginMultiplayer` at `0x1400FDA70`; game object static `0x1420A0478`):
   - Stage the lobby GUID at +0x8540 (Windows GUID layout of the match id's uuid part) and team `0xFFFF` at +0x8560.
     Refuse when `(+0x8520 & 0xF) && [+0x8528]`, or the id at +0x8530 is not all zero.
   - Send the home page (`05ce113632359ce3`) the menu's own PLAY: `evt_card_clicked`, key `35ec861316abbb34`. The menu
     shows its connecting page at once, and BeginMultiplayer takes the staged lobby instead of searching.
   - If the stage is still there after 90 frames, call `BeginMultiplayerLobby` (`0x1400FDDD0`) directly.
   - Confirmed: log `the menu's PLAY took the staged lobby`; Atlas logged `LobbyJoinSessionRequest` and
     `Player joining the match`.
5. Atlas refused create with `no_history` until the account had pinged the servers once (pressing PLAY did it).

### Added 2026-11-17 late night (built, NOT tried in game)

- **`evr_runtime` login object** (`src/login/`). The game's login (`0x14017EF10`) fills a CJson and hands it to the
  login-service send `0x14060C370 (service, CJson*)`; that call returns to `0x14017F048`. We hook the send and, only
  for that return address, add `evr_runtime|version/build/commit/platform/channel` (string setter `0x1405FDB30`) and
  `evr_runtime|social` = 0 (integer setter `0x1405FD4F0`). The `a|b` nested path is assumed from the game's own
  `incident_categories[%llu]|id`; check that Atlas's "Login client" line now shows `runtime: evr`. Log line:
  `[EVR.LOGIN] declared evr_runtime ...`. Build/commit come from `git describe` at configure time ("dev" with no
  commits); channel from `plugins\config.json` `"channel"` (default stable). Social stays 0 until the SNS party
  messages are handled.
- **Party invite refusals** in the profile pop-up: `PartyInviteLabel` maps `not_in_game` -> JOIN A GAME FIRST,
  `not_in_party` -> MAKE A PARTY FIRST, `target_offline` -> FRIEND IS OFFLINE, 404 -> INVITES SOON, else TRY AGAIN.
  `InviteToParty` now goes through `CallRpc` and returns its reply.
- **Region:** create calls `invite/regions` and maps the wizard's label to a row's `code` or `location` (case, space
  and punctuation ignored; exact first, then contained), else `default`. The create log shows `region="US WEST" (code)`.
- **REGENERATE:** any deep_linking click whose panel or event name contains `regenerate` revokes the held code
  (`invite/revoke {code}`) and creates a new one with the last wizard settings. The real metric names are a guess:
  confirm with `log_events` on (the `wizard click` line).
- **newunlocks dev probe** (`src/login/unlocks_probe_pc.cpp`, only while `log_events` > 0, lines `[EVR.UNLOCKS]`):
  logs the four client paths that touch newunlocks and the cached server profile. The 2026-11-17 19:13 run showed the
  227 notifications came from `SR15NetNewUnlocks` on lobby join. The cause was EchoRustServer replaying a captured
  blob (`data/new_unlocks.hex`); the atlas session removed that send. It also replays a captured
  `SNSRefreshProfileFromServer` blob, which the client merges into its cached server profile. Remove the probe or keep
  it dev-only before a release.
- **Server-muted red icon: not started.** The `mute/match` contract is known
  (`{match_id, enforced, muted:[{user_id, evr_id, display_name, expires_at, allow_private}]}`), but where the in-match
  player list draws the muted icon has not been found in the exe yet; that reverse-engineering comes first.

### AtlasCDN (started 2026-11-17 evening; built, NOT tried in game)

User's design: Atlas runs a CDN of new cosmetic items and lobby posters, per guild. Uploads are admin-only, and a guild
can allow another guild's assets (e.g. Echo VR Lounge allows EML's tags); the atlas panel shows each asset with a
preview image and description. Atlas signs what it serves; new cosmetics are real new catalog items; PC first, then
Quest. The atlas session (local_2148e307) owns the server side.

- `src/cdn/cdn_index.h` (pure, shared with Quest, 4 tests): the signed index (`{"index","sigs"}`, Ed25519 over the
  exact index bytes), entries `{id, kind poster|cosmetic, platform pc|quest|"", type, name, sha256, size, asset,
  title}`, files up to 256 MiB.
- `src/cdn/cdn_pc.cpp`: every 10 min GET `<apiservice_host>/evr/cdn/index` (Bearer, per guild), falling back to the
  static `/evr/cdn/index.signed.json` that Atlas serves from `EVR_CDN_ROOT` today. It verifies the signature against
  keys compiled in from `keys/cdn_pinned.txt` (DEV now; ATLAS once Atlas has its key), refuses a lower serial than the
  last accepted one per guild (`plugins\cdn\state.json`), checks each file's size and sha256, caches it in
  `plugins\cdn\files`, and serves it through `RegisterResourceTransform`. `plugins\config.json` `"cdn_base"`
  overrides the base URL.
- `evr-sign cdn --key dev/dev.key --label DEV --spec cdn.json --serial N --out <atlas cdn root>` writes the same layout.
- Resource hook fix: transforms now also run on buffer 1 (texture payloads); before, a texture's pixels could not be
  replaced.
- Monocypher 4.0.2 (FetchContent) for Ed25519, BCrypt for SHA-256.
- Lobby posters: one texture array of four, `lobby_poster_array_4k_emi` 0xa240a2bc051b2f23 (2k variant
  0xa240a4bc051b2f23); descriptor type 4a4c32c49300b8a0, payload beac1969cb7b8861; about 130 MiB. (Names read from
  nevr-runtime's symbol table, facts only.) Composing a guild's posters into the array is an open design point.
- Next: one lobby run with `plugins\dump` to capture the stock poster array, build a DEV-signed test set, then new
  catalog items (reverse-engineering the customization item list and loadout), then Quest.
- `plugins\dump` (dev, in resources_pc.cpp marked EVR_TMP_DUMP) now also dumps buffer 1. Delete the folder when done.

### In-menu updates (UPDATE card and panel): working in game (user confirmed)

- **Loader** (`crates/evr-loader`): no dialog any more. `run()` checks the feed once and hands the result to an
  `evr_updater::Session` (`crates/evr-updater/src/session.rs`, 3 tests). The verified offer never leaves the loader;
  staging, signatures, hashes and rollback are unchanged in `Updater`. C exports (listed in `build.rs`'s `.def`):
  `EvrUpdateStatus(buf, cap) -> len` (JSON: state checking|none|offer|downloading|staged|failed, version, title,
  notes, files, bytes, relaunch, skipped, done, total, error), `EvrUpdateStart` (blocking; the runtime calls it on a
  worker), `EvrUpdateSkip`, `EvrUpdateRelaunch` (spawns echovr.exe with the same arguments, then
  `TerminateProcess`, since a normal exit from a worker thread runs every DLL detach under the game), and
  `EvrUpdateBootOk`. The Quest loader must export the same names.
- **Boot ok:** the runtime calls `EvrUpdateBootOk` once the main menu is up. Before this, nothing called `boot_ok`
  outside dev mode, so every non-dev boot counted as failed.
- **Card** (`runtime/src/updates/updates_level.h`, pure, shared with Quest, 3 tests): the stock UPDATE NEWS card
  (`27dfdb284b22a843`), which the friends edits hide, is placed again above the FRIENDS panel at (-3.6, 1.31, 4.4)
  with the panel's rotation. Lessons: the card is **drawn at pointer mesh x transform scale**, and with a transform
  scale below 1 the pointer no longer hits it. So the scale stays 1 and the mesh is 60% of stock (2.1 x 1.05). The
  caption item is `text`. The card actor is enabled only while there is an offer (`evr::SetActorEnabled`).
- **Panel** (`updates_panel.h` pure texts and actions, 7 tests; `updates_pc.cpp` glue): the stock news pop-up
  `777cf8ceec9bfd21` (items `headertext`, `bodytext1` (one wrapped area, 127 chars), `lefttext`, `righttext`). The
  card's click reaches the home page as `fb75d76107e450d8` from relay actor `08324e714b4a21aa`, key
  `6cfc99d2a9bda0df`. We send that same event (new `evr::SendComponentEvent`) about 3 s after the menu first shows, so
  an update the player has not skipped opens the panel by itself. Left (stock LEARN MORE, `evt_left_btn_clicked`) is
  SKIP / LATER: it is rewritten into `evt_right_btn_clicked`, so the link never opens and the panel closes. Right
  (stock CONTINUE, `evt_right_btn_clicked`) is UPDATE -> DOWNLOADING n% -> RESTART NOW, and it is swallowed while it
  has work to do, so the panel stays open.
- **Stock texts:** the pop-up writes its own header, body and button labels on every opening, and "Open the
  hyperlink" as the LEARN MORE tooltip. New `evr::OnUiTextSet` filter: `SetItemText` (0x14037D470) is now hooked, and
  the updates filter swaps those stock strings for ours as they are written (so they never flash) and blanks the
  tooltip while our panel is open. Our own writes call the original directly.
- **Dev loop:** sign a newer version (`evr-sign build ... --version 0.N.0`) into `dev\upload`, then
  `tools\dev-run.ps1 -Version <installed>`. dev-run copies the runtime into `versions\<Version>`, and the loader runs
  `state.json`'s `installed` version, so pass the installed one or the old DLL keeps running. In `-noovr -windowed`
  the desktop mouse drives the menu pointer, so you can click through it.
- **Not done:** the card picture and the panel picture are still the stock art. Quest: the logic headers are ready,
  but the Quest loader exports, the relaunch intent and the hooks backend are not. (The "different picture for a
  moment" report was a mistake, per the user: ignore it.)

### UPDATE art, swapped from the server (designed 2026-11-17; nothing built yet)

The user wants the card's and the panel's pictures served from the server, not baked into the DLL. Found (one menu
boot with `plugins\dump`; texture class `b3ebe9e0bf0eb81f`, descriptor type `4a4c32c49300b8a0` = Make(class,
"Win10"), payload type `beac1969cb7b8861` = Make(class, "Win10GPU"), both checked with the CSymbol64 port):

| Texture | Name | Stock format | Shows |
|---|---|---|---|
| UPDATE card | `86300ac728482baf` | 2048 x 1024, BC7 (DXGI 99), 1 mip; payload 2,097,300 bytes | "UPDATE NEWS" art with four players |
| News pop-up picture (most likely; confirm) | `065104dd7f7388f1` | 1920 x 1180, BC7, 1 mip; payload 2,265,748 bytes | ECHO VR robot, "Check out the Official Mission Logs" |

**Recommended route: the AtlasCDN, with no new client code.** The runtime's CDN client (`src/cdn/`) already serves
any signed index entry `(type, name)` when the game reads that resource. Buffer 0 matches the descriptor type, and
buffer 1 matches the payload type. So an entry pair per texture swaps it:
- payload: `type beac1969cb7b8861`, `name 86300ac728482baf`, a DDS file;
- descriptor: `type 4a4c32c49300b8a0`, same name, 256 bytes. It is only needed if the size or format differs from
  stock. A one-mip B8G8R8A8 texture of any size works with `friends_package.h`'s `Dds()` + `TextureDescriptor()`
  layout. Keep the 2:1 aspect for the card.
- Quest: the same names, with Quest types `e2efe7289d5985b8` / `489bb35d53ca50e9` (248-byte descriptor, raw ASTC 8x8
  payload), as `platform: "quest"` entries.

**What Atlas needs to do (atlas session, local_2148e307):**
1. A way for an admin to upload the UPDATE art (a PNG). It is global, not per guild, so it goes in every guild's
   index (or a global section the client also reads). Kind: a new `"ui"` kind, or `poster`. The client ignores
   `kind`.
2. Convert the PNG at upload to the texture files: PC = DDS (DX10 header, B8G8R8A8 or BC7) + the 256-byte
   descriptor; Quest = ASTC 8x8 + the 248-byte descriptor. Then sign them into the index with the other entries.
   Alternative: `evr-sign cdn` gains a `--png` input and does the conversion offline, and Atlas just hosts the result.
3. Swap DEV for the ATLAS key in `keys/cdn_pinned.txt` once Atlas has its key (already on the CDN list).

**Client follow-ups (this repo):**
- Timing: the menu's textures load about 1.5 s after the CDN worker starts (log: CDN `serving` at +0.2 s, menu
  resources at +1.8 s). A cached file (`plugins\cdn\files`) is ready in time. A first-ever download of a 2 MiB file may
  miss the first menu load and only show on the next boot. If that matters, the CDN worker should load the cached
  index synchronously at Start, before the first refresh (CDN session's files).
- Tie the art to the offer: today the CDN art would show whenever the card shows, which is fine because the card is
  only enabled during an offer. A per-release image (the signed update feed's `changelog.images`) would instead need
  the loader to prefetch images at check time (now only fetched during staging) plus a PNG decoder (none vendored;
  `miniz_oxide` is in Cargo.lock). Not recommended unless per-release pictures are wanted.
- Confirm the pop-up picture is `065104dd7f7388f1`: serve a solid-colour DDS under that name and open the panel.
- `plugins\dump` is still present in the game folder (about 1,500 files per boot); delete it when the CDN poster
  capture is done.

### Next

1. **JOIN VIA CODE with a typed code**: wired but not tried. Look for `[EVR.INVITE] join code_len=5 -> match ...`.
2. Show refusals in the UI with friendly text. Join: `invalid`, `expired`, `closed`, `denied`, `rate` (only logged
   now). Create: `no_history` ("press PLAY once first"), `limit`, `rate` (shown as `ERROR: <token>` now).
3. Check in game that the INVITE LINK button label really reads SHARE CODE (its text item id was a guess).
4. **Region and mode:** `Server_region` ("US WEST") is ignored and `"default"` is sent; map the wizard's labels to
   Atlas's region codes. `game_type` is always sent as `social`. The `Password` field is ignored (Atlas invites have none).
5. REGENERATE on the current-code page: `invite/revoke`, then `invite/create`.
6. `g_menuSpace` is the last space that sent an event from the home page; re-check it after coming back from a match.
7. Party: once `atlas.new.exe` is swapped in, test invites, map the refusal tokens in the profile pop-up, then build
   our own party tablets (stage 3). Notification clearing is with the atlas session.
8. Unit tests for `menu_page.h` and `menu_slots.h` (pure, easy to test with the stock page bytes).
9. Decide whether the `[EVR.ACTOR]` hook stays (dev only) or goes.
10. Long term: device auth (`device/auth/*`) with a stored refresh token instead of the password token route.

## Still to do after that

- UPDATE card and panel art from the server through the AtlasCDN (see "UPDATE art, swapped from the server"; needs
  Atlas's upload + conversion first).
- Networked "update available" notice through Atlas, and an `evr_runtime` login declaration.
- CDN cosmetics and lobby posters.
- Re-verify file hashes at every boot (known security gap).
- Release signing in GitHub Actions.
- Quest port (sentinel and GOT hooks) and the APK version scheme. The menu cards need the same page and transform edits
  there (the Quest page is `mnu_master_lowspec`).

## Key references

- echovr.exe sha256 `b6d08277e5846900c81004b64b298df6acba834b69700a640b758bda94a52043`. All addresses above are for this build. Every hook checks its prologue first.
- Dev signing key: `dev/dev.key` (gitignored). Its public key is in `keys/pinned.txt`.
- Build the runtime with `cmake -S runtime -B runtime/build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release`, then `cmake --build runtime/build -j8`.
- Build the loader with `cargo build --release -p evr-loader`.

### Echo wording and the matchmaking bar (2026-11-17 21:00, built, not deployed)

- `src/menu/wording.h` / `wording_pc.cpp`: an `OnUiTextSet` filter rewording stock texts. First entry: the party tab's
  "You have no Oculus Friends." (library 30b4ca0fb0a1ee02, .rdata RVA 0x3eb18, copied out on each use until the NUL)
  -> "You have no Echo Friends.". Tests in `tests/menu/test_wording.cpp`. Not yet seen in game: if the party tab's
  text skips the hooked setter, patch the .rdata string in place instead.
- The blank FIND MATCH bar was Find Match pressed during a running lockout; Atlas now refuses that find (see the
  EchoRustServer HANDOFF 3h). The bar library 17d77f27d465760b reads feature bit 1 in two bool nodes (RVA 0x251f0 and
  0x25750: `(input || ctx[+0x68]->+0xe2) && bit1`).
- Parties: "Parties are currently disabled." (30b4ca0fb0a1ee02 .rdata 0x3f180, used at 0x180011e50) is the stock PARTY
  tab with no platform Social object. nevr-runtime fills that in with a social facade (`src/runtime/patch/social_facade.cpp`,
  `src/runtime/compat/social_party.h`); ours must be our own code.
- 21:15: the FIND MATCH top bar was still missing with no lockout running. Cause: feature bit 1, which the stock
  client drops and we keep, sends two branch nodes in 17d77f27d465760b (RVA 0x11eb0, 0x12680) down their other pin.
  `ApplyBar` in `lockout_pc.cpp` turns only their CALLs into XOR EAX,EAX (stock behaviour); bit 1 stays for the
  other ~10 libraries that read it. Log: `find-match bar library at ...: 2 of 2 bit-1 nodes set to stock`.
  Installed as 0.8.0's DLL (previous kept as `evr-runtime.2055.dll`); not yet seen in game.
- 21:25: the main menu's EARLY QUIT page shows while a lockout countdown runs (stock: page condition = bit 5 and a
  second pin, and our warning gate logged nothing, so bit 46 was not set). Expected for a lockout, unlike the
  no-lockout case fixed earlier. The actor caller log first named HID.DLL (the loader's frame hook is on the stack):
  now only modules whose path contains "scripts" count. That build is in `runtime/build`, NOT installed (the game was
  running); copy it to `plugins\versions\0.8.0\evr-runtime.dll` with the game closed.
- 21:30: the main menu's EARLY QUIT page is now shown only while Atlas has reported a new early quit this session
  (hidden during a moderator /lockout): `ApplyMenuPage` in `lockout_pc.cpp` swaps one aligned 8-byte word at
  c18bafab7b6faa62 RVA 0x6958 (`kMenuPage*` in `lockout_rules.h`, tests added; 82 pass). Built, NOT installed: the
  build tree also holds the party session's unfinished `src/party` code. Install once that is safe to load.
- 21:35: installed a PARTY-FREE build (copy of the tree in the EchoRustServer session's scratchpad, `src/party/party_pc.cpp`
  and the party test left out of CMake, `evr_party::Install()` commented out; 62 tests pass, no `EVR.PARTY` strings).
  It has the EARLY QUIT page gate and the script-caller actor log. Previous DLL kept as `evr-runtime.2120.dll`.
  Do not install `runtime/build` until the party code has been run once.

## Parties on PC (2026-11-17, built, NOT tested in game)

The goal: the stock tablet PARTY tab works on PC (create, invite, accept, leave, kick, promote, member list). A party holds up to 10 players. A party of 10 queueing public Arena or Combat lands in one match: 8 on the teams, 2 spectators.

### Client: `runtime/src/party/`

- **`party_rules.h`** holds the pure logic, tested by `tests/party/test_party_rules.cpp` (19 tests; the whole `evr_tests` passes, 80 pass and 11 skipped):
  - SHA-1 and UUIDv5. A player's UUID is v5(nil, `OVR-ORG-<account id>`), which matches Atlas's test vector.
  - Builders for the standard (0x28), targeted (0x30) and data-update payloads.
  - The `Party` model. Actions return the requests to send; `Feed(symbol, bytes)` applies Atlas's replies and queues events. `SymbolsAreAtlasTokens` checks the constants against `Symbol64`.
- **`party_pc.cpp`** holds the hooks and our own Social object: 0xBA0 bytes, 75 slots plus 10 logging guard slots.
  - **Social accessor** `0x1406169C0`. Its one argument is the platform module, and its only caller is `CR15NetGame::Initialize` at `0x1401740b1`. When the stock accessor returns null (always on PC), we return our object.
  - **Incoming dispatcher** `0x140F85480`. This is TcpBroadcaster `HandlePeer(this, symbol, peer, data, size)`; on its no-listener path it logs and returns nothing useful.
    - LoginSuccess (`0xa5acc1a90d0cce47`) records the broadcaster and the login peer.
    - SNS party replies are fed to the model and not passed to the game.
    - A LoginSuccess from a different broadcaster or peer drops the party, because Atlas leaves the party when a session closes.
  - **Sending** happens from `OnFrame` through the broadcaster's vtable +0xA8, `SendToPeer(this, peer, symbol, item, size, nullptr, 0)`.
    - `SendToPeer` is at `0x140F8A9C0`. The concrete vtable is `0x141cd1130` (SClientData). Both are checked before use.
    - The arguments, from the disassembly: rdx is the peer, r8 the symbol, r9 the item, then itemSize, buffer and bufferSize on the stack.
  - **CJson functions** (their prologues are checked):
    - load `0x1405F0BD0` (json, text, len) returns 0 on success.
    - clear `0x1405ECE60`.
    - serialize `0x1405F1DC0` (json, block[0x40], 0, ""). The text is at block+0 and its length at +0x30. Call blockReset `0x1400D4E50` when [+0x1C]&6, then blockDestroy `0x1400D2760`.
  - **Object fields:**
    - +0x08: the 15 callback delegates of 0x20 bytes each. A call is `proxy@+0x18(instance@+0, &method@+8, args…)`.
    - +0x1F0: the party CJson. +0x200/+0x204: the local and total member counts.
    - +0x248: pointer to 10 member CJson objects of 16 bytes. +0x250: the member cap (10).
    - +0x260 lobby uuid, +0x270 matchType, +0x278 team, +0x27A lobbyType.
    - +0x27C flags: bit0 party data dirty, bit1 host wants joinable, bit2 creating, bit3 joining, bit4 offline.
    - +0x2A8 room id, +0x2B0 owner index, +0x2B4 join policy (3).
  - **Callback indices:** 0 Created, 1 Joined, 2 JoinFailed(u32), 3 Updated, 4 HostChanged, 5 Left, 6 Kicked, 7 InviteAccepted (a gate checked before any join), 9 MemberJoined(idx), 10 MemberUpdated(idx), 11 MemberLeft(id, name), 14 InviteReceived(idx).
  - **Slots:** the order is the one in the session notes and in `BuildObject()`.
    - Member 0 is always the local player.
    - Friends come from the existing Atlas roster (`evr_social::Friends()`).
    - SendInvite and slot 39 map a friend id to a Nakama user id. Outside a party they first create one, then call Atlas `party/invite` on a worker.
    - Names come from the new Atlas RPC `party/names`; an unknown name shows as "PLAYER".
    - Our own account id comes from the `discordid` in the game's login config (`evr_social::AccountId()`, never logged).
  - **Reset (slot 12) keeps the party, on purpose.** The game calls Reset and then SetLocalUser whenever its social-disabled byte (netGame+0x647E9) returns to 0. Bit 1 of that byte is set at `0x14015a13a` (and 4 similar sites) when a u16 state equals 4, and cleared in matchmaking code (`0x14016204a`, `0x1401b84b8`). So Reset can come around matches. It clears the object's fields only, and the next Update fills them again. Leave is sent only from the Leave slots.
- **Login still declares `social=0`.** Atlas sends party data to any client that has sent an SNS party request (`ReadsPartyData`). Level 1 would also turn on SNS friend-presence and recently-met pushes, and nothing here handles those.

### Atlas (uncommitted; built as `HOWTOBUILD\local\atlas.party.exe`, not deployed)

- **Party size 10.**
  - New constant `SNSPartyMaxSize = 10`, used by `snsPartyCreateRequest`.
  - `PartyMaxDefaultSize` is 10 (it was 4).
- **New RPC `party/names`** (`evr_runtime_rpc_party_names.go`). It takes `{"ids":[…]}` (at most 32) and returns `{"names":{id: display name, else username}}`, found by `users.custom_id`.
- **Oversized parties skip the matchmaker** (`partySkipsMatchmaker`). A public Arena or Combat party bigger than a team gets a new lobby at once: `lobbyCreateForParty` calls `newLobby`, then `joinPartyEntrants`.
- **Seating in `MatchJoinAttempt`** (`partyRolePlan`, `evr_match_party_roles.go`):
  - A public Arena or Combat leader with reservations is seated by the plan: the leader's team, then the other team, then spectators. Each role is checked on its own.
  - Reservations take their planned role. The stands' reservations carry `PartyOverflow`, and consuming one seats the joiner as a spectator (any other reservation's spectator role is still refused).
  - The tests cover a 10-party joining 4+4+2, and a refusal when it does not fit. The full `go test ./server/` result is below.

### Not tested in game

- Whether the PARTY tab leaves "Parties are currently disabled." with the object in place. That message may also read the social-disabled byte or the Ready slot (Ready is 0 outside a party).
- The callback ABIs, in particular MemberLeft(id, name) and the InviteAccepted gate's return.
- Which thread the dispatcher runs on: the model is behind a mutex either way.
- Whether `SendToPeer` with a null buffer is fine.
- The members-follow path for 10 players: the members follow the leader from party data (FollowParty), and their reservations are in the new match.
- Atlas's lock semantics: a locked party queues invite joins for approval. The host's flag bit1 (set at reset) keeps it unlocked.
- 21:30 state: installed DLL = party-free 21:26 build (EARLY QUIT page gate + caller log + bar nodes). Read back from
  the running game: c18bafab+0x6958 holds the "hide" bytes and 17d77f27+0x11eb4 the XOR EAX,EAX, yet the main menu
  EARLY QUIT card still shows during a /lockout, so that node is not the card's condition. The caller field of the
  actor log was empty (no script-library frame on the walked stack). Both bugs are open; details in the EchoRustServer
  HANDOFF section 0.
- 21:40: installed party-free build with (a) the actor log's caller field listing up to 6 frames from any module
  (`by echovr.exe+0x… < …`), and (b) a FIND MATCH workaround: after a lockout was shown, if bar actor
  20207787fbccf88d goes off within 250 ms of going on, the penalty event is raised again on the next frame
  (`[EVR.EARLYQUIT] find-match bar switched off right after it came on: penalty event raised`). Untested.
  Previous DLL kept as `evr-runtime.2126.dll`.
- 21:45 (user): both bugs still open, left for the next agent: the main-menu EARLY QUIT card during a /lockout, and
  the FIND MATCH bar after a lockout. The re-raise workaround fired (21:35:53) and did not bring the bar back. The bar
  actors are toggled by engine code called from echovr.exe+0x1d3742 (VA 0x1401d3742), not by a script. Details and
  next steps: EchoRustServer HANDOFF section 0.

## Appendix A: atlas and EchoRustServer handoff (copied 2026-11-17 21:45)

Status on 2026-11-17. Nothing in this file has been committed. **Do not commit this file to atlas** (atlas's
AGENTS.md forbids handoff documents in that repo). It sits in EchoRustServer because the work started here.

Repos involved:

| Repo | Path | State |
| --- | --- | --- |
| EchoRustServer (Rust game server + launcher) | `J:\EchoVR-Tools-Launcher\EchoRustServer` | uncommitted changes |
| atlas (EchoTools nakama fork, Go) | `J:\EchoVR-Tools-Launcher\atlas` | uncommitted changes |
| EVR-Runtime (new client runtime, another session) | `H:\EVR\EVR-Runtime` | owned by the "Echo VR runtime update system" session |
| EchoRelay (reference only) | `J:\EchoVR-Tools-Launcher\EchoRelay` | read only |

### 0. Current state (2026-11-17 21:30) — read this first

**Running**
- Atlas: `HOWTOBUILD/local/atlas.exe` = `atlas.2130.exe` (PID 16176 since 21:22). Older builds kept as `atlas.2059.exe`,
  `atlas.2037.exe`, `atlas.2011.exe`, `atlas.1944.exe`; their logs as `logs/atlas.<time>.stdout.log`.
- Rust game servers: `dist/windows/echo-rust-server.exe` (20:07 build, `server_mute`), 8 of 8 registered.
- Game: Echo VR PC with EVR-Runtime `plugins\versions\0.8.0\evr-runtime.dll` = a **party-free** build from 21:26
  (made from a copy of the runtime tree in this session's scratchpad with `src/party` left out). Previous DLLs kept as
  `evr-runtime.2120.dll`, `.2115`, `.2055`, `.2034`, `.pre-earlyquit`. **Do not install `runtime/build/evr-runtime.dll`**:
  it contains the party code, which has never run in the game.
- The user is a Global Operator in the local Atlas DB (system group "Global Operators").

**Working (seen in game)**
- `/lockout` (Discord, member autocomplete or username/EVR ID/Discord ID/account ID): LOCKOUT NOTICE with working OK,
  countdown bar on tablet and main menu, and the countdown now also arrives at login after a rejoin.
- Atlas refuses public Arena/Combat finds during a moderator lockout ("You are locked out of matchmaking for …"; the
  client shows KICKED FROM LOBBY GROUP).
- EARLY QUIT INFO loyalty values, server `/mute-player`, "Echo Friends" wording (built in; party tab not re-checked).

**Open bugs (EVR-Runtime, early-quit area)**
1. **FIND MATCH bar after a lockout.** Once a lockout has been shown in a lobby visit (cleared or run out), Find Match
   enables bar actors #32/#31/#30 (20207787fbccf88d / 9ada32d27410ed7b / f4411ba1efc9b76d) and ~35 ms later, right
   after `evt_ar_tablet_enable_started` (bbe776aa91c346e0, sender #16, key b9aee8d7a6daf176), they are disabled. A good
   find gets the bar's own `delegate_onactorenabled` (0d70b6bd637bb91c) first. Not caused by feature bit 1 (the two
   bit-1 nodes in 17d77f27d465760b are already stock in memory). The actor log's caller field (`by <lib>+0x…`) came out
   empty in the 21:26 run: the stack walk finds no frame inside a script library, so a different way to name the
   disabler is needed (e.g. log the return address into echovr.exe and map it, or hook the script's actor-disable
   node). Repro: `/lockout` yourself, clear it, press Find Match in the same lobby.
2. **Main menu EARLY QUIT card during a /lockout.** The user wants it hidden for moderator lockouts. The patch at
   c18bafab7b6faa62 RVA 0x6958 (condition of `earlyquit_quit_notice_page`) is applied in memory (read back from the
   running game at 21:28) but the card still shows, so that node is not what draws this card. Next: find the card's
   own actor/condition (likely another node reading lockoutcountdownactive), or hide it from Atlas's side.

**Status at 21:45, per the user: BOTH early-quit bugs are still open; the next agent should fix them.**
- **EARLY QUIT card still shows on the main menu during a /lockout** (screenshot 21:27). The installed build's gate on
  `earlyquit_quit_notice_page` (c18bafab7b6faa62 RVA 0x6958) is applied ("EARLY QUIT page node found" at 21:33:40, bytes
  read back from memory), so this card is drawn by something else. Find the card's actor and what enables it while
  lockoutcountdownactive is true; hide it unless Atlas reported an early quit (`g_atlasReportedQuit` in lockout_pc.cpp).
- **Lockout/FIND MATCH bar still doesn't show when queueing after a lockout.** The 21:40 workaround (re-raise the
  penalty event when bar actor #32 bounces) fired at 21:35:53.349 but the bar did not come back, so it does not work;
  remove or replace it. New evidence from the caller log: the bar actors are enabled AND disabled by engine code,
  not by a script library: `enable` by echovr.exe+0x4edece and `disable` by echovr.exe+0x4ed17e (the Enable/Disable
  bodies), both called from **echovr.exe+0x1d3742** (VA 0x1401d3742), which is called from +0x51931c < +0x517984 <
  +0x50be59 (the game loop). Next: disassemble around 0x1401d3742 (likely the AR tablet / tablet-enable component's
  per-child enable pass that reapplies a stored visibility state), find the state it reads for #30–#32 and what
  the lockout path left in it, and reset that state when the lockout ends.

**Parties (moved back into this session at the user's request)**
- Design: 10-player parties; the leader queues and all matchmake and join together; in 4v4 public Arena 8 play and 2
  spectate. Client: our own Social stand-in so the stock PARTY tab works (code in EVR-Runtime `src/party/*`,
  `tests/party/*`, `social AccountId()`, party lines in CMake and `runtime_main.cpp`; builds, never run).
- Handed back at ~21:35 (details in `H:\EVR\EVR-Runtime\HANDOFF.md`, "Parties on PC"). Written and built, NOT deployed:
  - EVR-Runtime: `runtime/build/evr-runtime.dll` is a party build of the current tree (80 tests pass, 11 canvas skips).
  - Atlas: `HOWTOBUILD/local/atlas.party.exe`: SNS and RPC party size 10, `party/names` RPC, a public Arena/Combat
    party bigger than 4 skips the matchmaker and gets its own lobby (`lobbyCreateForParty`), seated by `partyRolePlan`
    (leader's team, other team, then spectators; `PartyOverflow` reservations join as spectators). New tests pass;
    the full `go test ./server/` was rerun by the main session (see below).
  - Never run in game: whether the PARTY tab leaves "disabled", the callback ABIs, the dispatcher thread, a null
    SendToPeer buffer, and 10 members following the leader. First test needs two accounts and the party DLL + atlas.

**Not deployed / not done**
- Nothing is committed anywhere. Commit only when the user asks; never commit `HOWTOBUILD/` or this file to atlas.
- Early-quit ladder settings (`enable_early_quit_penalty`) stay off locally by the user's choice; `/lockout` works
  without them.

### 1. Done

#### EchoRustServer

- **Payload HUD and private combat** (`src/engine/combat.rs`, `msg.rs`, `session.rs`; track data in
  `src/engine/data/combat_{fission,gauss}_track_vars.txt` from `tools/gen_track_vars.py`).
  - Private combat waits for both teams to ready up.
  - Payload maps play two halves: the teams swap, and the first attack's distance is the target for the second.
  - Untested in game. agent.md has a section on it.
- **Arena stats to nakama.** At match end `session.rs` sends a `UserServerProfileUpdateRequest` for every
  blue/orange player (`send_arena_profile_updates`, `arena_profile_delta`).
- **Loadout feature flag.** `src/upstream.rs` appends `features=save_loadout` to the backend URL
  (`with_features`), so atlas knows this server saves exact loadouts.
- 117 tests pass. agent.md now has a section on the arena stats and `save_loadout` ("Arena stats to nakama, `save_loadout` feature").

#### atlas

- **Cosmetics not fully saving.**
  - Atlas now skips the client's lossy `item_equipped` remote log for servers that registered `save_loadout`
    (`evr_runtime_event_remotelogset.go`, constant in `evr_pipeline_gameserver_loadout.go`).
  - `LoadoutEquipItem` no longer resets `decal_body` on every equip (`evr_profile_cache.go`).
  - Items tagged restricted or blocked are still stripped from players who don't own them. That is atlas's own
    rule.
- **Stats not working.**
  - Atlas accepts arena stats from non-native servers through `UserServerProfileUpdateRequest`
    (`evr_pipeline_login.go`, `runtime_event_server_profile_update.go`).
  - Private arena and combat matches return quietly instead of "unknown mode".
  - Skill ratings for arena are not updated through this path.
- **EVR-Runtime alongside nevr-runtime and the stock game** (`server/evr/login_request.go`,
  `evr_session_parameters.go`).
  - New `evr_runtime` login object: version, build, commit, platform, channel, social, plugins.
  - The `nevr_*` fields are still read; if both are present, `evr_runtime` wins.
  - The stock game (neither) works as before.
  - `RuntimeKind`, `RuntimeVersion`, `RuntimeBuild` and `RuntimePlugins` serve all three. The "Login client" log
    line gains `runtime` and `runtime_platform`.
  - The game-server protocol (`/ws/nevr`, nevr-api protobuf) and the "nevr" database names are unchanged on
    purpose.
- **Tests.**
  - New: `server/evr_echors_profile_test.go`, `server/evr/login_request_runtime_test.go`.
  - `go build` and `go vet` are clean.
  - The full suite has three failures that are not from these changes:
    - `TestMatchStart_SuccessfulStartCommitsTheLabel` and
      `TestSyncJournalAndProfileWithRetry_KeepsLocalEditOfSharedRecord` fail on repeat runs even without the
      changes.
    - `TestKC1_PollFollowPartyLeader_RefusesPrivateSocialLobby` waits on a timer and passes on its own.

#### Coordination with the EVR-Runtime session

- It was told the login contract:
  - the `evr_runtime` object;
  - `social: 1` only once it handles the SNS party, friend and recently-met messages (tablet parties need
    every member at level 1 or higher);
  - refresh the auth token with `refresh_token` and `expires_in`;
  - use its own HMD serial, not nevr's `nEVR-Wine`.
- It chose the existing SNS party path, so atlas gets no `evr_party_*` RPCs for now.
- It has a stock PC client logging in to the local atlas, and its friends panel shows in the main menu.

#### Local atlas test stack (built and running)

All files are under `J:\EchoVR-Tools-Launcher\atlas\HOWTOBUILD\local\`. `HOWTOBUILD/local/` is in atlas's
`.git/info/exclude`.

| Piece | Where | Notes |
| --- | --- | --- |
| atlas binary | `atlas.exe` | `go build` of the working tree |
| config | `data/nakama.yml` | generated throwaway keys plus the throwaway bot token; Mongo off |
| Postgres 18 + Redis 8 | WSL Ubuntu at `H:\WSL\Ubuntu` | reinstalled; reached from Windows on 127.0.0.1:5432 and :6379 |
| siteproxy | `siteproxy.exe` on :4280 (admin 127.0.0.1:4281) | `data/siteproxy.yaml`; maps `/login /config /matching /transaction /serverdb` onto atlas `/ws?format=evr` |
| host account | `data/host.json` | Discord 800101527305846855, guild 1094260352700653769, host role "Server Hoster" 1572295578082222141, generated password |
| game-server config | `data/gameserver-config.json` | launcher-style config.json for the local atlas |
| logs | `logs/atlas.log`, `logs/siteproxy.log`, `logs/rust-server.log` | |

- **Discord.** The throwaway bot is "Atlas" (app 1572294220494938273) in "he_is_the_cat's server", with the
  Server Members intent on. Reset its token when local testing is done, since it was pasted into chat.
- **Group setting.** The guild group's `roles.server_host` is set to the Server Hoster role.
- **Status endpoint.** The stock client's service-status request is `GET /status/services,news` on 7350
  directly. The siteproxy doesn't serve it, so `apiservice_host` points at `http://192.168.1.157:7350/`.
- **Spark secret.** The Spark app's client secret (app 1094259991013228704) was pasted into chat and needs
  resetting in the Discord portal.

#### atlas: EVR-Runtime REST token (added 2026-11-17, late evening)

- New `server/evr_runtime_token_http.go` (+ `_test.go`, 3 tests pass) and one registration line in
  `server/evr_runtime.go` (next to the service-status route).
- `POST /evr/runtime/token {"discord_id","password"}` checks the password exactly like `session_ws.go`'s
  discordid+password login (bcrypt, disabled accounts refused, password cut to 32), is limited to 6 tries a minute per
  Discord ID, and returns the device-auth token pair (`mintDeviceAuthTokenPair`). No server key or HTTP key needed.
- EVR-Runtime uses it to read the friend list (`/v2/friend`) and, later, party RPCs with a Bearer token. Long term this
  should become the device-auth flow with a stored refresh token.
- Running since 2026-11-17 17:59 (swapped in together with the party/cosmetics build; see below).
- Seen while reading: `RegisterBeforeAuthenticateCustom` is **not** restricted in `evr_runtime_api_perms.go` (commented
  out), so anyone with the socket server key can get a session for any Discord ID through
  `/v2/account/authenticate/custom`. Worth checking for production.
- Party: atlas's `party/*` RPCs are the website's parties; there is no in-game invite. The "Atlas: working parties +
  cosmetics fixes" session owns that; EVR-Runtime calls `POST /v2/rpc/party/invite?unwrap {"user_id"}`.

#### atlas: parties for stock clients, and cosmetics slots (2026-11-17, night)

Uncommitted, in the atlas working tree. `go build ./...` and the scoped `go vet` are clean. **Running locally**
since 17:59 (PID 18144 at the time; previous build kept as `HOWTOBUILD/local/atlas.prev.exe`); all 128 game
servers re-registered. Atlas now logs to `logs/atlas.stdout.log` (`logs/atlas.log` is the old run's).

- **Parties.** The gate was not in the SNS handlers (create/join/invite/kick/leave already serve stock clients). It was
  that atlas sent `SNSPartyDataNotify` only to clients with social level >= 1, and then refused the tablet party at
  matchmaking (`tabletMembersFollow`, `evr_lobby_tablet.go`) because a member that gets no party data is never
  moved to the leader's lobby by the game's FollowParty.
  - New rule: a client that **sends any SNS party request** reads party data from then on
    (`SessionParameters.ReadsPartyData`, `markSNSPartyClient` hooked in `ProcessRequest` next to
    `applyTabletPartyGroup`). Declared social level still counts as before, so nevr-runtime and EVR-Runtime
    with `social >= 1` are unchanged.
  - Both gates use it: the data relay (`partyMembers`, `evr_pipeline_party_data.go`) and `tabletMembersFollow`.
    A party of stock clients, or stock + runtime, now matchmakes as a tablet party.
  - Logged once per session at Info: "Client sent an SNS party request without a declared social level".
  - Tests: `server/evr_lobby_tablet_stock_test.go` (7). The DB-backed party handler tests skip without `TEST_DB_URL`.
- **In-game invite over REST.** New RPC `party/invite` (`server/evr_runtime_rpc_party_invite.go`, + 2 tests),
  asked for by the EVR-Runtime friends-panel session: `POST /v2/rpc/party/invite?unwrap {"user_id"}` with the
  player's Bearer token sends the same `SNSPartyInviteNotify` as the tablet's invite (shared `snsPartyInvite` in
  `evr_pipeline_party.go`), from the caller's game session's SNS party. Refuses with FailedPrecondition
  `not_in_game`, `not_in_party` or `target_offline`. The storage-backed website `party/*` RPCs are separate and
  unchanged.
- **Cosmetics.** Three lossy paths found and fixed:
  1. **The skip for Rust/nevr servers never fired for split-connection clients.** The remote-log equip skip looked
     up the match by the session that sent the remote log, which is the client's *login* connection. Clients play
     on a separate lobby connection, so no match was found and the lossy `item_equipped` equip was applied on
     top of the server's exact save. Now it checks the login session's lobby session too
     (`remoteLogEquipSavedByServer`, `evr_runtime_event_remotelogset.go`).
  2. **`decalborder` and `decalback` were dropped from every GameServerSaveLoadout** (Rust legacy JSON and nevr
     protobuf). Their symbols are not in atlas's symbol table, so the slot came back as hex and was skipped. Slots
     are now resolved against the loadout's own slot names (`loadoutSlotName`, `evr_pipeline_gameserver_loadout.go`).
     Unowned items in those slots are still stripped (to empty, their default).
  3. **Stock servers: a decal border equip failed** as "unknown category". `LoadoutEquipItem` now has `decalborder`.
  - Tests: `server/evr_loadout_slots_test.go` (8), including all 22 slots surviving a save, a one-slot save and the
    login-time sanitize on both server paths. The slot test was checked to fail against the old lookup.
  - **Not fixable on stock servers without slot data:** the client's `item_equipped` remote log names the item,
    never the slot. So an emote fills both `emote` and `secondemote`, a decal both `decal` and `decal_body`, a
    pattern both pattern slots, a tint `tint` and `tint_body` (alignment tints also their alignment slot). Two
    different emotes, or different heraldry and body decals, cannot be kept on a stock server. Rust and nevr
    servers save the exact slots.

#### /mute-player: server voice mute (2026-11-17, late night)

Uncommitted. **Not in the running atlas** (that build is from 17:59) and not in the running launcher. The Rust
release binary was rebuilt at 20:07 (`target/release/echo-rust-server.exe`); atlas has not been rebuilt.

- **What it does.** A guild enforcer (or global operator) runs `/mute-player user duration [reason]
  [allow_private_matches]`. The mute is per guild, like other enforcement, and is enforced by the game server,
  which stops relaying that player's voice to everyone. Only servers that register the `server_mute` feature
  (the Rust server, after this change) can do it. A stock server is never sent the message, so a mute does
  nothing there. The bot's reply says which case applied.
  - **Limit:** the duration is required, at most **30 days** (`ServerMuteMaxDuration`). `0` lifts the mute.
  - **allow_private_matches:** the player can still speak in private matches (`LobbyType == PrivateLobby`).
  - The command is logged to the guild's audit channel, as `/kick-player` is.
- **Saved to the database.** Storage collection `ServerMutes`, key `journal`, one object per user, private (no
  client read or write). It keeps the last 50 records: id, guild, issuer, reason, created, expires,
  allow_private, lifted at/by. A new mute in a guild replaces the active one there.
- **How it reaches the server.** A new atlas message `ERGameServerMuteEntrants`, symbol `0x7777777777770C00`,
  null-terminated JSON `{"entrant_ids":["<uuid>"],"muted":true}`. It is sent:
  - live, to the match the player is in when the mute is issued or lifted (this guild's matches only, so guild
    isolation holds);
  - on every join, after the accept (`lobbyEntrantConnected` → `muteEntrantsOnJoin`), because entrant ids are new
    for each join.
- **atlas files:** `server/evr/gameserver_mute_entrants.go` (registered in `core_packet.go`,
  `core_packet_types.go`, `core_hash_lookup.go`); `server/evr_server_mute.go` (journal, apply);
  `server/evr_discord_appbot_mute.go` (command logic); the command definition and handler in
  `evr_discord_appbot.go`; the permission case in `evr_discord_appbot_handlers.go`; the join hook in
  `evr_pipeline_lobby.go`.
  - Tests: `server/evr_server_mute_test.go` (9 tests), passing. They cover the journal, the duration limit, the
    private option, the wire format, the live mute and lift, stock servers and other guilds being skipped, the
    join-time mute, and the RPC below.
- **Red muted icon in game.** A server can't draw it for a stock client. Instead, a new RPC `mute/match`
  (`server/evr_runtime_rpc_server_mute.go`) returns the server-muted players in the caller's match:
  `{"match_id","enforced":bool,"muted":[{"user_id","evr_id","display_name","expires_at","allow_private"}]}`.
  EVR-Runtime would call it and draw the base muted icon in red by those names. **The EVR-Runtime session has
  not been told yet.**
- **EchoRustServer (compiled and tested 2026-11-17 20:07; 120 tests pass):**
  - `src/upstream.rs`: `FEATURES` is now `"save_loadout,server_mute"`. Both bridges (nakama and ServerDB) pass
    `0x7777_7777_7777_0C00` on to the engine as a text frame (`mute_text` / `mute_texts`).
  - `src/engine/mod.rs`: the engine reads that text frame (`on_mute`, `MuteEntrants`).
  - `src/engine/session.rs`: a `muted` entrant set (`set_muted`), and `on_mailbox` drops VOIP from a muted peer.
  - Tests: `nakama_url_gets_the_save_loadout_feature` expects `save_loadout,server_mute`; new
    `server_mute_tests` in `session.rs` (a muted peer's VOIP reaches nobody, they still hear others, a lift relays
    again, a mute sent before the join applies on join) and `server_mute_frames_reach_the_engine_as_json` in
    `upstream.rs`.
- **Known limits.** A mute that expires mid-match stays in force on that server until the match ends (or a
  moderator runs `/mute-player … 0`). The Discord command list has to be re-registered with Discord for
  `/mute-player` to appear; atlas does that at bot start.

### 2. Started, not finished

- **More than 10 game servers can't register (in production).** Locally it doesn't happen: 128 of 128 register
  (section 3). The cause is something only production has; see Next steps, item 1.
- **/mute-player.** Atlas and Rust sides done and tested, neither deployed. EVR-Runtime red icon not started, and
  that session has not been told the `mute/match` contract (no other session was running at 20:07).
- **Party tablets.** Atlas side done (see "parties for stock clients" above). Not yet checked in game, and atlas
  cannot see whether a pure stock client sends SNS party requests at all (stock party code went through the Oculus
  platform, pnsovr). If it sends none, nothing changes for it; see Next steps, item 3.

### 3. Result of the local registration test (17:11–17:15)

- After setting the password again, **all 16 game servers registered**, then **all 40** on a second run. There
  were no warnings or errors in `atlas.log` or `rust-server.log`, and no bridge closed.
- Atlas's code has no per-host or per-server cap (searched), and neither does the cat-tools siteproxy.
- **Conclusion:** the 10-server limit is not in atlas or the Rust bridge. It comes from something production has
  and this setup doesn't. Candidates, most likely first:
  1. **Per-IP limit in production's front proxy.** A connection or rate limit per client IP (nginx `limit_conn`,
     Cloudflare, etc.) on the `serverdb` sockets. Each game server holds one socket open, so the 11th would be
     refused at the upgrade.
  2. **UDP validation over the internet.** Atlas pings the external IP 3 times with a 500 ms timeout. Locally
     that's the LAN.
  3. **Discord REST limiter.** It's saturated only when error DMs are flowing, which needs failures first.
- **Confirmed with the real launcher** (`dist/windows/echo-rust-server.exe` with 128 servers, log
  `dist/windows/logs/server-1794936006.log`): **128 of 128 registered**, 0 bridges closed. The launcher config
  that works is `atlas/HOWTOBUILD/local/data/gameserver-config.json`.
- **Gotcha seen on the way:** a game-*client* config, with `serverdb_host = ws://…:7350/ws?format=evr&token=<key>`
  and no `discordid`/`password`, makes every game server fail with "unauthenticated session, rejecting". Game
  servers need the host's `discordid` and `password` in `serverdb_host`.

### Next steps

1. **Find the production cause of the 10 limit.**
   - Run the launcher against production with 12 or more servers and read the 11th server's line in
     `dist/windows/logs/server-*.log`. An HTTP status or close at connect means production's front proxy limits
     sockets per IP; a "not accepted" after connecting means atlas.
   - Ask whoever runs production for their proxy config (nginx `limit_conn` / `limit_req`, Cloudflare rules) and
     atlas's log around the refusal.
   - Optional: to check that atlas itself behaves under internet-like probing, register from another machine
     against this PC's LAN address (192.168.1.157:4280).
2. **Test the cosmetics and stats fixes end to end on the local stack.** The running atlas (17:59) has the token
   endpoint, the party/cosmetics changes and `party/invite`. Logs: `HOWTOBUILD/local/logs/atlas.stdout.log`.
   - On a **Rust server**: set every slot to a non-default item, including `decal_body`, decal border, both emotes
     and both tints, then relog. All should come back. `atlas.log` should show no `item_equipped` equip for that
     player (the skip now fires through the lobby session).
   - On a **stock server** (no `save_loadout`): same, and expect the couplings listed above (emote/secondemote etc.).
     Decal border should now save.
   - Try equipping an item the account does not own (a VRML tag): it must come back as the default after relog.
   - Finish an arena public match and check the arena leaderboards fill.
   - Note: the Rust server sends arena stats for every match; **atlas** ignores private arena/combat matches on
     purpose, so only public matches fill the boards.
3. **Party tablets, in game with two clients.** Needs two game clients (two accounts) on the local atlas.
   - Stock + stock, stock + EVR-Runtime, EVR-Runtime + EVR-Runtime: create a party from the tablet, invite, accept,
     kick, leave.
   - Leader finds a social lobby: the member should follow. Leader queues arena: both should land in the same
     match, the member without pressing anything.
   - Watch `atlas.log` for "without a declared social level" (the client spoke SNS party) and "Tablet party is the
     lobby party". If a stock client never logs the first line, it sends no SNS party messages and stock
     parties need client-side work instead.
   - EVR-Runtime's friends-panel INVITE: try it once the runtime calls `party/invite` (below). The caller's game
     client must already be in an SNS party, or the RPC answers `not_in_party`.
4. **Finish /mute-player.**
   - ~~EchoRustServer: tests, features test, VOIP-drop test~~ Done 2026-11-17 20:07 (120 pass).
   - Send EVR-Runtime the `mute/match` contract so it can draw the red muted icon.
   - Rebuild atlas (`HOWTOBUILD/local/atlas.new.exe`). The Rust release binary is built; the launcher's
     `dist/windows/echo-rust-server.exe` is not replaced. Restart only when the user asks.
   - In game: mute a player on a Rust server and check that nobody hears them. Check that `0` lifts it, that
     `allow_private_matches` works in a private match, and that the mute comes back after a rejoin.
   - ~~Write agent.md notes~~ Done 2026-11-17.
5. **Commit when the user asks.**
   - EchoRustServer: payload/private combat, arena stats, `save_loadout`.
   - atlas: cosmetics, stats, EVR-Runtime login, EVR-Runtime token endpoint, stock-client parties, loadout slots,
     /mute-player, tests.
   - EchoRustServer also: server mute (`server_mute`).
   - Never commit `HOWTOBUILD/` or this file to atlas.
6. **Clean up when done.**
   - Reset the throwaway bot's token and the Spark app's client secret in the Discord portal.
   - Stop atlas, siteproxy and the WSL keep-alive.
   - Optionally `wsl --unregister Ubuntu` (it lives on H:).

### 3b. State at 2026-11-17 evening

- Stack is running: atlas.exe, siteproxy.exe, WSL (Postgres/Redis), and the user's launcher (echo-rust-server.exe).
- The test client (H:\EVReady-at-dawn-echo-arena, EVR-Runtime loaded) logs in to the local atlas as
  `he_is_the_cat` (DMO-3296391650685316405). Its `_local\config.json` now carries the user's own
  `discordid`/`password` in the login and serverdb URLs, which fixed "account requires password authentication".
  Note: atlas.log records that query string in clear; treat the log as sensitive.
- That login reports `runtime: ""`: EVR-Runtime does not send the `evr_runtime` login object yet.
- EVR-Runtime's friends panel (rows, clicks, INVITE, avatars) moved to its own session; see H:\EVR\EVR-Runtime\HANDOFF.md.
- Re-checked: Rust `cargo test --release` 117 pass; atlas `go build ./...` clean; `server/evr` and the
  profile/loadout tests in `server` pass.
- Next atlas session's scope (user, 2026-11-17): **working parties** and **cosmetic fixes for both the Rust game
  servers and stock (native) game servers**.

### 3f. Early-quit lockout (2026-11-17 20:25)

- Atlas already has the whole server side (penalty ladder, `/lockout`, `SNSEarlyQuitUpdateNotification` with the
  expiry at +0x20, feature flags 0x23). Early quits are charged only in public arena, from clients' post-match logs,
  so Rust servers need nothing new.
- The missing piece was the client: remade in EVR-Runtime (`runtime/src/earlyquit/`); see H:\EVR\EVR-Runtime\HANDOFF.md.
  Deployed into the game's 0.8.0 folder; hooks install.
- The user's account (he_is_the_cat, c41027c9-a251-4f27-aa70-c00663cdea0b) was added to the "Global Operators" system
  group in the local database (group 96b71419-1bf9-4acd-8e25-9615d4522755, member state 2), so `/lockout` works.
- Still off locally: `matchmaking.enable_early_quit_penalty` (service settings, storage collection "Global") and the
  guild's `enforce_early_quit_penalty` group metadata. Without them the lockout is not re-sent at login and leaving
  a match early charges nothing.

- **Loyalty fix in atlas (20:34, built as `atlas.new.exe`, NOT running):** `SteadyPlayerLevel` (the loyalty tier) was
  only re-derived by the moderator reset RPC, so it never rose with completed matches. Now `applyLadderPenalty`
  re-derives it on every early quit, and both completion paths (`evr_match.go` MatchLoop, post-match remote log)
  call `resolveSteadyLevel` and push an `SNSEarlyQuitUpdateNotification` (`sendLoyaltyUpdate`, skipped in silent
  mode) so the tablet updates without a relog. Tests: `server/evr_earlyquit_loyalty_test.go` (2); the 47 early-quit
  tests pass; `go vet` clean.
- **`/lockout` player picker (20:36, in `atlas.new.exe`, NOT running):** the `player` option is now text with
  autocomplete listing guild members ("Nick (@username)", value = Discord ID), like `/kick-player`'s picker, and still
  takes a typed username, EVR ID (`DMO-…`, any case), Discord ID or mention, or account UUID
  (`server/evr_discord_appbot_lockout.go`, tests in `_test.go`). The option's shape changed, so Discord's client
  may need a reload (Ctrl+R) after atlas re-registers commands.
- `/mute-player` was registered (global commands, 42 incl. mute-player); Discord's client cache hid it until reload.

### 3g. Restart at 2026-11-17 20:37

- Atlas restarted on the build with the loyalty fix and the `/lockout` member autocomplete (PID 21356; previous
  binary kept as `atlas.2011.exe`, its log as `logs/atlas.2011.stdout.log`). Startup clean, 42 commands registered.
- The game was restarted with the EVR-Runtime DLL that has the notice fix; all hooks installed and the tablet
  library's notice node was found (`[EVR.EARLYQUIT] tablet library at ...: notice node found`).
- The launcher's game servers had been stopped (log ends 20:30:59 "— stopped —") before the restart; press Start in
  the launcher. Seen in that run: `server mute ... muted=true changed=1` at 20:29 (the mute reached the Rust server).

### 3e. Restart at 2026-11-17 20:11

- Atlas restarted from the new build (PID 18724, `atlas.exe` = the 20:09 `atlas.new.exe`; the other session's 19:44
  binary is kept as `atlas.1944.exe`). Startup clean, `mute/match` registered, 42 slash commands re-registered with
  Discord. Logs to `logs/atlas.stdout.log` (this overwrote the 17:59–18:40 run's log).
- `dist/windows/echo-rust-server.exe` is now the 20:07 build with `server_mute`; the 19:14 one is kept as
  `echo-rust-server.1914.exe`. Started from the launcher at 20:12: 8 of 8 game servers registered, and atlas logged
  `server_mute` for all 8. Ready for the in-game mute test (Next steps item 4).

### 3d. State at 2026-11-17 20:10

- **Atlas is not running**, and neither is the launcher. Only siteproxy (since 17:03) and WSL (Postgres/Redis) are up.
  Another session ran debug atlas builds after 18:40 (`logs/atlas.debug{,2,3}.stdout.log`, the last ending 20:01)
  and replaced `HOWTOBUILD/local/atlas.exe` at 19:44. That binary's contents were not checked.
- `HOWTOBUILD/local/atlas.new.exe` (20:09) is a fresh `go build` of the whole atlas working tree, including
  /mute-player. The mute, loadout-slot, stock-tablet, party-invite and runtime-token tests in `./server` pass.
- `target/release/echo-rust-server.exe` (20:07) has `server_mute`. To use it, copy it over the launcher's
  `dist/windows/echo-rust-server.exe` while the launcher is stopped.
- To test /mute-player: start atlas from `atlas.new.exe`, start the launcher with the new Rust binary, and run
  through Next steps item 4.

### 3c. State at 2026-11-17 night: EVR-Runtime private matches through atlas invites

All details are in H:\EVR\EVR-Runtime\HANDOFF.md. Nothing is committed.

- EVR-Runtime now shows CREATE GAME and JOIN VIA CODE on the main menu. It turns the wizard's clicks into atlas RPCs
  through `/v2/rpc/<id>?unwrap` with the runtime token:
  - `invite/create {experience:"social", region:"default", expires_s}` -> `{code, expires_at, match_id}`;
  - `invite/resolve {code}` -> `{match_id, mode, level}`.
- Proven in game: codes were issued (MAK6M, DQMSF, NPN4B), and JOIN put the player into the match. atlas logged
  `LobbyJoinSessionRequest` and "Player joining the match".
- atlas refuses `invite/create` with `no_history` until the account has latency history. Only matchmaking ping
  replies write it, so a fresh account must press PLAY once first. Consider seeding history at login, or a softer
  check for `experience:"social"`.
- Not tried yet: resolving a typed code (`invite/resolve`), and `invite/revoke` (REGENERATE).
- The wizard's region ("US WEST") and password are not sent. Mapping the region needs the label -> atlas region code
  list (`invite/regions`).
- From the same test run: loadout saving works, but **notification clearing does not**. That was forwarded to the
  atlas parties + cosmetics session.
- `party/invite` errors (`not_in_game`, `not_in_party`, `target_offline`) are not yet shown in EVR-Runtime's profile
  pop-up.

### 4. How we got here (the earlier failure)

1. **The Rust server runs 16 embedded game servers against the local atlas**, through the proxy.
   - Command: `run_rust.py` in the session scratchpad. Its arguments are the launcher's: `--backend echorelay`,
     `--upstream <serverdb_host>`, `--login-url <loginservice_host>`, `--bind 127.0.0.1:7790`,
     `--udp-port 7100`, `--max-instances 16`, `--min-idle 16`, `--lan-ip 192.168.1.157`.
   - No game launch is needed.
2. **Every registration failed with "Invalid credentials".** `/reset-password` was run from the host's Discord
   account at 17:05:04, which clears the account's password and email (`evr_discord_appbot.go:1857`). The
   generated password in `data/host.json` was set at about 17:02.
3. **Next:**
   - Set the password again (bcrypt of `host.json`'s password plus a placeholder email on the user row).
   - Restart the Rust server.
   - Watch how many of the 16 register, then read `atlas.log` around the 11th registration for the limit.
4. **Don't use `/reset-password`** on the host account while testing. Use a separate Discord account for game
   clients if a password login is needed there.

### Background processes started from the session

- **WSL keep-alive:** `wsl -d Ubuntu -u root -- ... sleep infinity`. Without it WSL idles out and Postgres goes
  down.
- **Running:** `atlas.exe --config data/nakama.yml` and `siteproxy.exe -config data/siteproxy.yaml`.
- **Stopped:** the session's own echo-rust-server test run. The user's launcher now runs the game servers.
- **To restart the stack after a reboot:**
  1. Start WSL with Postgres and Redis.
  2. Start `atlas.exe --config data/nakama.yml` in `atlas/HOWTOBUILD/local`.
  3. Start `siteproxy.exe -config data/siteproxy.yaml` in the same folder.
  4. Start the launcher with `gameserver-config.json`.
- **If registrations fail with "Invalid credentials",** someone ran `/reset-password` on the host account. Set
  the password again from `data/host.json`: bcrypt it into `users.password`, and set `users.email` to
  `<user id>@echonakama.invalid`.

#### 3h. 21:00: matchmaking during a lockout, Echo wording, parties (built, NOT deployed)

- Blank FIND MATCH bar (no time, no cancel): the user had run `/lockout` again at 20:43:59 (120 s) and pressed Find
  Match at 20:44:06 while still locked out. The client showed the lockout bar with matchmaking state underneath, and
  Atlas still matched them: its lockout refusal only covered the ladder (`enable_early_quit_penalty`, off locally) and
  one test user. Fix in atlas `server/evr_lobby_find.go`: a running moderator lockout (`ModeratorPenaltyUntil`) refuses
  Arena/Combat public finds with "You are locked out of matchmaking for <time>", whatever the settings
  (`moderatorLockoutLeft` in `evr_earlyquit.go`, test in `evr_earlyquit_loyalty_test.go`). Built as
  `HOWTOBUILD/local/atlas.2100.exe`; swap it in for atlas.exe on the next restart.
- "You have no Oculus Friends." -> "You have no Echo Friends.": EVR-Runtime `src/menu/wording.h` / `wording_pc.cpp`
  (an `OnUiTextSet` filter). Built, 58 tests pass, not deployed (with the bit-46 fix).
- "Parties are currently disabled.": the stock PARTY tab needs the platform Social object that the Oculus plugin
  supplied on PC. Atlas already speaks the SNS party protocol (`evr_pipeline_party.go`, "tablet party"); the client
  side is missing. The user wants 10-player parties: the leader queues, all 10 matchmake and join together, 8 play
  4v4 and 2 spectate. Not started.

#### 3i. Restart at 2026-11-17 20:59

- Atlas is now the 3h build (`atlas.exe` = `atlas.2100.exe`, PID 22160; previous kept as `atlas.2037.exe`, its log as
  `logs/atlas.2037.stdout.log`). Startup clean, 42 commands; the Rust server's 8 game servers reconnected by themselves.
- `plugins\versions\0.8.0\evr-runtime.dll` is the 20:55 build (early-quit warning fix + Echo wording); previous kept
  as `evr-runtime.2034.dll`. The game was not running, so it picks this up when next launched.

#### 3j. 21:20: lockout after a rejoin, the bar after a lockout

- A player who rejoined during a `/lockout` saw no countdown and got KICKED FROM LOBBY GROUP on Find Match: Atlas sent
  the early-quit messages at login only with `enable_early_quit_penalty` on. Now `loginSendsEarlyQuit` (evr_earlyquit.go)
  also sends them while a moderator lockout runs (test in `evr_earlyquit_loyalty_test.go`). Built as
  `HOWTOBUILD/local/atlas.2130.exe`, not running yet.
- The FIND MATCH bar after any lockout (cleared or run out), in the same lobby visit: Find Match enables bar actors
  20207787fbccf88d/9ada32d27410ed7b/f4411ba1efc9b76d (#32/#31/#30), then `evt_ar_tablet_enable_started` fires and they
  are disabled ~35 ms later. A find with no lockout seen keeps them. Cause not found yet; the runtime's actor log now
  names the script library and offset that enables/disables each actor (`... by <lib>.dll+0x...`), installed in
  0.8.0 (previous kept as `evr-runtime.2115.dll`). Next: reproduce (lockout, clear, Find Match) and read the disabler.
- 21:22: Atlas restarted on `atlas.2130.exe` (PID 16176; previous kept as `atlas.2059.exe`, log as
  `logs/atlas.2059.stdout.log`). Clean startup, 42 commands, 8 game servers reconnected.
- 21:40: full `go test ./server/` with the party changes: one failure, `TestMatchStart_SuccessfulStartCommitsTheLabel`
  ("Started() false"), fails on every run and is not party code (MatchStart sets StartTime = now and `Started()` needs
  `time.Now().After(StartTime)`; Windows clock resolution makes them equal). All else passes.
- Also `TestSyncJournalAndProfileWithRetry_KeepsLocalEditOfSharedRecord` (evr_suspension_profile_occ_test.go:203) is
  flaky: it failed once and passed once when run on its own, and failed in the party session's full run. That's
  suspension/profile code, not party code.

### 2026-11-17 22:57 — FIND MATCH estimate: cause found
- The bar's time is NetMatchmakerQueueExpression (0x140d9bfe0) -> getter 0x140182100 (queue+0x60). The getter returns -1
  unless NetGame state [netGame+0x448] == 3 (menu lobby) and the key [netGame+0x6a0] is in the queue map ([+0x910]+0x50).
- Diagnostic hook (menu/queue_pc.cpp, logs on change) showed: state=5 (in game: finds start inside the social lobby),
  key present, 7 queues -> -1 -> 00:00. Atlas answered echo_arena 15/10/5.
- Fix: JNE after `cmp [rdx+0x448],3` at 0x140182121 NOPed (queue_gate). Awaiting in-game test. The diagnostic hook can go
  once confirmed. Backup before the hook: evr-runtime.2300.dll.
- 22:59: getter now returns 60/54 but the bar still read 00:00. The expression's other output, the position (getter
  0x140182170, queue+0x5c), was -1: same state check, and Atlas sent no queue_position (absent is stored as -1).
- 23:00: position getter's state JNE (0x140182191) NOPed too; Atlas (atlas.2300.exe, running) now sends queue_position
  = 1 + earlier waiting entries of that queue (tests updated). Awaiting in-game test.
- 23:05 user screenshot: the login/menu queue screen now reads "1ST IN LINE FOR MATCHMAKING" (queue_position works). The
  in-lobby FIND MATCH bar still 00:00 although the expression gets 60/55: next, find what the bar shows (estimate vs
  its own elapsed timer mm_interface_matchelapsedtime_* from match_search_start_time).

### 2026-11-17 23:08 — loader: local plugins (dev only)
- crates/evr-loader: with plugins\config.json "dev": true, loads every *.dll in plugins\local\ (name order) after the
  runtime; calls an optional export `EvrPluginStart` (extern "C" fn() -> i32). Logged in evr-loader.log. Tests: 2.
- Installed hid.dll (backup hid.2308.dll). plugins\local\SkipIntro.dll loads (verified 23:08).
- 23:11: test with queue_estimate_scale 1000: getter fed 60000/55000, bar still 00:00. The bar (17d77f27, registers
  R15NetMatchmakerQueueExpression pins queueposition? + estimatedwaittime) does not display that pin. Its 00:00 is likely
  its own timer (mm_interface_matchelapsedtime_* from match_search_start_time). Setting removed from config.json (the
  code reading it stays, default 1).
- 23:16: CAUSE of 00:00: the bar's timer counts from match_search_start_time, read by the bar script (0x12050 ->
  reader 0x25470, R15NetPartyIntExpression) from the PARTY data key "mm|starttime". The game copies its start time
  ([netGame+0x40]+0x8e8, _time64 s) into party data (writer 0x1401bc1a0, also mm|eta float [+0x5fc]) only when a party
  object [netGame+0x647c8] (Oculus Social) exists. No party -> 0 -> 00:00. FIX (menu/queue_pc.cpp, per bar library
  load): the CALL at bar+0x12059 goes to a 14-byte stub at bar+0x11edb (int3 padding) -> StartTimeHook: party value,
  else the game's own start time. evr_earlyquit::NetGame() added (getter `this` as fallback). Verified the patch applies
  ("start time without a party on"); bar not yet seen counting. Backup: evr-runtime.2315.dll.
- 23:18 user screenshot: bar = "SEARCHING FOR ARENA MATCH / Estimated 00:00 / Elapsed 00:02": Elapsed now counts.
  Estimated is the status script 18d18df21fc61b61.dll (ui_ar_mp_mm_status), party real key "mm|eta" (the bar script
  17d77f27 only reads the queue expression's "position" pin, never estimatedwaittime).
- 23:20: hook on R15NetPartyRealExpression's evaluator 0x140d9a4c0 (out {u8 exists; f32 value @+4}, key pin
  Symbol64("key") type 6): no party + key "mm|eta" -> the queue estimate getter's seconds. Installs, lobby loads; not yet
  seen on the bar. Backup: evr-runtime.2320.dll.
- 23:22 still 00:00 with the mm|eta hook (removed again). The status script's Estimated = R15NetMatchmakingStatsExpression
  matchtimeaverageseconds (evaluator 0x140d9c080 -> 0x1401820e0 -> float [lobby+0x5fc], set only by
  event_update_findmatch_estimated_time, handler 0x1401821e0, a server message nobody sends us).
- 23:33: MinHook on 0x1401820e0 (only caller: the stats evaluator): while the field is 0, return the queue estimate
  getter's seconds. Installs, lobby loads; not yet seen on the bar.
- 23:35 user: bar shows "Estimated 00:12 / Elapsed 00:03" (works); estimate steps every 5 s, sat at 0 without a match.
- 23:40 Atlas (atlas.2340.exe, running): queue_heartbeat_interval 1 (was 5); samples only waits that ended in a match
  (LobbyJoinEntrants -> estimator.MatchedAddr(session.ClientIP(), label.Mode) for the "addr:" entries; a leave without
  a match is a cancel, not sampled); past the estimate: median of longer waits minus the wait, else one more typical
  wait (no stuck 0). Queue tests updated + 3 new; pass. Note: token-keyed (Oculus) entries never get matches -> fallback.
- 23:45 user: past 0 the estimate froze at 01:00 (lone player never matched). Atlas atlas.2347.exe (running): with no
  longer waits it counts down typical - (waited-typical) % typical, i.e. fresh cycles. Test extended; pass.

### 2026-11-17 23:50 — committed, party build first run
- All three repos committed on branch CatBranch (EVR-Runtime f6efb33 local only: no remote; atlas 8f461aa and
  EchoRustServer 7c411ec pushed to origin/CatBranch).
- Party runtime built in runtime/build-party (-DEVR_PARTY=ON, ignored by git) and INSTALLED (non-party backup:
  evr-runtime.2349-nonparty.dll). Solo -mp launch to the lobby: no crash; "[EVR.PARTY] installed", "social object
  handed to the game", "social object initialised (max users 10, callbacks set)". PARTY tab not yet opened.

### 2026-11-17 23:59 — party build: lobby find fixed ("Matchmaker is unavailable")
- Cause: the party table's S_MemberId gave the local member's Discord id; the lobby find sends it as its evr id and
  Atlas closed the connection ("mismatched evr id", DMO-<discord> vs DMO-<login number>).
- Fix (`src/party/party_pc.cpp` GameAccountNumber): own member id = the game's login account number, read like the
  lobby does at 0x140180562: user = [[[lobby+0x910]]+0x28D0], then 0x140618690(user, &out) -> {platform, number}
  (prologue checked; address via evr::ResolveVA — a raw VA failed the check). Logs
  `[EVR.PARTY] own account: ... -> 7-<number>` when it changes.
- Verified 23:58: social lobby joined, no mismatch in Atlas. Party build installed as evr-runtime.dll.
- Next: tablet PARTY tab test (create, invite, accept, kick, leave; two clients for invite/accept).

### 2026-11-18 — Release pipeline: status, gaps, and how to test it

**Works today (local, DEV key):** offer, download, verify, stage, Restart now, rollback after 2 failed boots, and the
UPDATES card/panel in game (user confirmed). Tested with manifests signed locally by `evr-sign build` into
`dev\upload`, never with a GitHub release. AtlasCDN client: built and unit-tested (4), never tried in game.

**Gaps before "PR to main + approvals -> players get it":**
1. `.github/workflows/release.yml` builds only the cargo workspace (`hid.dll`). `evr-runtime.dll` (CMake + MinGW,
   TDM-GCC 10.3) is not built in CI. Needs a MinGW toolchain step on `windows-latest` and `cmake --build`, plus
   `ctest` in the test job.
2. Signing is a TODO in `publish`: `evr-sign build --key $EVR_SIGNING_KEY --label <L> --version <v> --channel stable
   --dir <release dir> --base-url https://github.com/echo-vrce/EVR-Runtime/releases/download/<tag> ...` must write
   `manifest.signed.json` and the flat assets, and the release must upload them. The key comes from the `release`
   environment secret only.
3. `DEFAULT_FEED` in `crates/evr-loader/src/lib.rs` points at `heisthecat31/EVR-Runtime`; the repo is now
   `echo-vrce/EVR-Runtime`. A loader built with the wrong feed never sees a release (players can override with
   `plugins\config.json` `"feed"`).
4. `keys/pinned.txt` holds only DEV. Generate the release key (`evr-sign keygen`), pin it, keep the secret only in the
   environment. Pinned keys are compiled into `hid.dll`, so the loader players install must be built after this.
   Decide whether DEV stays pinned in release loaders (it should not).
5. GitHub settings, not in the repo: branch protection on `main` (2 approving reviews, CODEOWNERS, no force push, admins
   included) and required reviewers on the `release` environment. Not checked yet.
6. The workflow runs on pushes to `main` only; current work is on `CatBranch`. Version and tag come from the workspace
   `Cargo.toml` `version`; the publish job refuses an existing tag.

**Test plan for the pipeline (once 1-5 are done):**
1. Fork or test repo first: same workflow, a throwaway release key, a loader built with that feed and key.
2. Bump the version, open a PR, get the approvals, merge. Check: CI tests pass, the publish job waits for the
   environment approval, the release has `manifest.signed.json`, `evr-runtime.dll` and any `_data` files.
3. On a PC with the previous version installed: the UPDATES panel offers it, Update downloads and verifies, Restart now
   runs the new version (`evr-runtime.log` shows it), `plugins\state.json` shows the new `installed` and `last_good`
   after the menu loads.
4. Negative checks: a manifest signed by an unpinned key is refused; a file whose sha256 differs is refused; a
   version that crashes before the menu twice rolls back and is never offered again; Skip hides it until a newer one.

### Shipping new `_data` packages with an update (answer, 2026-11-18)

- **Shipping the files: yes, already.** A release manifest can carry any files; the updater writes them under
  `plugins\versions\<ver>\` (paths checked by `evr_manifest::check_path`: relative only, no `..`, cannot leave that
  folder). Stock `_data` is never written, which keeps rollback clean.
- **Making the game load them: needs the runtime, and a restart.** The engine opens package sets once at boot, so a new
  package always needs Restart now (the panel already does that). The game only knows the sets it mounts itself; the
  runtime adds more with `CResourceManager::AddPackage` (0x140FA1680), as the FRIENDS panel already does for its own
  set (`rad15\win10\manifests\<set>` + `rad15\win10\packages\<set>_0` under a data root, mounted after the last stock
  AddPackage, result 0). To do: a generic step that mounts every package set the active release lists (e.g.
  `<version dir>\data\rad15\win10\...`), instead of the friends set only.
- **Replacing a stock resource: not proven.** Which set wins when two mounted sets hold the same (type, name) has not
  been tested. Two routes: (a) test the order once (mount a set with a changed copy of a known texture, see which one
  shows); (b) the runtime's resource hook on `AsyncResourceIOCallback` (0x140FA16D0) already overrides by (type, name)
  whatever the package order, as the CDN path does. Do not replace the stock manifest files in `_data`: an extra set
  plus an override keeps stock intact and rollback safe.

### NEXT AGENT TASK: ship `_data` package sets with an update (added 2026-11-18; DONE 01:20, works on screen: see "Current state" at the top)

Goal (user): a release can carry a new package set (manifest + package file) next to `evr-runtime.dll`; after Restart
now the game loads it, and where it holds a resource the stock data also has, ours is the one the game uses.
Background and constraints: the section above ("Shipping new `_data` packages with an update").

**Step 1: find out which set wins (decides the design).**
- Pick one stock texture that is easy to see on the main menu (the UPDATE card `86300ac728482baf`, 2048x1024 BC7,
  descriptor type `4a4c32c49300b8a0`, payload type `beac1969cb7b8861`; see "UPDATE art, swapped from the server").
- Build a one-resource set with a visibly changed copy, using the same writer the FRIENDS panel uses
  (`friends/friends_package.h`, `friends_panel_resources.cpp`: `rad15\win10\manifests\<set id>` +
  `rad15\win10\packages\<set id>_0`).
- Mount it with AddPackage (0x140FA1680) after the last stock AddPackage (return address 0x1415497AC), as
  `friends_install_pc.cpp` does, and launch (`-noovr -windowed -mp`; do not kill the user's game, ask them to close it).
- Record in this file which picture shows. Also try mounting before the stock sets if the hook allows, to learn
  whether order matters at all.

**Step 2: generic mount of the release's sets.** New module, e.g. `runtime/src/content/` (pure part testable):
- The active version folder is the folder `evr-runtime.dll` was loaded from (`GetModuleHandleExW` on a runtime
  address + `GetModuleFileNameW`), i.e. `plugins\versions\<ver>\`.
- Convention: `<version dir>\data\rad15\win10\manifests\<set id hex>` and `...\packages\<set id hex>_0` (more chunks
  `_1`, `_2` if present). List `manifests\`, mount each set with `AddPackage(manager, set id, "<version dir>\data")`,
  log each result (`[EVR.CONTENT] set ... added|NOT added result=N`). Skip names that are not 16 hex digits.
- Share the AddPackage hook with the friends code instead of hooking twice (MinHook allows one detour per target):
  move the hook into core (e.g. `evr::OnStockPackagesAdded(callback)`), and have friends and content both register.
- Keep the prologue check (`kAddPackagePrologue`); on mismatch log and mount nothing.
- Unit tests: the folder listing and name filter (no game needed), in `runtime/tests/`.

**Step 3: overrides, if step 1 shows stock wins (or order is not reliable).**
- Use the resource hook (`AsyncResourceIOCallback`, 0x140FA16D0, `RegisterResourceTransform` / overrides by
  (type, name); the CDN path uses it) to serve our bytes for the (type, name) pairs the release lists.
- Release side: an optional `data\overrides.json` listing `{type, name, file}`; the files sit in the version folder,
  already sha256-checked by the updater.

**Step 4: release tooling and checks.**
- `evr-sign build --dir <release dir>` already signs every file under the dir; confirm a `data\...` tree goes through
  `check_path` (relative, forward slashes) and lands under `versions\<ver>\data\`.
- Update panel: any release with `data\` files must say Restart now (it already relaunches for runtime changes; check
  the `relaunch` flag in the offer covers data too).
- Test end to end with the DEV key and `dev\upload` (dev loop in "In-menu updates"): offer -> Update -> Restart now ->
  log shows the set mounted -> the changed picture shows -> roll back to the previous version and the stock picture
  is back.
- Never write into the game's own `_data` folder.

## 2026-11-18 18:25: `-server` skips client changes (installed, untested, uncommitted)

- `runtime/src/runtime_main.cpp`: `IsServerLaunch()` (`CommandLineToArgvW`, `-server` in any case). On a server
  launch `EvrRuntimeStart` installs only the crash log, `evr_provider` (pnsovr -> pnsdemo) and `evr_login`. It skips
  everything else: menus, item list / release chassis, content sets, CDN, friends, queue, updates, early quit,
  party, event/actor hooks. It logs `[EVR] server launch (-server): client changes skipped`.
  `runtime/CMakeLists.txt` links `shell32`.
- Why: a native headless server (`echovr -server -headless`) from the runtime install failed to load
  `mpl_lobby_b2` (`[NETGAME] Failed to load level`), so the user could not record native (EchoRustServer HANDOFF,
  2026-11-18 18:30).
- Built in `runtime/build-party` (party ON, matches the installed 0.10.1); ctest passes. Installed as
  `pluginsersions .10.1\evr-runtime.dll`, previous kept as `evr-runtime.dll.pre-serverskip`.
- An earlier attempt made the loader skip the runtime under `-server`. It was reverted (the server needs the login
  redirect); `crates/evr-loader` is unchanged. `target/release/hid.dll` was rebuilt from the reverted source.
- Next: start the server from `H:\EVR
eady-at-dawn-echo-arena` and confirm the log line and the lobby load. If it
  still fails, the dev-mode local plugins (~28 DLLs in `plugins\local`) also load into the server; the loader
  could skip them under `-server` (EchoRelay.Patch is needed for the headless login, so keep that one).

## 2026-11-18 23:35: Early Quits deployed

- Built in `runtime/build-party` (party ON, matching the installed 0.10.1); ctest passes. Installed as `plugins/versions/0.10.1/evr-runtime.dll`; the previous DLL is kept as `evr-runtime.dll.pre-earlyquits`. The tablet's "Arena Ties" row is renamed "Early Quits" (`menu/wording.h`). Not yet seen in game.

### Early Quits, take 2 (2026-11-18 23:45, deployed, not yet seen in game)

- In game the stats row still said "Arena Ties" with the 23:35 DLL loaded, so that label skips SetItemText.
  "Arena Ties" is not in echovr.exe.
- `menu/wording_pc.cpp` now also rewrites the stock strings where they sit: every 250 ms it lists the loaded script
  libraries (`<16 hex>.dll`, via K32EnumProcessModules; `psapi` added to the link). It scans each new library's
  read-only data sections for a whole `stock\0` and writes our text in place. A library reloaded at the same address
  with the stock text back is rewritten again. `wording.h` gained `FindWhole`/`InPlace`, and `Rewrite::tight` is the
  fallback ("Early Quit") when the zero bytes after the stock NUL leave no room for "Early Quits". Tests:
  `MenuWording.*` (7); all 109 pass.
- Log: `[EVR.WORDING] <lib>.dll+0x<rva> "Arena Ties" -> "..."` for each hit. If no such line appears after the
  stats page is open, the label is not in a script library (it may come from packed data); look there next.
- Built in `runtime/build-party`. Installed in 0.10.1; previous DLL kept as `evr-runtime.dll.pre-wordingscan`.

## 2026-11-19 00:15: EchoCombat built into the runtime (deployed, smoke-tested, uncommitted)

The user asked for EchoCombat (`J:\EchoVR-Tools-Launcher\EchoCombat`) to be merged into EVR-Runtime. They chose to compile it into the DLL, on in every build (no CMake option). `plugins\config.json` `"combat": false` turns it off.

- **Sources:** `runtime/src/combat/` holds `content.cpp`, `dronefix.cpp`, `powerboost.cpp`, `veilnet.cpp`, `content_gate.h`, `nevr_plugin.h`, `station_icon_keys.h` and `wineclock.h`, taken from EchoCombat's `nevr-pack` branch at 2.0.10 (commit 15a2083). Those versions start from an init call and have the "content served" gate. CombatBots (work in progress) is left out.
- **Port to MinGW:**
  - `__try/__except` became `EVR_TRY/EVR_EXCEPT` (77 sites), a new core fault guard (`include/evr/seh.h`, `src/core/seh_pc.cpp`). A first-in-line vectored handler restores the context saved by `evr_seh_capture`, a tail jump to RtlCaptureContext marked `returns_twice`. Only 0xC… codes are caught. `-Wclobbered` flagged 13 spots; all were checked and are safe.
  - Detours is replaced by `src/combat/shim/detours.h` plus `detours_shim_pc.cpp` on MinHook, with all-or-nothing commits.
  - nEVR's plugin API and logger come from `shim/nevr/`; log lines read `[EVR.COMBAT] [PowerBoost] ...`.
  - `compat.h` is force-included. Per-file defines rename each part's `NvrPluginInitEx`/`DllMain`, and `combat_pc.cpp` calls them.
- **Hook chaining:** the runtime hooks SendComponentEvent (0x50FB60, 0x50FED0) and SetItemText (0x37D470), and VeilNet hooks the same three. `evr::Hook` now records each hook's original slot (`evr::HookOriginalSlot`). When MinHook reports a target as already hooked, the shim chains in: runtime detour → VeilNet detour → original. That needs the runtime's hooks to be in first, hence the order below.
- **Order** (`runtime_main.cpp`):
  1. `InstallCrashLog`
  2. `InstallFaultGuard`
  3. `evr_combat::InstallContent`, before the server branch, on clients and servers
  4. all runtime hooks
  5. `evr_combat::InstallGear` last. On a `-server` launch it runs after login.
- **Content:** the pack sits at `<version dir>\content\echocombat\` (content.json, 2 manifests, 2 added packages, 19 script DLLs), with `PowerBoost.ini` beside `evr-runtime.dll`. Manifests and packages are served through CreateFileW/A and scripts through the module loader (0xEB0F0). Nothing in the game folder changes. If a stock manifest hash differs, nothing is served and the gear parts stay off.
- **Release:** `runtime/tools/make_combat_pack.py <EchoCombat-nevr>\build\release\EchoCombat --zip|--install`.
  - `release.yml` unpacks `echocombat-pack.zip` from a fixed GitHub release `combat-pc` into `rel/pc` (same pattern as `content-pc`). That release does not exist yet: create it and upload the zip before the next tag, or releases ship without the pack (combat then stays off).
- **Tests:** `FaultGuard.*` (6) and `DetoursShim.*` (3, including chaining). 118 tests pass in `build` and `build-party`.
- **Deployed:** party build into `plugins\versions\0.10.1\evr-runtime.dll` (backup `evr-runtime.dll.pre-combat`), plus the pack and `PowerBoost.ini`. The standalone `PowerBoost.dll`, `DroneFix.dll` and `VeilNet.dll` moved from `plugins\local` to `plugins\disabled\echocombat-standalone\`, so they don't hook twice. CombatBots.dll and dbgcore.dll were left in place.
- **Smoke test** (`-noovr -windowed -mp`, 00:11): pack served (23 files checked, 19 scripts), DroneFix, PowerBoost and VeilNet on (client), VeilNet's 3 hooks chained, login and lobby reached, no new faults. The one crash-log line is `EchoVR-Haptics.dll`, which was already there before.
- **Not yet tried:** a Combat match (gear in hand, RULES/PAUSE, a server running the runtime).

## 2026-12-21 night: performance, crash guard, EchoCombat on repacked data, built-ins win (installed on C:, uncommitted)

All of this is in the working tree after 9acb4df, installed on `C:\Oculus\...\ready-at-dawn-echo-arena` and checked
in game unless it says otherwise. Nothing committed.

- **FPS (25 -> 80-90).** The runtime's frame cost is now 0.1 ms (`[EVR.PERF]` lines every 10 s, per-callback timing,
  `core/frame_pc.cpp`). Three VirtualQuery storms were the cause:
  - party `S_MemberId` (the game calls it from every thread): `CachedAccountNumber()` in `party/party_pc.cpp`, read
    at most once a second;
  - `evr::IsReadable` / `Region()` in `core/core_pc.cpp`: each thread caches 8 checked regions for 16 ms;
  - early quit's `FlagsOf` (`earlyquit/lockout_pc.cpp`): `IsWritable` cached per pointer; module handles come from
    `LdrRegisterDllNotification` instead of four `GetModuleHandleA` calls a frame.
- **Loader spacing (ForceGrab).** EDITHHud's start-up thread hooked `CR15NetGame::Update` (0x1bf610) at the moment
  ForceGrab did, and ForceGrab's hook was cut out of the chain (it never ticked). `crates/evr-loader`: after a local
  plugin loads, if the process gained threads, wait 300 ms before the next one.
- **Crash guard** (`core/crashlog_pc.cpp`). A crash in a `plugins\local` plugin's own code is recovered: unwind to
  where the game called the plugin, return 0, the plugin counts as off for that session (`[EVR.GUARD]` line,
  `%TEMP%\evr-guard-<pid>.txt`); when Echo closes, `rundll32 evr-runtime.dll,EvrCrashNotice <pid>` shows "mods
  switched off" listing them. Nothing changes on disk: next start loads every plugin again. Details:
  - the game catches crashes before Windows' last-chance filter: its main-loop filter funclet calls `0x1401cef00`
    (writes RAD_CRASHDUMP, ends the game), its top-level filter is `0x1401cee70`. Both are hooked and the guard
    answers first;
  - blame only when the crash is in the plugin's code (the fault, or the first frames before the first game frame;
    frames in no module or in system DLLs are passed over). A game crash with a plugin lower down (EchoTablet /
    EvrMapLoader hooking level load) is the game's: cutting the plugin's call short there left the level load's
    lock held and the game hung until its watchdog fired ("Deadlock detected!");
  - the watchdog writes to null at `0x1401d38bd`; the crash log now also writes the main thread's stack then
    ("deadlock: the main thread (...) was here").
- **EchoCombat on non-stock data** (`combat/manifest_merge.h`, tests `tests/combat/test_manifest_merge.cpp`, wired
  in `content.cpp` `MergeOver`). An installed manifest that is neither stock nor the pack's (repacked by another mod)
  used to switch EchoCombat off. Now the pack's own resources (those in its added packages) are laid over it: the
  installed entries stay in their order (a repack appends unsorted entries and may repeat a name), every pack entry
  replaces the installed one of the same type+name in place, the rest are appended; the pack's packages are served
  as the numbers after the installed ones. The merged manifest is written to `content\echocombat-merged\manifests\`.
  Needs the repacked tail (an end record per package + a zero record); a stock-layout manifest isn't merged. On the
  user's data: 3923 replaced, 18 added, package 4.
- **EVR-Runtime's built-ins win** (loader `built_in()`): a `plugins\local` copy of something the runtime has built
  in is not loaded (file left in place, `evr-loader.log` says so): `VeilNet.dll`, `DroneFix.dll`, `PowerBoost.dll`,
  `EchoCombatContent.dll` (unless `"combat": false`), `EchoMapLoader.dll` (unless `"maps": false`). Two VeilNets
  fought every frame (the old one hid the tac mods and reset the RULES), leaving blank station cells.
- **Servers without EchoCombat** (`veilnet.cpp` `UpdateGearLists`): once a server has had 10 s and not answered,
  LOADOUTS CLASSIC applies (the stock four in every station list; an EchoCombat item in hand is swapped to a stock
  one and given back on an EchoCombat server). Seen right on a server without it and on the Rust server.
- **Launcher** (`Echo-VR-Launcher-Dev`, uncommitted): an existing install is only linked to the live build, never
  auto-repaired (the repair had put stock scripts over the personal disc mod).

### Open

- **Christmas lobby crash on load: FIXED 02:40** (was: 49 x "Failed to find script getdata binding for R15NetPeer",
  then a bad function pointer at `0x1412ed4c0`). Cause: the map needs 18 Christmas script DLLs, which were only copied
  into H:'s `bin\win10\scripts` (2026-12-20 17:31). C: had 3 of them; the other 15 were older builds (Aug 2025) under
  the same names. The map file said `scripts: []`, so it ran on whatever the game folder had.
  - Now the 18 DLLs are inside the .kfclvl (EvrMapLoader already supports it: serves them from its cache only while the
    map is live, the game folder's own scripts stay untouched). Tool: `runtime/tools/add_map_scripts.py IN SCRIPTS OUT`;
    scripts in `dev\xmas-scripts` (git-ignored). **Run it last**: `posterfix.py` writes the map without scripts.
  - Installed on C: (old map in `echomaps\maps-aside\*.noscripts`) and H: (old: `echomaps\*.pre-scripts`), version
    string ends in `+evr-scripts`. Output copy: `dev\out\withscripts\`.
  - Tested on C: with every local plugin and EchoCombat on: 0 binding errors, 18/18 scripts from the map,
    `mpl_lobby_b2` in 4.3 s, arena + combat lobbies after it, a minute in a live lobby at 74-81 fps, clean exit.
  - Leaving the lobby into a match: the user reports it worked (Christmas, then their Rust server), but no client log of
    that run was found. If it ever refuses, look for a `Conflict` block in `EchoMapLoader.log` (a map script still loaded).
    H: with the new map: not launched yet.
- **DONE: ask the server for the Christmas lobby.** The runtime sends a VeilNet ask (`X`) with the map it has, the
  server answers (`Y`/`S`), and EvrMapLoader (host ABI 2) only replaces `mpl_lobby_b2` after a yes; no answer or
  another server = the stock lobby. Code: `runtime/src/maps/lobby_ask*`, tests in `runtime/tests/maps`.
  - EchoRustServer: `--season none|ask|xmas`, `ask` by default (launcher-setup `xmas_lobby` false = ask, true =
    Christmas for everyone). Tested on H: the Christmas lobby comes up. Stock and Christmas players together in one
    lobby: not tested live.
  - Lobby objects on the server (`EchoRustServer src/engine/body.rs`, `props.rs`): they now have the game's own hulls
    (`tools/gen_prop_shapes.py`, `data/prop_shapes.txt`), rotation and spin. A server object that is a ball fights
    the client's real shape after every hit: that was the shaking. A handover needs a new touch generation, or the
    client ignores the server's state.
- **EchoReplay** `+0x4b030`: seen only at 01:46 and 01:58, not in the 7 runs since; cause not proven.
  - It is `WalkAppliedOnce` (EchoReplay `identity_access.cpp`): `CustSlots` indexes the customisation tables with a
    component handle nobody checked, got slots=0x56cd and count=0x91d8de0806964a11, and copied from it. A handle that is
    not valid yet / any more (an entrant joining or leaving) would do that. Fix there: ask `ActorRefIsValid` first (the
    loadout gate already does) and check the count and span before reading.
  - No link to a runtime hook found. `+0x157d0` in the crash log is EchoReplay's own page probe, which it catches
    itself: harmless. Its "BuildMismatch" lines were there before EVR-Runtime (2026-12-20 02:52).
- Mods off = stock Echo plus the OVR login only: not started.
- `release.yml` still doesn't ship `EvrMapLoader.dll`.
