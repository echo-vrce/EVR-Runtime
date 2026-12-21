# features/social: the runtime's own sign-in on the Quest (lane Y1)

PC original: `runtime/src/social/social_pc.cpp` + `social.h`. On the Quest, `social.h`'s roster, `CallRpc` and
`InviteToParty` are already defined by `features/friends/friends_quest.cpp` (lane P2). This folder adds what
friends left waiting: **the token**, **the service address for it**, and **the account id** that parties need.
Labels: MEASURED (run by lane Y1, script named), READ (`path:line`), INFERRED, NOT FOUND.

## What the PC feature touches, and the Quest counterpart

| PC | What the PC does | Quest | Confidence |
|---|---|---|---|
| game `_local\config.json` (`social_pc.cpp:72-96`) | reads `apiservice_host`, and the discord id + password out of `loginservice_host` | **never read** (it holds the owner's password). Replaced by the runtime's own files, below | design |
| `POST <apiservice_host>/evr/runtime/token` body `{"discord_id","password"}` (`:320-321`) | gets `access_token`, `expires_in`; refresh 120 s early, retry after 60 s (`:30-32`, `:313-342`) | ported unchanged in `social_token.cpp` (`TokenCache`), address from `evr-social-service`, credentials from `evr-social-login` | READ + MEASURED (tests) |
| nEVR's `TokenAuth_GetToken` export (`:204-219`) | uses nEVR's sign-in token when nEVR is loaded | no nEVR on Quest (NOT FOUND: no such export in libr15's .dynsym, `syms.sh`) | n/a |
| `AccountId()` (`:290-296`) | discord id from the config, else nEVR's | `evr-social-account`, else line 1 of `evr-social-login` | design |
| game global `CNSLoggedInUserAccessToken` (hash 0xdcbf969253dc35f8) | PC: not used by social (the queue uses it) | optional third token source: `CEnvironment::GetGlobal` 0x00f92f2c (CALLED, not hooked) with the env pointer at libr15+0x3761210, object non-null and `[obj+0x30] != 0`, then `CMemBlock::GetString(obj)` 0x011dc1d4 (`ldr x0,[x0]; ret`) | env slot and call shape MEASURED (`look5.sh`: Join 0x12b22a0-0x12b2318 `ldr x0,[x23,#0x210]` with x23 = page 0x3761000; GetGlobal; `ldr x8,[x21,#0x30]`; `mov x0,x21; bl GetString`). That this token is accepted by the community service: NOT FOUND |

CSymbol64: 0xdcbf969253dc35f8 is named "CNSLoggedInUserAccessToken" by echo-symbols (READ by lane F1,
`subsets/hash_lookup.json`) and is a literal in libr15 at 0x2bb1c48 (F1, MEASURED there). Resources edited: none.

## Token source: what I chose and why (OPEN POINT for the owner)

The PC signs in with the password read from the game's config. On the Quest that is refused by design. Three
sources, tried in this order, each OFF unless its file exists and `evr-on-social` exists:
1. **`evr-social-token`** (CHOSEN as the primary): a token issued to this player, one line. The runtime sends
   nothing to get it and holds no password. Its weakness: someone has to issue it and refresh it (how the service
   issues one outside the game is NOT FOUND here; a device sign-in like nEVR's would be the natural way).
2. **`evr-social-login`**: discord id + password in the runtime's OWN file, exchanged exactly as on PC. Works
   with today's service route, but it is a second copy of the password on the headset.
3. **`evr-social-gametoken`** (empty file): the token the game itself holds after ITS login. Nothing extra is
   stored, but the token is whatever the game's matchmaker receives (on this build the matchmaker host was
   rewritten to `https://127.0.0.1:9`, FOUND-F1 section 5), so whether the community service accepts it is
   unknown; and it is held only after a queue Join (B6 saw 0 GetGlobal calls for that hash in the menus).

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

## Check list for the headset lane (social prints only at Install)
1. Without any file: `[EVR] social stage B off (no evr-on-social): no token, no request`. Settles: off by default.
2. Never switch it on against the real service in a test. With the switch and an `evr-social-gametoken` file
   only, and after a person queues for a match: `social token from game (N bytes)` settles that the game holds a
   token and where; no request is made unless `evr-social-service` also exists (do not create it).

## Could not port
- The password exchange from the game's config (by design). nEVR's token (no nEVR on Quest).
- Proof that any of the three sources is accepted by the real service: waits for the owner's choice of source.
