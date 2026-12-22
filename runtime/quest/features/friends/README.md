# The FRIENDS panel on the Quest (lane P2, stage 3, 2026-12-20)

**Since 2026-12-21** the panel itself is in the menu, on by default, off with `evr-off-friendspanel` or `evr-off-cdn` (its pictures come from the CDN):
`panel_quest.cpp` over the PC's own edits (`runtime/src/friends/friends_edits.h`), with profile page, remove friend and invite. Pictures
are packed to ASTC on the headset (`astc_encode.h`). Where the text below says a part of the panel "waits", it is this file that has it now.
Tested on the arm64 emulator; not seen on a headset.

## Default (since 2026-12-21, game/switches.h)
At **stage B by default**: `evr-look-friends` puts it back to stage A (look only). stage B by default (the roster request, with social's token). NEW: `evr-off-friends` puts it back to stage A (observers, no request). `evr-on-friends` is still accepted and changes nothing. Off beats on when both files exist. The decision is made in ONE place, `runtime/quest/game/switches.h` (tested by `tests/switches_test.cpp`); where older text below says stage B needs `evr-on-friends`, read it as this default.


Port of `runtime/src/friends/` + `runtime/src/social/` (PC) to the Quest, proven OFF the headset. Labels: MEASURED (run,
and what), READ (`path:line`), INFERRED (from what), NOT FOUND (what was searched).

## What is here

| File | What |
|---|---|
| `friends_pins.h` | six libr15 pins in `game/pins.h`'s Pin format + first four words + confidence + behaviour offsets |
| `friends.h`, `friends_quest.cpp` | `evr::quest::friends::Install(root, libr15Bias)`; stage A observers; stage B roster worker; the Quest definitions of `runtime/src/social/social.h` (the panel's data model and service calls) |
| `friends_roster.h`, `friends_roster.cpp` | platform-free: the service address parse, the `/v2/friend` parse into `evr_social::Roster`, one fetch with the HTTP function passed in |
| `tests/test_friends_roster.cpp` | 12 gtest cases, fake HTTP |
| `tests/test_friends_standin.cpp` | 4 gtest cases: an in-process stand-in server on 127.0.0.1 + the Quest's real `evr::Http`, and Install's stage-B gate end to end |
| `tests/run_container.sh` | all tests + a planted bug + the static library, in an arm64 container with `--network none` |

Shape (RULES-STAGE3B): stage A = two pass-through observers, installed by default. Stage B = the roster worker, only
when the file `evr-on-friends` exists in the EVR folder. Because stage B calls a server it also needs the file
`evr-friends-service` (one line, `http(s)://host[:port]`); without it no request is made, even with the switch file, and
one line says so. A token is needed too and none exists on Quest yet (below): with none, no request either. Rule 12:
stage B sends friends calls to the backend, so it stays off and is never switched on in a headset test.

## 1. Every game function the PC feature uses, and its Quest answer

PC addresses READ in `runtime/src/friends/friends_panel_pc.cpp` (lines given). Quest vaddr, size, name, first words:
MEASURED from `port-scratch/S/libs/online-n1/libr15.so` .dynsym by lane P2's `pins.py`; registers
MEASURED from `/usr/bin/objdump -d` of the entry (lane P2's `dis.sh`), unless the row says otherwise.

| PC function (where) | What the PC code does with it | Quest symbol, vaddr | Arguments at entry | Confidence / status here |
|---|---|---|---|---|
| `CR15DynLoadTextureBehavior` init, echovr.exe 0x140c3ebd0 (`:40-48`, hooked `:231`) | hook; after the original, captures the behaviour keyed by the element name in `*(*(b+0x50))` | `CR15DynLoadTextureBehavior::Initialize(SCompactPoolHandle,u16,CUICanvasInstance*,SUI2Primitive*)` 0x020f2ebc (628 B) | x0 this, w1 handle (stored +0x44), w2 u16 (+0x40), x3 canvas instance (+0x48), x4 primitive (+0x50); returns w0 | name + signature. OBSERVER (stage A) |
| `CR15DynLoadTextureBehavior::SetTexture`, 0x140c42a20 (`:32-39`, called `:191`) | called to show a served picture: unloads, stores the name at +0x68, loads through the customization at +0x60 | `CR15DynLoadTextureBehavior::LoadAndApplyTexture(CSymbol64)` 0x020f31c8 (360 B); no `SetTexture` symbol (NOT FOUND, regex `CR15DynLoadTextureBehavior\d+SetTexture`) | x0 this, x1 texture; reads +0x60 (`ldr x8,[x19,#0x60]`), stores x1 at +0x68 (`str x20,[x21,#0x68]!`): the PC offsets | name + signature. OBSERVER (stage A); the call waits for a served texture (section 6) |
| `CResourceManager::AddPackage` (`friends_install_pc.cpp:26`, via `evr::OnStockPackagesAdded`) | mounts the pictures set after the stock sets | 0x02543238, `game/pins.h:41` | x0 this, x1 set, x2 root (`game/pins.h:40`) | name + signature; already hooked by the base runtime (`game.cpp` DAddPackage). Not used: waits (section 6) |
| `CFileTypes::GetOutputDirectory` (Quest only) | the Quest AddPackage ignores its root and builds paths from this (READ `runtime/src/quest/friends/friends_hooks_quest.cpp:13-17`) | 0x11ebfd0, JUMP_SLOT 0x36ed5b8 (READ, same file `:15`; not re-measured) | x0 this; returns const char* | name. Not used: waits |
| `SendComponentEvent` (`friends_install_pc.cpp:46`, `evr::OnComponentEvent`) | every event before the game: row clicks, INVITE FRIENDS, pop-up buttons; rewrites the event's symbol (`menu_friends_profile.cpp:339-341`) | 0x01807264, `game/pins.h:47` | x0 space, x1 `SComponentEvent const&`, w2 flags (`game/pins.h:46`) | name + signature; the base runtime's DSendComponentEvent sees it. Integrator line below |
| frame tick (`friends_install_pc.cpp:45`, `evr::OnFrame`) | once per frame: Adopt the roster, rows, pop-up, pictures | `CR15Game::Update` 0x011fd81c (`game/pins.h:43`); 4 calls per pass, count x1 == 0 (READ FOUND-F1 / RULES-STAGE3B) | x0 this, x1 0..3 | name; the base runtime's DR15GameUpdate. Integrator line below |
| UI text writer (`evr_compat.h:55-58` → `evr::PostUiText`) | rows' names/status, pop-up texts | `CCanvasUICS::SetText` 0x0139111c (`game/pins.h:58`) + `CComponentHandle<CCanvasUICS>::Find` 0x016fe628 (196 B) + `::RefreshCache` 0x012da698 (568 B) to get the canvas and pool handle | SetText: x0 canvas, w1 pool handle, x2 item, x3 text (`game/pins.h:57`); Find/RefreshCache layout READ in `runtime/src/quest/friends/friends_quest_pins.h:5-10,24-28` | name. Pinned in `friends_pins.h`, NOT called: waits for a Quest UI text writer |
| pictures by element (Quest design, `friends_quest_pins.h:5-10`) | `ElementID` then `FindBehavior` then `LoadAndApplyTexture` (what the game's own `CR15DynLoadTextureBehaviorNode::Enter` 0x01fa5bb8 does) | `CCanvasUICS::ElementID` 0x013931b0 (28 B), `CCanvasUICS::FindBehavior(CSymbol64,SUIBehaviorID)` 0x0138ff74 (204 B) | READ in `friends_quest_pins.h:29-32,64-68`, not re-disassembled | name. Pinned, NOT called |
| resource override, DDS buffer 1 (`friends_panel_pc.cpp:209`, `RegisterResourceOverride`) and the seven transforms (`friends_panel_resources.h:7-10`) | serves the avatar payloads; rebuilds the panel canvas, the pop-up and `mnu_master` from delivered bytes | `CGTextureResource::Attach` 0x018e75c4 (vtable+0x50 on Quest) (READ RULES-STAGE3B line 4) | not disassembled here | NOT ported: waits for a Quest resource layer |
| game memory reads (`evr::IsReadable`, `:85-91`, `:152-157`) | safe reads of behaviours and events | `process_vm_readv` on our own process (`friends_quest.cpp` SafeRead) | | ported |

The five pins shared with the earlier attempt (`runtime/src/quest/friends/friends_quest_pins.h:25-35`) match the file
word for word (MEASURED, `pins.py` output, same four words each).

## 2. Every HTTP request the feature makes

`<base>` on PC: `apiservice_host` of the game's `_local\config.json` (READ `runtime/src/social/social.h:3-5`). Token on PC:
nEVR's `TokenAuth_GetToken` export when nEVR is loaded, else `POST /evr/runtime/token` (READ
`runtime/src/social/social_pc.cpp:298-343`). On Quest: `<base>` = the one line of `evr-friends-service` in the EVR folder,
absent by default (the game's config.json carries the player's password and is never read); token = whatever
`SetTokenSource` is given, and nothing gives one yet.

| # | Method, path | Sends | PC source | On Quest | Backend sees it? |
|---|---|---|---|---|---|
| 1 | `POST <base>/evr/runtime/token` | `{"discord_id","password"}` from the game config, no Bearer | `social_pc.cpp:320-321` | NOT ported (would need the password) | yes |
| 2 | `GET <base>/v2/friend?limit=100&state=0` | Bearer | `social_pc.cpp:150` (roster) | PORTED, stage B (`friends_roster.cpp` FetchRoster), cap 256 KiB | yes |
| 3 | `GET <base>/v2/friend?limit=100` | Bearer | `menu_friends_avatars.cpp:257`, `menu_friends_profile.cpp:272` | not ported (pictures, profile) | yes |
| 4 | `GET <avatar_url>` rewritten to `.png?size=128` | nothing (no Bearer) | `menu_friends_avatars.cpp:95-103,284` | not ported | no: Discord's CDN |
| 5 | `GET <base>/v2/account` | Bearer | `menu_friends_profile.cpp:240` | not ported | yes |
| 6 | `POST <base>/v2/rpc/player/profile?unwrap` | `{"user_id","group_id"}`, Bearer | `menu_friends_profile.cpp:299` | not ported | yes |
| 7 | `DELETE <base>/v2/friend?ids=<id>` | Bearer (removes a friend) | `menu_friends_profile.cpp:325` | not ported | yes, CHANGES state |
| 8 | `POST <base>/v2/rpc/party/invite?unwrap` | `{"user_id"}`, Bearer (sends an invite) | `social_pc.cpp:345-386` | `evr_social::InviteToParty` defined (no caller on Quest) | yes, CHANGES state |

Plainly: every request except #4 goes to the community service (Atlas, the game's backend). With the stage B switch off
(the default), or no address, or no token, the Quest code makes NONE of them (MEASURED, tests below).

## 3. Builds and tests (all MEASURED, 2026-12-20T05:00Z-05:02Z)

- arm64 Linux container (`rust@sha256:af306cfa…bfe0`, gcc 12.2, `--network none`; crates fetched once by
  `cargo fetch --locked` into the build volume): `tests/run_container.sh`. Command, from the repo root:
  `docker run --rm --network none --platform linux/arm64 -v "$PWD":/src:ro -v <vol>:/b -v <seed vol>:/seed:ro rust@sha256:af306cfa71d987911a781c37b59d7d67d934f49684058f96cf72079c3626bfe0 bash /src/runtime/quest/features/friends/tests/run_container.sh`
- The four existing tests, unchanged: `test_ui_canvas` 11 passed / 5 skipped, `test_friends_canvas` 5 / 3,
  `test_friends_level` 6 / 1, `test_friends_package` 7 / 2; all exit 0. The skips need stock game files
  (`NEVR_UI_CANVAS_CORPUS` and the like), the same as on PC.
- New: `test_friends_roster` 11 / 11; `test_friends_standin` 4 / 4 (the roster filled from the stand-in through the real
  `evr::Http`, exactly one `GET /v2/friend?limit=100&state=0` with `Bearer <token>`; a cut-off JSON answer and a 500
  leave the old roster; an answer 1,023 bytes over the 262,144-byte cap gives `too_big` (evr::Http logged "body larger
  than 262144 bytes"), one 77 bytes under it is accepted (sizes computed from the test's strings); Install: no switch -> no worker, switch without address -> no worker, address without token -> zero
  requests in 500 ms, a token -> roster in `evr_social::Friends()` after `OnFrame`).
- Planted bug (online-first sort reversed in a copy): `FriendsParse.MutualOnlyOnlineFirstThenName` FAILED, exit 1.
- Static library, arm64 Linux (gcc): `libevr_friends_quest.a`. NDK r27c (clang 18.0.3, `aarch64-linux-android29`) in
  `evrq-ndk` on the build machine: both units with `-fexceptions` and with `-fno-exceptions`, 0 warnings;
  `libevr_friends_quest.a` 793,800 B (md5 9fac9565…, `-fexceptions`), 494,414 B without exceptions. Undefined symbols left for the runtime: `evr::Http`, `evr::ReadFile`,
  `evr::quest::hook::Install`, `evr::quest::log::Log`.

## 4. What the integrator adds (exact lines)

`runtime/quest/CMakeLists.txt`, after `add_library(evr-runtime ...)` (the platform layer must be wired first; it is not
yet, RULES-STAGE3):

    add_subdirectory(platform)   # evr_quest_platform (evr::Http, evr::ReadFile), if not already added
    include(FetchContent)
    FetchContent_Declare(evrq_json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_MakeAvailable(evrq_json)
    add_library(evr_quest_friends STATIC features/friends/friends_roster.cpp features/friends/friends_quest.cpp)
    target_include_directories(evr_quest_friends PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../src)
    target_link_libraries(evr_quest_friends PUBLIC evr_quest_core evr_quest_platform nlohmann_json::nlohmann_json)
    target_link_libraries(evr-runtime PRIVATE evr_quest_friends)

`runtime/quest/game/game.cpp`: `#include "features/friends/friends.h"`; at the end of `Work`, after
`log::Log("hooks %d/%d installed", ...)`: `evr::quest::friends::Install(root, m.bias);`. In `DR15GameUpdate`, before
`return`: `if (a1 == 0) evr::quest::friends::OnFrame();` (only matters with stage B on).
No second inline hook on AddPackage or SendComponentEvent: the base runtime owns those entries; the panel's event and
package work (when it is ported) is a call from those detours, like OnFrame.

## 5. Check list for the headset lane (stage A only; never create `evr-on-friends` on the headset, rule 12)

Read through the `[EVR]` filter only. Open the main menu, then the FRIENDS panel (the SEASON INFO card) and a row.

1. `friends hook DynLoadInit ok at libr15+0x20f2ebc (observer)` and `... DynLoadApply ok at libr15+0x20f31c8`, then
   `friends observers 2/2`, then `friends stage B off (no evr-on-friends): no request will be made`. Confirms: both pins
   resolve by dlsym at bias+vaddr, first words match, hooks take. A `not used` / `refused` line refutes that row.
2. `friends DynLoadInit #n ... result=0` lines while menus load, each with `custom=` non-zero and `prim.word0=`. Confirms
   the register order (x0 this ... x4 primitive) and that +0x60 is set by Initialize as on PC. If `prim.word0` values are
   CSymbol64 element names (compare with the PC's avatar element names hashed by `evr::Symbol64`), the PC capture key
   (`*(*(b+0x50))`) holds on Quest; otherwise the element must come from ElementID/FindBehavior (the earlier design).
3. `friends DynLoadApply #n behaviour=... texture=0x...` when a dynamic texture changes: the texture value must equal
   `tex=` of a later Init/Apply line for the same behaviour (the +0x68 store). Confirms LoadAndApplyTexture = PC SetTexture.
4. Behaviour addresses across lines: the differences between entries of one canvas tell the Quest stride (PC 0x78,
   `friends_panel_pc.cpp:67`); multiples of one value support the PC's search-around-the-hint; scattered values refute it.
5. No `friends roster` line at all, and the game behaves as without the runtime (pass-through). Any `friends roster`
   line on the headset means stage B ran: stop and report.

## 6. What could NOT be ported yet, and what each waits for

- Rows and pop-up texts: wait for a Quest UI text writer (SetText 0x0139111c is pinned in game/pins.h; Find/RefreshCache
  are pinned here) and an event hook that can rewrite (`menu_friends_pack.cpp`, `menu_friends_profile.cpp` link against
  this folder's `evr_social` once `evr::PostUiText` and the event layout exist on Quest).
- The panel canvas, the pop-up and `mnu_master` edits (seven transforms) and the avatar payloads: wait for a Quest
  resource override/transform layer (CGTextureResource::Attach 0x018e75c4, F1) and an ASTC texture writer (the earlier
  attempt says the Quest slots are ASTC 8x8, READ `runtime/src/quest/friends/friends_quest.h:6`; the PC writes BGRA DDS).
- The pictures set's AddPackage: waits for a call from the base AddPackage detour plus a GetOutputDirectory hook (the
  Quest AddPackage ignores its root, READ `friends_hooks_quest.cpp:13-17`).
- Every request except the roster (#3-#8): waits for the above (they feed the pictures and the pop-up).
- A token (all requests): waits for a Quest login-token source; the PC's routes (nEVR export, password POST) do not
  exist or are not allowed on Quest. `SetTokenSource` is the seam.
- The service address: by design an owner-placed file until a safe source (not config.json) is decided.
