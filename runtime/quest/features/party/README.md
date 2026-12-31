# features/party: parties on the Quest (lane Y1)

## Default (since 2026-12-21, game/switches.h)
**On in every build, no switch** (the owner's rule, as on PC). Only missing pins keep it off (`party off: ...` in the log).
The lines below that speak of stage A, stage B and `evr-on-party` are how it was built and tested before.
- `MemberId(0)` is the login number from LoginSuccess (offset 24 of the message), so Atlas accepts it.
- `game.cpp` installs parties before its hooks: the game asks for the social object once, and asked too early it kept Meta's
  for the whole run, so no invite went out (seen on a headset 2026-12-22, fixed in 0.11.1).
- The tablet names a player in the lobby who is no friend by account number: invited with the game's own
  `SNSPartyInviteRequest` once the party exists (0.11.1; not yet tried between two players).
- An invite is answered with or without an account id, and an answer always takes it off the list: the game's popup stays up while
  the list has one (its script asks `InviteCount`, answers index count - 1). A create, join or leave with no reply ends after 10 s; an
  accept made meanwhile waits for it. A failed names request shows the invite at once, not after 3 s. Reported between two headsets
  2026-12-22 (popup would not close); tested with stand-ins, not yet between two players.
- Without a session (`features/login`) invites and names are not requested; the game's own party messages still go out.
- Measured off the headset: the 16 tests, and in the real game on an emulator `party on: social object ready, up to 10 members`.
  Not tested: a party between two headsets, or a headset and a PC.


PC original: `runtime/src/party/party_pc.cpp` (+ `party.h`, built always) and the platform-free
`runtime/src/party/party_rules.h`, which this folder uses UNCHANGED (`party/party_rules.h` on the include path).
Labels: MEASURED (run by lane Y1, script in port-scratch/Y1/ named), READ (`path:line`),
INFERRED, NOT FOUND. Libr15 = md5 2b58d424ad2be76fb2cc1b9a50004a77 (MEASURED, `verify_pins.sh`).

## What the PC feature touches, and the Quest counterpart

| PC (echovr.exe) | PC use | Quest symbol, vaddr | Args (Quest) | Confidence |
|---|---|---|---|---|
| Social accessor 0x1406169C0 | hooked: stock null -> our object (`party_pc.cpp:824-832`) | `CNSProvider::Social(unsigned long)` 0x0192fe20 | x0 handle -> x0 object | shape-matched (F1); HOOKED BY game.cpp: callback `OnSocialAccessor` |
| dispatcher 0x140F85480 | hooked: LoginSuccess = login peer; party replies eaten (`:834-856`) | `STcpBroadcasterData::Raise(CSymbol64, STcpPeer, const void*, u64)` 0x024fb39c | x0 this, x1 sym, x2 peer, x3 data, x4 size | shape-matched (F1), seen in game (B6); HOOKED BY game.cpp: callback `OnTcpRaise` |
| SendToPeer 0x140F8A9C0, vtable +0xA8 | called on frame (`:858-882`) | `SClientData::Send(STcpPeer, CSymbol64, const void*, u64, const void*, u64)` 0x024ff920, `_ZTV SClientData` 0x036a3118 slot 22 (+0xB0) | x0..x6, same 7 as PC | name + signature (MEASURED: dynsym, vtable via F1 lib.py `vt`, `dis3.sh`) |
| CJson load 0x1405F0BD0 | member/party data in (`:217-221`) | `CJson::DecodeFrom(const char*, u64)` 0x00fa7e8c | x0 json, x1 text, x2 n -> w0 0 ok | name + signature (MEASURED `dis4.sh`: json_loadb, returns 0 / error id) |
| CJson clear 0x1405ECE60 | (`:241-256`) | `CJson::Reset()` 0x00fa227c | x0 | name + signature (`dis1.sh`) |
| CJson serialise 0x1405F1DC0 + block reset/destroy | our data out (`:223-239`) | `CJson::EncodeToCompact(char*, u64&, u32, const char*) const` 0x00fa7e64 -> EncodeTo 0x00fa7a38 | x0 json, x1 buf, x2 &size (in cap, out len), w3 0, x4 "" -> w0 0 ok | name + signature (MEASURED `dis1.sh`/`dis4.sh`); no CString block needed |
| own-account reader 0x140618690 + lobby offsets (`:488-540`) | our MemberId = game's login number | not needed: read from LoginSuccess, offset 24 | | done |
| CNSISocial slots (75, `:734-811`) | the object's vtable | `_ZTVN10NRadEngine10CNSISocialE` 0x0365e638, 76 slots | ids returned in x0 | MEASURED by symbol per slot (`dis1.sh`) |

Object layout: the Quest base class `CNSISocial` writes the same offsets as the PC object (Initialize memcpy's
0x1e0 = 15 x 0x20 callbacks to +0x8; Reset: +0x1f0 CJson, +0x200/+0x204, +0x248 member CJson array of 16 B, +0x260
uuid, +0x270, +0x278, +0x27a, +0x27c flags; EnterLobby/ExitLobby the same fields) — MEASURED (`dis2.sh`).
Slot map: PC slots 0..10 unchanged; Quest 11 and 12 are the two Itanium destructors; PC n >= 11 is Quest n+1
(Initialize 9, Reset 13, Update 14 as F1 found; SetJoinPolicy 17, MemberName 29, DismissInvite 75 checked by name).
Overloads follow the Quest symbols: OpenNewSendInviteUI(local) 40, (local, target) 41; OpenPartyUI(local) 43,
(local, target) 44 (MSVC lists overloads reversed). `CNSISocial::FriendId` is `mov x0, xzr; ret`, so id getters
return in x0 (INFERRED for Host/MemberId from that). EnterOfflineLobby = EnterLobby(uuid, sym, 0xFFFF, type, 1)
(MEASURED, `verify_pins.sh`). The delegate's inner layout {instance, method[16], proxy at +0x18} is INFERRED from
the PC; a callback is only called when its proxy lies in libr15's code range.

CSymbol64 constants: the 39 SNS party message symbols and LoginSuccess 0xa5acc1a90d0cce47 are `party_rules.h`'s
(READ `:85-128`), checked against Atlas's tokens by the unchanged PC test `SymbolsAreAtlasTokens` (MEASURED pass).
Whether the Quest build ships each hash in echo-symbols' Quest list: NOT checked (budget). Resources edited: none.

Requests sent (all stage B only): SNS party messages on the game's OWN login connection (`SClientData::Send`,
peer from LoginSuccess; payloads `party_rules.h`); `POST <base>/v2/rpc/party/invite?unwrap` and
`/v2/rpc/party/names?unwrap` with Bearer, through friends' `evr_social::CallRpc` (address: friends'
`evr-friends-service`; token: `features/social`).

## Lane B10's changes (from lane Y2's party-quest-design.md, port-scratch/Y2/)
- Accessor rule, stage B only (`Accessor`, `SetStockSocialVptr`): ours when the stock object is null OR its vptr equals
  libpnsovr base + 0x6a1478 (`CNSOVRSocial`); any other non-null object is kept and logged once. With libpnsovr not
  found the vptr is unknown (0) and every non-null stock object is kept.
- Slot 30 is `LocalId(index)` on Quest (0 for index 0, 0xFFFFFFFF otherwise; libpnsovr 0x20527c), not PC's
  `MemberVisible`.
- libpnsovr pin (`party_pins.h`): md5 575ff7949e92900f8f5324436a5c33f9; the copy inside the installed app has this
  md5 (MEASURED, B10 `rpns.sh`, `adb shell md5sum <app>/lib/arm64/libpnsovr.so`).
- Stage-A observers of the stock object (default on; off with the file `evr-nohook-partyobs`, MEASURED): at the
  accessor call the vptr as module+offset and match yes|no; when it matches, about 1 s later the 15 callback proxies
  (set, in libr15 code, in libpnsovr code), and at t+0 then every 10 s for 60 s `ovr_IsPlatformInitialized` (only if
  it resolves in the already loaded `libovrplatformloader.so`, RTLD_NOLOAD), room id nonzero yes|no (+0x2a8), member
  count field (+0x204) and host index (+0x2b0). After that minute, for the whole session (lane B13): the frame pass
  reads the same four at most once a second and logs them, marked `(changed)`, only when one of them CHANGES (the same
  no-ids rule: the room id only as nonzero yes|no; the same off file). Offsets confirmed in libpnsovr: object 0xbb0 bytes (InitGlobals'
  allocation at 0x2074fc), getters Id 0x205258 and Host 0x2051fc. Every read is `process_vm_readv`; nothing is written.
- MEASURED in the game (B10 L1/L2, base.apk 53975790, libr15 2b58d424): `vptr = libpnsovr+0x6a1478 (match yes)`,
  object on the heap; callbacks 15/15 set, 15 in libr15 code, 0 in libpnsovr; platform initialised yes at every
  sample; room id nonzero no at every sample; member count field 0 at t+0, 1 from t+10 s; host index 0.

## Shape and gates
- Stage A (default): no hook of its own. Logs, through game.cpp's detours, whether the stock Social accessor returns
  an object, and LoginSuccess / party-reply symbols + sizes (first 32 each). Changes nothing, sends nothing.
- Stage B: `evr-on-party` AND an account id from `features/social` (`evr-social-account` or `evr-social-login`)
  AND all 4 pins + the SClientData vtable check. Missing any: nothing handed to the game, nothing sent, logged once.

## Integrator lines (game/game.cpp owns both hooks; runtime_quest.cpp the order)
- After `social::Install`: `evr::quest::party::Install(root, bias, textLo, textHi);` (libr15's r-x range).
- `DSocial`: `Ret r = Orig(kSocial, EVR_PASS); r.x0 = evr::quest::party::OnSocialAccessor(r.x0); return r;`
- `DTcpRaise`, before Orig: `if (evr::quest::party::OnTcpRaise(a0, a1, a2, a3, a4)) return Ret{0, 0};`
- Frame detour, x1 == 0 pass: `evr::quest::party::OnFrame(game);` (and `friends::OnFrame()` before it).
- The Social hook must be installed before `CR15NetGame::Initialize` runs (it is called once there).
- CMake: `add_library(evr_quest_party STATIC features/party/party_object.cpp features/party/party_quest.cpp)`,
  include dirs `runtime/quest runtime/include runtime/src` + nlohmann/json; link evr_quest_social, friends, log.

## Tests (MEASURED, `Y1/test.sh` -> `party/tests/run_container.sh`, arm64 container, `--network none`)
Command (Mac): `docker run --rm --network none --platform linux/arm64 -v <clone>:/src:ro -v evrq-y1-b:/b
-v evrq-p2-b:/seed:ro rust@sha256:af306cfa... bash /src/runtime/quest/features/party/tests/run_container.sh`.
Run 2026-12-20T05:35:37Z:
- PC `runtime/tests/party/test_party_rules.cpp`, unchanged: 20/20 pass.
- `social/tests/test_social_token`: 7/7. `social/tests/test_social_standin` (stand-in token service on 127.0.0.1,
  real `evr::Http`): 5/5; its log lines hold only yes/no, status and byte lengths.
- `party/tests/test_party_object` (stand-in game: fake CJson, fake login connection, fake callbacks, stand-in
  roster): 11/11 — invite creates the party and goes out on Frame only after LoginSuccess, CreateSuccess is taken and
  fires callback 0, Host/MemberId/FriendId return in x0, no account id or not-a-friend = nothing queued, unknown
  connection = nothing sent, callbacks outside game code are not called, member data written by the game is shared.
- Planted bug (Host returns 0, in a copy): exactly 1 test fails (`InviteCreatesTheParty...`), 10 pass.
- Lane B10, run 2026-12-20T06:4xZ (B10 `test.sh`, same runner): `test_party_object` 15/15 (Y1's 11 + 4 new:
  `AccessorReplacesTheStockCNSOVRSocial`, `AccessorKeepsAnUnknownStockObject`, `AccessorNullGivesOursWhateverTheVptr`,
  `Slot30IsLocalId`); PC 20/20, social 7/7 and 5/5. Planted bugs: Host 0 fails only `InviteCreatesTheParty...`;
  slot 30 returning 0 fails only `Slot30IsLocalId`; the accessor keeping every stock object fails only
  `AccessorReplacesTheStockCNSOVRSocial`. Both static libraries build with `-Wall -Wextra -Werror`.
- arm64 Linux static libraries with `-Wall -Wextra -Werror`: `libevr_quest_social.a`, `libevr_quest_party.a`.
- NDK r27c (`evrq-ndk` on the build machine, `Y1/ndk.sh` + `ndk_inner.sh`, `party/tests/pack.sh` packs the sources), 2026-12-20T05:36:11Z: all 4 files
  compile with `-Wall -Wextra`, 0 warnings, both `-fexceptions` and `-fno-exceptions`; ELF64 AArch64;
  `libevr_quest_social.a` + `libevr_quest_party.a`. Undefined symbols left for the final link: `evr::Http`,
  `evr::ReadFile`, `log::Log` (base runtime) and `evr_social::{Friends, RefreshSoon, CallRpc, InviteToParty}` +
  `Roster::{Find, IdAt, Online}` (features/friends).

## Check list for the headset lane
1. Boot, menus: `party observe: Social accessor returned an object` (MEASURED, lanes B8 and B10). The object is
   libpnsovr's `CNSOVRSocial` (MEASURED by lane B10 in the game: `stock social vptr = libpnsovr+0x6a1478 (match yes)`,
   on the heap, all 15 callbacks set and in libr15 code; Meta's platform reports initialised; the stock room id stays
   zero for a minute). Its party is Meta rooms, which the EVR backend cannot serve, so stage B follows lane Y2's pick
   (a): the accessor hands the game OUR object when the stock one is null or carries that vptr, and returns any other
   object untouched (logged once). The stock object stays built and inert. No person needed.
2. Login: `party observe: LoginSuccess sym=0xa5acc1a90d0cce47 size=N` settles that the login rides the Raise path.
3. Party replies appear only after someone uses the PARTY tab (a person in the headset): `party observe: party reply`.
4. Switch order, only against a stand-in (never the real service): `evr-on-social` + `evr-social-account`, then
   `evr-on-party`; expect `party social object initialised (... callbacks 15 set, N in game code)`: N must be
   the set count, else the delegate layout differs and callbacks are skipped.
5. One headset proves: the object is taken, the tab opens, a Create goes out and CreateSuccess comes back (one
   member). Two players (two headsets or a PC peer) are needed for invite/accept, join, member data, kick, pass.

## Could not port
- Proof in the game: waits for the headset lane (check list). The delegate layout: waits for line 4.

## Leader changes and coming back from a match

- The game keeps the leader from searching ("Party Member In Match") while any member's `matchtype` is a match
  (echovr.exe 0xd9dd00, 0x1b63b0). Atlas writes that key and the member's runtime says `evr|matchtype`; the one that
  changed last counts (`MemberPlaces`). A terminal never takes the text off by itself: it is taken off when a member is
  back, and when the leader changes.
- A leader who hands over drops their own party data and whatever they held from an earlier time as a member: the game
  follows the `lobbyid` in it. A new leader shares theirs at once, so Atlas sends everyone the new leader's lobby.
- The game tries a lobby once and then waits for the leader's next one: after a refusal by the game server
  (`LobbyJoinRejectedCB`), and after one by Atlas (`LobbySessionFailureCB`) if that names the lobby. Atlas names the group
  there, so a member asked for a full match again and again; `party/full_lobby.h` puts the lobby's ID in.
