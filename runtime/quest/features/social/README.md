# features/social: the runtime's own sign-in on the Quest (lane Y1)

## Default (since 2026-12-21, game/switches.h)
At **stage B by default**: `evr-look-social` puts it back to stage A (look only). stage B by default (the game config is read and the token exchanged with the server the game's own config names). NEW: `evr-off-social` puts it back to stage A (game config not read, no token, no request); friends, regions and invite then have no token. `evr-on-social` is still accepted and changes nothing. Off beats on when both files exist. The decision is made in ONE place, `runtime/quest/game/switches.h` (tested by `tests/switches_test.cpp`); where older text below says stage B needs `evr-on-social`, read it as this default.


PC original: `runtime/src/social/social_pc.cpp` + `social.h`. On the Quest, `social.h`'s roster, `CallRpc` and
`InviteToParty` are already defined by `features/friends/friends_quest.cpp` (lane P2). This folder adds what
friends left waiting: **the token**, **the service address for it**, and **the account id** that parties need.
Labels: MEASURED (run by lane Y1, script named), READ (`path:line`), INFERRED, NOT FOUND.

## What the PC feature touches, and the Quest counterpart

| PC | What the PC does | Quest | Confidence |
|---|---|---|---|
| game `_local\config.json` (`social_pc.cpp:72-96`) | reads `apiservice_host`, and the discord id + password out of `loginservice_host` | **read the same way** since lane B14, only with `evr-on-social`: `/sdcard/Android/media/<pkg>/config.json` (section "Where the game config is"); the runtime's own files override it | READ + MEASURED (tests) |
| `POST <apiservice_host>/evr/runtime/token` body `{"discord_id","password"}` (`:320-321`) | gets `access_token`, `expires_in`; refresh 120 s early, retry after 60 s (`:30-32`, `:313-342`) | ported unchanged in `social_token.cpp` (`TokenCache`), address from `evr-social-service`, credentials from `evr-social-login` | READ + MEASURED (tests) |
| nEVR's `TokenAuth_GetToken` export (`:204-219`) | uses nEVR's sign-in token when nEVR is loaded | no nEVR on Quest (NOT FOUND: no such export in libr15's .dynsym, `syms.sh`) | n/a |
| `AccountId()` (`:290-296`) | discord id from the config, else nEVR's | `evr-social-account`, else line 1 of `evr-social-login` | design |
| game global `CNSLoggedInUserAccessToken` (hash 0xdcbf969253dc35f8) | PC: not used by social (the queue uses it) | optional third token source: `CEnvironment::GetGlobal` 0x00f92f2c (CALLED, not hooked) with the env pointer at libr15+0x3761210, object non-null and `[obj+0x30] != 0`, then `CMemBlock::GetString(obj)` 0x011dc1d4 (`ldr x0,[x0]; ret`) | env slot and call shape MEASURED (`look5.sh`: Join 0x12b22a0-0x12b2318 `ldr x0,[x23,#0x210]` with x23 = page 0x3761000; GetGlobal; `ldr x8,[x21,#0x30]`; `mov x0,x21; bl GetString`). That this token is accepted by the community service: NOT FOUND |

CSymbol64: 0xdcbf969253dc35f8 is named "CNSLoggedInUserAccessToken" by echo-symbols (READ by lane F1,
`subsets/hash_lookup.json`) and is a literal in libr15 at 0x2bb1c48 (F1, MEASURED there). Resources edited: none.

## Where the game config is (lane B14)
READ in libr15 (md5 2b58d424): `CR15NetGame::LoadLocalConfig` 0x124d594 builds the path with
`CFixedStringT<512>::SPrintF("%s|%s", "/sdcard/Android/media/com.readyatdawn.afk", "config.json")` (0x124d608-0x124d620,
the outlined `adrp`/`add` of the media string at 0xf85264-0xf85268; strings at 0x3173813, 0x3244552, 0x2baccc1), turns
`|` into the separator (`CFileSp::ResolvePathSeparator`), and, when that file does not exist, falls back to
`APK:|_local|config.json` (0x124d638-0x124d654, string 0x2ba58cf). A non-empty `CR15Game::LocalConfigPath()` takes the
`%s|%s|%s` form instead (0x124d5b8-0x124d5f4). The package is baked into that string (mk_online.py rewrote it), so the
runtime derives the same file from the loader's root: `<media>/<pkg>/files/EVR` -> `<media>/<pkg>/config.json`
(`GameConfigPathFromRoot`; the loader's root is `/sdcard/Android/media/<pkg>/files/EVR`, pkg from `/proc/self/cmdline`,
`crates/evr-loader-quest/src/lib.rs:49-67`). An `EVR_ROOT` override that does not end in `/files/EVR` disables the game
config. READ (Ducky's notes, reference): the Quest installer writes the login query as `auth=<password>&displayname=..`
(`ducky/KNOBS.md:7-9,114`); this code parses the PC's keys only (`discordid`/`discord_id`, `password`), so a config of
that form gives `login=no` and no exchange.

## Token source (owner's decision 2026-12-20T19:59Z: the game config is the default, as on PC)

All OFF unless `evr-on-social` exists; without it the game config is not opened (MEASURED,
`SocialGameConfig.NoSwitchNeverOpensTheGameConfig`). With it, first that gives a token wins; the source's NAME is logged
(`social stage B on: source=<name>`, `social token from <name> (N bytes)`):
1. **`evr-social-token`** (override for tests): a ready token, one line, nothing sent.
2. **`evr-social-login` + `evr-social-service`** (override for tests): discord id + password in the runtime's own
   file, exchanged at the address file's base. A login file WITHOUT the address file does not override.
3. **the game config** (THE DEFAULT): `apiservice_host` (http:// or https://, trailing `/` removed) is the base;
   `discordid` (else `discord_id`) and `password` from `loginservice_host`'s query, URL-decoded; `POST
   <base>/evr/runtime/token` exactly as `social_pc.cpp:313-342` (`social_token.cpp` `TokenCache`).
4. **`evr-social-gametoken`** (empty file): the token the game itself holds after ITS login. Nothing extra is
   stored, but the token is whatever the game's matchmaker receives (on this build the matchmaker host was
   rewritten to `https://127.0.0.1:9`, FOUND-F1 section 5), so whether the community service accepts it is
   unknown; and it is held only after a queue Join (B6 saw 0 GetGlobal calls for that hash in the menus).

## One address for every feature (lane B14)

| Feature | PC source (READ) | Quest default now | Quest override |
|---|---|---|---|
| social token | game config `apiservice_host` + login (`social_pc.cpp:72-96,313-342`) | game config (above) | `evr-social-token`; `evr-social-login` + `evr-social-service` |
| friends list | `evr_social::ServiceBase()` + `Token()` (`friends_panel_pc.cpp:175-177`) | social's base + token | `evr-friends-service` (base) |
| invite (create/join/regions) | `evr_social::CallRpc` = social base + token (`invite_pc.cpp:305-380`) | social's base + token | `evr-invite-service` (base) |
| regions / guild list | `evr_social::CallRpc` (`regions_pc.cpp:100,172`) | social's base + token | `evr-invite-service` (base) |
| cdn index | `plugins\config.json` `cdn_base`, else `ServiceBase()`; Bearer `Token()` (`cdn_pc.cpp:116-123,340`) | social's base + token | `evr-cdn.json` `cdn_base` |
| parties | `evr_social::AccountId()` + `CallRpc` (`party_pc.cpp:171,982`) | `social::AccountId()` (game config's discord id unless overridden) | `evr-social-account` |

Each feature still needs its own `evr-on-<feature>`; with it absent nothing is sent. Wiring: `game/game.cpp`
(`SetBaseSource(&social::ServiceBase)` for friends, invite, regions, cdn; `cdn::SetTokenSource(&social::Token)`). The
base is read once, at each feature's Install, after social's. Tests: `SocialGameConfig.*` (8), `Regions.BaseFromSocial
UnlessOwnFileExists`, `FriendsStandIn.BaseFromSocialUnlessOwnFileExists`, `InviteStandIn.BaseFromSocialUnlessOwnFileExists`.
The platform's `[EVR.HTTP] ... failed` line now withholds a reason that names the URL or host (`http_quest.cpp`).

## Gates (FEATURE-LANE item 3)
- No `evr-on-social`: `Token()`, `ServiceBase()`, `AccountId()` are empty/0; nothing else is read (MEASURED,
  `SocialStandIn.NoSwitchNoTokenNoRequest`).
- Switch but no source, or a login file without an address: no request, logged once (MEASURED, two tests).
- Logs: only yes/no, event names, HTTP status and byte lengths; never a token, password, address or id.

## Integrator lines
- `runtime_quest` after `game::Start` has the libr15 bias, before friends/party Install:
  `evr::quest::social::Install(root, bias);`
- Supply friends' token (P2's waiting hook): `evr::quest::friends::SetTokenSource(&evr::quest::social::Token);`
- Optional (friends keeps its own `evr-friends-service`; to share one address file instead, P2's `Install` would
  read `evr::quest::social::ServiceBase()`). friends' `evr_social::AccountId()` returns 0 today
  (`friends_quest.cpp:289`); it should return `evr::quest::social::AccountId()` (a one-line change in P2's folder).
- CMake: `add_library(evr_quest_social STATIC features/social/social_token.cpp features/social/social_quest.cpp)`,
  include dirs `runtime/quest runtime/include runtime/src` + nlohmann/json, link the platform layer (evr::Http,
  evr::ReadFile) and log.

## Tests
`party/tests/run_container.sh` runs both folders' tests (one container; see party/README.md for the command).
`test_social_token` (pure: file formats, the cache with a fake clock/HTTP) and `test_social_standin` (a stand-in
token service on 127.0.0.1 inside a `--network none` container, real `evr::Http`). Counts: party/README.md.

## Check list for the owner's worn round (lane B14; the tab runs it, with his real config on the headset)
Order (each step adds one switch file in the EVR folder; read only `[EVR]` lines through the tag filter):
1. `evr-on-social` alone. Expect `social stage B on: source=game config; game config read (api=yes login=yes); address
   from game config`. The token is fetched on first use by a feature, so with no feature on nothing is sent yet.
   `login=no` = the config's login query has no `discordid`/`password` (Ducky's form is `auth=`): stop, nothing works.
2. + `evr-on-friends`. Expect `friends stage B on: roster worker started (address from social, N chars)`, then
   `social token exchange (game config) issued status=200` and `social token from game config (N bytes)`, then the
   friends roster counts. A wrong password: `social token exchange (game config) request-failed status=401` (or 403),
   retried every 60 s. An unreachable server: `request-failed status=0` and `[EVR.HTTP] POST failed (status 0): (reason
   withheld: it names the address)` or a reason without the host.
3. + `evr-on-regions`. Expect `regions: ready, stage B ON (evr-on-regions), address set (from social), token present`,
   then the guild list and live region labels (counts).
4. + `evr-on-invite` (create/join), last, and only with a person in the lobby.
Never leave a switch file in place after the round. Remove `evr-on-social` and everything stops.

## Check list for the headset lane (social prints only at Install)
1. Without any file: `[EVR] social stage B off (no evr-on-social): game config not read, no token, no request`.
2. Never switch it on against the real service in a test. With the switch and an `evr-social-gametoken` file
   only, and after a person queues for a match: `social token from game (N bytes)` settles that the game holds a
   token and where; no request is made unless `evr-social-service` also exists (do not create it).

## Could not port
- The password exchange from the game's config (by design). nEVR's token (no nEVR on Quest).
- Proof that any of the three sources is accepted by the real service: waits for the owner's choice of source.
