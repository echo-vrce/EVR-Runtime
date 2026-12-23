# features/invite: CREATE GAME / JOIN VIA CODE -> Atlas invite codes, on Quest (lane E1, 2026-12-20)

## Default (since 2026-12-21, game/switches.h)
On by default since 0.11.1; `evr-off-invite` puts it back to stage A.
- The created code and its expiry are on the CREATE GAME page (`features/uitext`, texts shared with PC in `runtime/src/menu/invite_texts.h`).
- The address and the token come from `features/login` and the game's config; `evr-invite-service` is only for tests.


Port of `runtime/src/menu/invite_pc.cpp` (443 lines) with `runtime/src/menu/invite.h` (its `Result`/`Kind` types and
`evr_invite::Last()` are kept; the header is included unchanged). Labels as in `../earlyquit/README.md`.

| File | What |
|---|---|
| `invite_pins.h` | the join function (called), the routing words of `BeginMultiplayer(settings)` (checked), the empty-SUuid slot |
| `invite_logic.h/.cpp` | the PC's file-local rules: click parsing, `ExpirySeconds`, `ParseGuid`, `RegionCode`, reply reading, the RPC shape with its gate, the address file, `StageLobby` |
| `invite_quest.h/.cpp` | `evr::quest::invite::Install(void* libr15, uint64_t bias, const std::string& root)`, `InstallAt`, `SetTokenSource`, `OnMetricLog(line, length)`, `OnFrame(cr15Game)`, `evr_invite::Last()` |
| `tests/` | `run_container.sh`, `test_invite_logic.cpp`, `test_invite_standin.cpp` |

**This feature SENDS** (stage B only) and changes where the game goes (a join by lobby id). Both need the file
`evr-on-invite` AND an address (first line of `evr-invite-service`, http(s)://host...) AND a token (`SetTokenSource`;
no source is set by default anywhere). With any of the three missing: no request, logged once
(`invite stage B: no request sent (no_address|no_token)`); with no switch the metric text is not even read. Never
switched on against a real server: tested only against a stand-in on 127.0.0.1 in a `--network none` container.

## What the PC feature touches, and the Quest counterpart
Quest numbers MEASURED on libr15 md5 2b58d424... (`nm -D -S`, `objdump -d` ranges; lane scripts `E1/sym.sh`,
`E1/dis2.sh`; outputs `E1/out/bm0.txt`, `bmset.txt`, `withlobbyid.txt`).

| PC (READ invite_pc.cpp) | PC use | Quest | Args | Confidence |
|---|---|---|---|---|
| remote-log submit 0x140113960 (:41-46, :415-424) | hook: copy a `deep_linking` click line | `NR15Logger::MetricLog(const char*, u64)` 0x0120cc50 (F1 sec. 4) | x0 line, x1 length | shape-matched (F1), seen in the game (B6); OWNED by game/ (kMetricLog): this feature takes a callback, `OnMetricLog(a0, a1)` |
| `CR15Game::BeginMultiplayer` 0x1400fda70 + game static 0x1420a0478 + staged id +0x8540, team +0x8560, other routes +0x8520/+0x8528/+0x8530 (:10-14, :57-61, :118-155) | stage a lobby id, then begin | `CR15Game::BeginMultiplayer(SR15NetMatchSettings const&)` 0x01201d88: x19 = this, x22 = this+0x8510; route 1 `(byte [this+0x8518] & 0xF) && [this+0x8520]` -> `WithLobbyUser`; route 2 16 bytes at this+0x8528 != empty -> `WithLobbyGroup`; route 3 16 bytes at **this+0x8538** != empty -> `CR15NetGame::BeginMultiplayerWithLobbyId(netGame=[this+0x8510], this+0x8538, team=u16 [this+0x8558])`; afterwards (0x120216c-0x12021ac) it writes the empty SUuid back to +0x8528 and +0x8538 and 0xffff to the team, so the stage IS consumed and cleared on Quest | x0 this, x1 settings | name + signature; routing MEASURED; every PC offset is -8 on Quest (F1 7e INFERRED it, MEASURED here) |
| BeginMultiplayerLobby 0x1400fddd0 (:58-59, :154) | the direct begin when the menu route fails | `CR15Game::BeginMultiplayer()` 0x01201be4 (52 B, first 0xd10183ff): default settings, `[this+0x948]` into them, then `BeginMultiplayer(settings)` | x0 = CR15Game | name + signature; CALLED |
| F1's candidate `CR15NetGame::BeginMultiplayerWithLobbyId(SUuid const&, u16)` 0x0128bf64 | | stores the id at netGame+0x70, team at +0x96, then builds settings and calls `CR15NetGame::BeginMultiplayer(settings)`; it does not touch the CR15Game route | x0 netGame, x1 &id, w2 team | name + signature; NOT called: the settled way is to stage on the CR15Game and call `CR15Game::BeginMultiplayer()`, which reaches it through route 3 with the game's own preparations (EnableGameSpace, RequireGameSpace, events: 0x1201dec-0x1201f5c) |
| empty id (:139 compares with zero) | | the routing compares with 16 bytes behind the pointer at 0x0372adc8 (`adrp 0x372a000; ldr x1,[x1,#0xdc8]`); read at Install | | MEASURED (the slot); the bytes are read at run time, not assumed zero |
| the game object pointer (:57) | | not needed: game/'s `DR15GameUpdate` x0 is the CR15Game (pins.h comment, `CR15Game::Update(this, u64)`) | | INFERRED from the mangled name |
| menu PLAY event: home page 0x05ce113632359ce3, `evt_card_clicked`, PLAY element 0x35ec861316abbb34, local send 0x14050FB60 (:63-87) | join through the stock connecting screen | `evr::SendComponentEvent` (features/actors) | | hashes: 0 literals in libr15, not in echo-symbols' Quest membership (MEASURED, `E1/hashes.py`) |
| UI text: code item/actors, expires, INVITE LINK button and page (:213-269), clipboard (:244-253) | show the code | `evr::SetUiText` (features/uitext); no clipboard | | same hash check: 0 literals, not in the membership file |

Requests (PC :295-389 through `evr_social::CallRpc`; Quest `invite_logic.cpp CallRpc`): all `POST
<address>/v2/rpc/<id>?unwrap`, `Authorization: Bearer <token>`, JSON body, 64 KiB reply cap, through `evr::Http`
(runtime/quest/platform: the same-origin token rule on redirects, platform/CONTRACT.md):
- `invite/regions` `{"experience":<chosen>}`, only when the wizard's region label is not default/auto/empty.
- `invite/create` `{"experience":"social"|"arena"|"combat","region":<code>,"expires_s":<n>}`, with `"map":<level name>` for
  a chosen combat map and `"ai":<difficulty>` for AI TEAMMATES; reply `code`, `match_id`, `expires_at`. The choice is the
  click's `game_type` text, read by `runtime/src/menu/match_type.h` (shared with PC); a text it cannot read creates
  nothing and shows an error, never a lobby. An Atlas without `ai` ignores it: a private arena without bots.
- `invite/revoke` `{"code":<code>}` (REGENERATE), then a new create with the last settings.
- `invite/resolve` `{"code":<typed code>}`; reply `match_id`, `mode`, `level`; a match id queues a join.
Address: the file `evr-invite-service` (no address is compiled in). Token: `SetTokenSource` (who provides the player's
token on Quest is open; features/friends takes its token the same way, `friends.h SetTokenSource`, READ
friends_quest.cpp:219-222).

## Stages
- Stage A (default): `OnMetricLog` logs `invite metric #n len=L` for the first 16 lines, nothing else; the text is not
  read. Install logs `invite check BeginMultiplayer found, routing words 7/7, empty SUuid found` and
  `invite installed stage=A address=none join=ready|unavailable`.
- Stage B (`evr-on-invite`): the line (<= 4096 bytes) is copied and parsed in memory; logs carry the click KIND
  (`invite wizard click create|join_code|join_created|regenerate|join_without_code`), lengths (`code_len`,
  `lobby_len`), the chosen region code, statuses and Atlas's refusal token. Never the line, a code, a lobby id, a
  token or a name. A join runs on the game-loop thread in `OnFrame`: `StageLobby` writes the id and team 0xffff only
  when no other route is pending, then calls `CR15Game::BeginMultiplayer()`; refusals are logged by reason.

## Tests (MEASURED 2026-12-20T05:35Z, same container as features/friends, `--network none`)
Command from the repo root: `docker run --rm --network none --platform linux/arm64 -v "$PWD":/src:ro -v <vol>:/b
-v evrq-b4-build:/seed:ro -v evrq-p2-b:/seed2:ro rust@sha256:af306cfa71d987911a781c37b59d7d67d934f49684058f96cf72079c3626bfe0
bash /src/runtime/quest/features/invite/tests/run_container.sh` (lane script `E1/ct.sh`, output `E1/ct-invite.out`;
`/seed2` = a cargo home that already holds Cargo.lock's crates, mounted read-only; `cargo build --offline --locked`).
- PC tests for the invite wizard under `runtime/tests/`: none exist (MEASURED: `ls runtime/tests/*/*invite*` = 0).
- `test_invite_logic`: 9 / 9 (clicks, expiry, GUID layout, region matching, replies, the RPC gate with a fake
  transport: no address / no token -> 0 calls; URL and Bearer shape; refusal token; address file; `StageLobby` on a
  fake CR15Game: user route, group id, staged bytes + team, a second stage refused).
- `test_invite_standin`: 7 / 7 against a stand-in Atlas on 127.0.0.1 through the real `evr::Http`: stage A -> 0
  requests; switch without address -> 0; address without token -> 0; create -> exactly regions then create, `Bearer
  test-token-1`, `"region":"uswest-1"`, `"expires_s":10800`, `Last()` holds the code; join code -> one resolve with
  `{"code":"Q7X2"}`, `OnFrame` stages the id in the PC's byte layout and calls the stand-in begin once, nothing on
  the next frame; a pending lobby-group id refuses the join (begin not called, nothing staged); no join function ->
  nothing started.
- Planted bug (`StageLobby` ignores a pending group id, in a copy): `InviteLogic.StagesOnlyWhenNoOtherRouteIsPending`
  fails, 8 pass, exit 1.
- Static library arm64 Linux `libevr_invite_quest.a` (gcc `-Wall -Wextra -Werror`). NDK r27c clang 18.0.3
  (`E1/ndk.out`): both units, `-fexceptions`, exit 0, 0 warnings; compile + archive only (not linked: `evr::Http`
  is the Rust crate); undefined symbols are exactly `evr::Http`, `evr::ReadFile`, `evr::quest::log::Log` (+ the
  archive's own `CallRpc`, defined in invite_logic.o). Not built with `-fno-exceptions` (nlohmann::json throws).

## What the integrator adds (exact lines; NOT run in the integration clone)
In `runtime/quest/game/game.cpp`:
- `#include "features/invite/invite_quest.h"`
- In `Work()`, after the other feature installs: `evr::quest::invite::Install(h, m.bias, root);`
- In `DMetricLog`, before `return Orig(kMetricLog, EVR_PASS);`: `evr::quest::invite::OnMetricLog(a0, a1);`
- In `DR15GameUpdate`, inside `if (a1 == 0) { ... }`: `evr::quest::invite::OnFrame(reinterpret_cast<void*>(a0));`
In `runtime/quest/CMakeLists.txt`, to `evr-runtime`: `target_sources(evr-runtime PRIVATE features/invite/invite_logic.cpp
features/invite/invite_quest.cpp)`, the include directory `../src` (for `menu/invite.h`) and nlohmann/json 3.11.3's
include directory (the pinned tarball the platform tests use, sha256 d6c65aca...757d).
Whoever owns the player's token on Quest calls `evr::quest::invite::SetTokenSource(...)`; until then nothing is sent.

## Headset check list
1. Launch, unworn: `invite check BeginMultiplayer found, routing words 7/7, empty SUuid found` and
   `invite installed stage=A ... join=ready` settle the join pins in the running game.
2. Stage A, a person in the headset opens CREATE GAME and JOIN VIA CODE and presses through: `invite metric #n len=L`
   lines appear on each click (game/ prints `f1 MetricLog` for the first ones too). Lengths only.
3. Stage B with `evr-on-invite` but NO address file: the same clicks give `invite wizard click <kind>` and
   `no request sent (no_address)`: settles the parsing on Quest's real lines without sending. Needs a person.
4. Join by code needs a stand-in or an agreed test server, an address file and a token source: not for an unattended
   test (it sends, and it moves the player into a lobby).
5. Order: 1, 2, 3; 4 only with the owner's word.

## The pages and the join (2026-12-21, needs `evr-on-invite`)
- Join, as on PC: the lobby is staged and the home page's own PLAY is pressed (`evt_card_clicked` to the home page
  actor, element PLAY), so the player gets the stock connecting screen. No home page, or the stage still there after 90
  frames: one direct `CR15Game::BeginMultiplayer()`, as before. The actor and the element are in Quest's
  `mnu_master_lowspec` tables (MEASURED off the headset).
- The code, `EXPIRES: ...` and the SHARE CODE page are written on every 10th frame for 30 frames after a create and for
  90 frames after `evt_close_link_clicked`, because a page resets its texts when it is shown.
- Tests (`invite_standin`, arm64 emulator, stand-in server on 127.0.0.1): the PLAY event's five words, taken -> no
  second begin, not taken -> exactly one; texts written, rewritten after a reset, and then left alone.

### What a headset round must show before this is on by default
1. CREATE GAME: the page shows a 4-character code and an expiry, not `<notset>`; REGENERATE changes the code.
2. A second player types it in JOIN VIA CODE and lands in the same lobby, through the connecting screen.
3. The log has `the menu's PLAY took the staged lobby`, not `still there after PLAY`.
The lobby id's byte layout is the PC's (INFERRED: same engine type); step 2 is what proves it.

## What is not ported
- The clipboard copy: a player in the headset cannot paste it anywhere, and Android refuses clipboard writes from an
  app without window focus. The page's button says SHARE CODE and shows the code instead.

Facts from reference trees: none used (EVR-Runtime's PC code, the game binary, lane F1's FOUND-F1.md 7e).
