# features/veilnet: VeilNet over the game's broadcaster, STAGE A ONLY (lane VS1, 2026-12-21)

## Default (since 2026-12-21, game/switches.h)
Unchanged: stage A by default; stage B only with `evr-observe-veilnet` (`evr-on-veilnet` decides nothing today). The decision is made in `runtime/quest/game/switches.h`.


Look only: two pass-through hooks on the game's own message broadcaster and a once-a-second look at the netgame,
behind the switch file `evr-observe-veilnet`. It SENDS NOTHING, registers no listener, takes no lock, changes no
argument and no result. Stage B (sending PC's VeilNet packets over the game) is NOT built: its plan is at the end.
Labels: MEASURED (run by lane VS1, says what), READ (path:line), INFERRED (from what), NOT FOUND (what was searched).
Every game address and offset here is STATIC (lane VN1's read); NOTHING of it has run in the game yet.

| File | What |
|---|---|
| `veilnet_pins.h` | the six pins (2 hooked, 4 called) with all 16 bytes, the data offsets, the hash-check address |
| `veilnet_core.h/.cpp` | PC constants (VEILNET_MSG, SPeer sentinels, PC's combat gate), the bounded tables, every line's text |
| `veilnet_quest.h/.cpp` | `evr::quest::veilnet::Install(void* libr15, uint64_t bias, const std::string& root)`, `InstallAt` (stand-ins), the two detours, `OnFrame(void* r15game)` |
| `tests/` | `run_container.sh`, `test_veilnet_core.cpp`, `test_veilnet_standin.cpp`, `standin_bcast.S` |

Source of the facts: CH/memos/evr-runtime-quest-port-2026-12-20-finds/VN1-veilnet-quest-finds-full.md (VN1) and
`VN1-pins.tsv`; the PC code it mirrors later: `runtime/src/combat/veilnet.cpp` (VEILNET_MSG :964, PEER_* :967, the
send :1038, the delivery gate :1047-1063, the combat types :568-573, the maps :612-613).

## Switches (files in the EVR folder)
- none (default): ONE line `veilnet off (no evr-observe-veilnet in the EVR folder): no pin read, no hook`. No dlsym, no
  memory read, no hook; `OnFrame` returns at its first atomic load.
- `evr-observe-veilnet`: the six pins are checked; ANY mismatch (dlsym != bias + vaddr, or the first 16 bytes differ
  from VN1's words) logs which pin and installs NOTHING. Then the two hooks and the netgame look.
- `evr-nohook-BcastDeliver`, `evr-nohook-BcastSend`: skip that hook (the other and the netgame look stay).
- `evr-disable` (runtime-wide) still wins; `evr-off-guard` makes the guarded reads plain reads (crash/guard.h).

## Item 1: Ducky's runtime against these entries (READ; answer: no check, no patch; the inline patch can live there)
Searched (lane script `VS1/s1.sh`, output `VS1/s1.out`): Ducky's runtime sources `ducky/native/afkxr/` (incl.
`shipped_rt/`), `ducky/runtime/native/`, `ducky/tools/ecbnative/`, `quest_combat_port/`, `release/` for both vaddrs
(and the next 16 bytes), both mangled names, both PLT stubs (Send 0xf02de0, InvokeListeners 0xf1acd0) and both JUMP_SLOTs
(MEASURED `objdump -R`: Send `r15+0x36d8dd8`, InvokeListeners `r15+0x36e4d50`).
- NOT FOUND: no code word check, no patch, no slot swap on either function, their first 16 bytes or their slots. The only
  hit is a comment naming InvokeListeners as a caller up the stack of a voice crash (`shipped_rt/afk_voipdrop.cpp:3`;
  that module swaps ReceiveVoip's slot `r15+0x36c5d80`, :4, far downstream).
- Neighbours, none on our bytes: `shipped_rt/afk_tap.cpp:8-14` wraps the GOT words of the `CBroadcaster::ListenProxy<>`
  templates, i.e. the LISTENERS that InvokeListeners calls (downstream of our entry hook; both see the same call);
  `shipped_rt/afk_peerclamp.cpp:8-9` swaps `SBroadcasterData::CleanupPeers`' slot (TEST ONLY); `shipped_rt/afk_match.cpp:419`
  calls `CR15NetGame::Broadcast<SR15NetComponentEvent>` by dlsym, which reaches Send through its PLT, so with the send
  hook on, Ducky's own match sends pass through our observer (and are logged within the 24-call bound if they use the
  netgame's handle). Lane B15 found the same picture for the other hooked entries (only AddPackage is code-checked).
- So the engine's normal patch at the entry is kept (no import-slot route needed). Our own guarantee on top: the pin
  check reads the first 16 bytes IN MEMORY at install; if anyone (Ducky, a future module, a second Install) has patched
  an entry, the words differ and the whole feature installs nothing (MEASURED in the stand-in test
  `NohookFileSkipsThatHookOnly`: a second install over our own patch is refused by the pin check).

## The pins (VN1 sec. 7, `VN1-pins.tsv`; all name + signature + register use, MEASURED by VN1 statically)
| Label | Quest symbol, vaddr, size | Use | First 16 bytes |
|---|---|---|---|
| BcastDeliver | `SBroadcasterData::InvokeListeners` 0x0250bca8, 1224 | hook (x0 imp, x1 type, x2 user, x3 sender, x4 data, x5 size; void) | a9ba6ffc a90167fa a9025ff8 a90357f6 |
| BcastSend | `CBroadcaster::Send` 0x024e7e94, 1932 | hook (x0 handle, x1 type, w2 mode, x3 data, x4 size, x5/x6 extra, x7 dest, [sp] channel, [sp+8] key, s0 weight; void) | fc190fe8 a9016ffc a90267fa a9035ff8 |
| NetGameServer | `CR15NetGame::Server() const` 0x0123ca70, 76 | called (x0 ng) -> SPeer | f956d008 f9400108 37080128 52800889 |
| MatchGameType | `CR15NetGame::MatchGameType() const` 0x0124d8bc, 28 | called -> CSymbol64 | f9402000 b4000080 f9400008 f9401501 |
| MatchLevelName | `CR15NetGame::MatchLevelName() const` 0x0128d440, 28 | called -> CSymbol64 | f9402000 b4000080 f9400008 f9402501 |
| MatchIsCombat | `CR15NetGame::MatchIsCombat() const` 0x012739dc, 272 | called -> bool | f81f0ffe f9402000 b4000800 f9400008 |

Data: netgame `*(CR15Game+0x8510)` (from game/'s R15GameUpdate detour, x1 == 0); handle `*(ng+0x28c8)`; imp
`*handle`; lock `*(ng+0x30)` (read as a pointer only); before calling the gates their own first loads are read through
the guard (`[[ng+0x2da0]]`, `[ng+0x40]`, and with a lobby its vtable slots +0x28/+0x48); hash check
`*(base+0x0376dc90)` (SR15NetBotRPC::TypeId()::id). Type `0x034856d16f0cb56a` is a constant (symbol.h does not give it,
VN1 sec. 6). SPeer kSelf = -4, kAllPeers = -3 (VN1 sec. 4).

## The lines (tag EVR, `[EVR] ` prefix; numbers and hashes only, bounded)
At install: `veilnet off (...)` | `veilnet pin <label> ...: installing nothing` | `veilnet pins 6/6 ok (...)`,
`veilnet hook BcastDeliver|BcastSend ok at libr15+0x... (near|far)` or `... skipped (evr-nohook-... present)` or
`... refused: <reason>`, `veilnet installed stage=A hooks=N/2: observe only (...)`.
At run time:
- `veilnet netgame #n ng= handle= imp= lock= server=0x.. type=0x.. level=0x.. combat=yes|no (MatchIsCombat=0|1
  pc_type= pc_level=)`: once per change (looked at once a second), at most 64; `gates=not-called` when the gates'
  first loads are unreadable. `combat=yes` = MatchIsCombat says 1 AND PC's own gate (its 4 types and 4 maps) agrees.
- `veilnet deliver type #k type=0x.. size=N from_server=yes|no from_self=yes|no [(VEILNET)]`: the first 24 DISTINCT
  types with x0 == imp; from_server compares the sender with the last `Server(ng)` value.
- `veilnet send #n type=0x.. mode=M size=N dest=server|all|other channel=0x.. key=0x.. weight=W.WWW [(VEILNET)]`:
  the first 24 calls with x0 == handle.
- `veilnet deliver|send summary calls= distinct= ours= other_instance=`: every 60 s, totals since install
  (`distinct` counts types on our imp/handle, up to 256, then `256+`; `other_instance` = calls on another
  SBroadcasterData / CBroadcaster, or before the netgame was seen).
- `veilnet OURS deliver|send #n size=N head=<32 hex>`: any call with type 0x034856d16f0cb56a, either direction, at
  most 40 per session (`head=(unread)` = the guard refused the read).
- `veilnet hashcheck SR15NetBotRPC::TypeId=0x.. want 0xd29e69cbb5e9f53a: MATCH|DIFFERS`: once, when non-zero.
- `guard: veilnet.<site> bad read at 0x... (fault k/N)`: crash/guard.h's line; the call passes through unchanged.

## Integrator lines (already in this clone, commit "veilnet wired")
- `runtime/quest/game/game.cpp`: `#include "features/veilnet/veilnet_quest.h"`; in `DR15GameUpdate`'s `a1 == 0`
  block, last: `evr::quest::veilnet::OnFrame(reinterpret_cast<void*>(a0));`; in `Work`, after
  `invite::SetCreatedSink(...)` and before `crash::RefreshModules()`: `evr::quest::veilnet::Install(h, m.bias, root);`
- `runtime/quest/CMakeLists.txt`: `target_sources(evr-runtime PRIVATE features/veilnet/veilnet_core.cpp
  features/veilnet/veilnet_quest.cpp)`.
- Start lines without the switch (INFERRED from that diff, the one-line part MEASURED by the off test): every line
  before is unchanged in text and order (`symbols 16/16`, `hooks 15/16 installed`, the twelve features' lines); ONE
  line is added after the regions lines: `+ [EVR] veilnet off (no evr-observe-veilnet in the EVR folder): no pin read,
  no hook`. No hook is added to game/'s table, so its count and order are the same.

## Tests (MEASURED 2026-12-21 by lane VS1: script `VS1/ct.sh`, output `VS1/ct4.out`)
Command from the repo root: `docker run --rm --network none --platform linux/arm64 -v "$PWD":/src:ro -v <vol>:/b
-v evrq-b4-build:/seed:ro rust@sha256:af306cfa71d987911a781c37b59d7d67d934f49684058f96cf72079c3626bfe0 bash
/src/runtime/quest/features/veilnet/tests/run_container.sh` (ends `VEILNET ALL OK`).
- `test_veilnet_core` 8/8: PC gate lists, dest class, every line's text and fields, snapshot compare, the distinct
  table (dedupe, cap 256, eight threads counting each type once), the 40-line budget.
- `test_veilnet_standin` 10/10, the REAL hook engine on stand-ins (`standin_bcast.S`) whose first 16 bytes ARE the
  game's words for InvokeListeners and Send (so the engine relocates the game's own prologue), C++ gate stand-ins and
  a fake CR15Game -> netgame -> CBroadcaster -> imp layout at the game's offsets: positive control (the stand-ins
  carry the game's words); off without the switch (exactly one line, a bogus handle and bias never touched, no hook);
  pin mismatch installs nothing (a gate's words; then one bit of the delivery's fourth word); `evr-nohook-BcastSend`
  skips only that hook; a patched entry is refused by the pin check; the netgame line once per change with every
  field and the hash check once; 24 distinct delivery types with from_server/from_self; 24 send lines with mode,
  size, dest, channel, key, weight; every argument (incl. the two stack words and the float) and the result reach
  the original intact; our type in both directions with its 16 bytes, 40 lines at most; the summaries' numbers; a
  bad data pointer and a bad netgame pointer survived through the guard (one fault line each, call passed through).
- Planted bug (a copy in the container: DestClass calls kSelf "all" instead of kAllPeers): exactly ONE test fails,
  `VeilNetCore.DestClassServerAllOther`.
- Static library for arm64 Linux, `-Wall -Wextra -Werror`: builds. NDK r27c (the whole runtime with the integrator
  lines, `VS1/rbuild.sh` on the build machine): rc 0, 0 warning lines, one export `EvrRuntimeStart`.

## Worn round (for the headset lane; needs a PERSON in the headset; check with `worn_check.sh <pid>` = CLEAN)
Order: (0) the default runtime with this build and NO switch: the start lines as before plus the one `veilnet off`
line, the lobby and a private Combat match as in tonight's measured rounds. (1) `touch` `evr-observe-veilnet`,
launch, the person: lobby, then a PRIVATE Combat match on a combat map (fission), plays ~1 min, FIRES a gear item
(e.g. a tac mod / ordnance), then quits to the lobby. Read only `[EVR] veilnet` lines. What settles VN1's finds:
1. VN1 find 1 (Send's arguments): `veilnet send #n` lines with dest=server, mode=0, channel=0xffff..., key=0xffff...,
   weight=1.000 on the netgame's handle; any garbage in mode/weight = the order is wrong (remove the switch).
2. VN1 find 2 (the delivery): `veilnet deliver type #k ... from_server=yes` with game types (e.g. 0xc57ec38913be8582
   SR15NetServerFrameMsg) on our imp; `other_instance` in the summary small.
3. VN1 find 3 (netgame route, handle, lock): `veilnet netgame` with ng=yes handle=yes imp=yes lock=yes.
4. VN1 find 5 (the gates): in the match `type=0x33bbf6842df97a3f`, level one of the four mpl_combat values,
   `combat=yes (MatchIsCombat=1 ...)`; in the lobby type 0x042d9cf9cfddcf76 (VN1's expectation) and combat=no;
   `server=` a peer value in the match, not -1.
5. VN1 find 6 (the hash): `veilnet hashcheck ... MATCH` (it appears once anything has used SR15NetBotRPC; bots in a
   match should do it): then 0x034856d16f0cb56a is the game's own hash of our name.
6. VN1 find 4 (constants) is read from 1 and 4 (channel/key ~0, kAllPeers -3 / Server peer in `dest`). A `veilnet
   OURS` line is NOT expected in stage A (nobody sends our type); if one appears it must be `deliver`, size=16.
If the game misbehaves: `evr-nohook-BcastSend` first (403 call sites, the busier), then `evr-nohook-BcastDeliver`,
then remove `evr-observe-veilnet`.

## Stage B plan (NOT built; ten lines)
1. What is sent: PC's VeilNet packets (16-byte `Packet`, its MAC and order as PC's send at veilnet.cpp:1038 and the format VN1 read at :1051-1056), type
   0x034856d16f0cb56a, via the pinned `CBroadcaster::Send(handle, type, 0, &pkt, 16, nullptr, 0, dest, ~0, 1.0f, ~0)`.
2. dest = `CR15NetGame::Server(ng)` (what the game's own Broadcast<T> uses for a client; VN1 sec. 1), never kAllPeers.
3. Where: from game/'s R15GameUpdate frame (game thread), under the game's spin lock `*(ng+0x30)` taken with an acquire
   CAS 0->1 as TRY-lock only (skip the frame if held), released with a release store (PC FlushOverGame).
4. Receiving: in the BcastDeliver hook, take a packet only when type == ours, imp == our imp, sender == Server(ng) !=
   kSelf, size == 16; everything else (and every other type) passes through as now. The game has no listener for our
   type, so nothing else changes.
5. Switch: `evr-on-veilnet` (on top of `evr-observe-veilnet`), OFF by default, and the gates: combat type + combat map.
6. Against which server: only a stand-in in a container (`--network none`) or our own lab Rust server; never node 1 or
   a public server; never switched on in a test against a real one (RULES-STAGE3 limit 12).
7. Before it: this stage A's worn round must have settled finds 1-6 above.
8. Its tests: a stand-in netgame + broadcaster that records Send calls and feeds deliveries; a planted bug each side.
9. Kill: `evr-nohook-BcastSend` stops all sending; `evr-off-veilnet` stops the feature.
10. Owner: a later lane; nothing in this folder sends today (INFERRED from the code: no call to Send, no lock write).
