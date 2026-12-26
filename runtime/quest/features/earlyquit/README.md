# features/earlyquit: the early-quit lockout on Quest (lane E1, 2026-12-20)

**Corrected 2026-12-25:** the setter `SetEarlyQuitPenaltyLevel` is in libr15 but nothing calls it; the compiler put its body into
`EarlyQuitUpdateCB` (0x126ac50, the server's message) and `LoadEarlyQuitPenalty` (0x126c958, the profile at login). Hooking the setter did
nothing, so a lockout showed EARLY QUIT NOTICE without a timer. Those two are hooked now (4 hooks: `EqUpdateCB`, `EqLoad`, `EqExpression`,
`EqFlagsCB`). Where the text below says the setter is hooked, or 3 hooks, read this. Log lines: `earlyquit update #n`, `earlyquit profile #n`.

## Default (since 2026-12-21, game/switches.h)
At **stage B by default**: `evr-look-earlyquit` puts it back to stage A (look only). stage B by default. NEW: `evr-off-earlyquit` puts it back to stage A (observers only). `evr-on-earlyquit` is still accepted and changes nothing. Off beats on when both files exist. The decision is made in ONE place, `runtime/quest/game/switches.h` (tested by `tests/switches_test.cpp`); where older text below says stage B needs `evr-on-earlyquit`, read it as this default.


Port of `runtime/src/earlyquit/lockout_pc.cpp` (PC). The decisions are the PC's own header
`runtime/src/earlyquit/lockout_rules.h`, included unchanged; this folder adds the Quest pins, the memory glue and the
hooks. Labels: MEASURED (run by lane E1, says what), READ (path:line), INFERRED (from what), NOT FOUND (what was searched).

| File | What |
|---|---|
| `earlyquit_pins.h` | 3 hooked functions in game/pins.h's Pin format, the mask patch word, the dispatcher, the event literal, a check-only pin |
| `earlyquit_core.h/.cpp` | the PC's SetterHook / ExpressionHook / ApplyWarning bodies on plain pointers; `WriteCodeWord` |
| `earlyquit_quest.h/.cpp` | `evr::quest::earlyquit::Install(void* libr15, uint64_t bias, const std::string& root)`, `InstallAt` (stand-ins), the 3 detours, `OnFrame()` |
| `tests/` | `run_container.sh`, `test_earlyquit_core.cpp`, `test_earlyquit_standin.cpp`, `standin_flags.S` |

**Does anything send?** No part of this feature sends anything to any server (INFERRED from the code: no network
call in this folder; the only call into the game is the event dispatcher below, which F1 MEASURED forwards to
`CncaGameSpace::SendComponentEventGlobal`/`SendComponentEvent` on the net game's own spaces, a local script event).
Every part is local state and display: the countdown (expiry field, bit 45), the expression's output, the kept flag
byte, bit 46.

## What the PC feature touches, and the Quest counterpart

All Quest addresses MEASURED on `port-scratch/S/libs/online-n1/libr15.so` (md5 2b58d424...):
names/vaddr/size by `nm -D -S --defined-only`, bodies by `/usr/bin/objdump -d` over each range (lane scripts
`E1/sym.sh`, `E1/dis1.sh`; outputs `E1/out/*.txt`).

| PC (READ lockout_pc.cpp) | PC use | Quest symbol, vaddr | Args (from the entry's disassembly) | Confidence |
|---|---|---|---|---|
| `SetEarlyQuitPenaltyLevel` 0x1401AE2E0 (:27-33) | hook: after the stock body, put the expiry back, bits 45/46, re-raise the event | `CR15NetGame::SetEarlyQuitPenaltyLevel(long,long,uint,uint,uint,uchar,uchar)` 0x0126ad54 (204 B), first word 0x52890408 | x0 this, x1 stamp, x2 expiry (the stock body never reads x2), w3 quits, w4 steady, w5 steady quits, w6 level, w7 steady level | name + signature |
| `CR15NetEarlyQuitPenaltyExpression::operator()` 0x140D96190 (:35-41) | hook: out+0 "active" = seconds left > 0 | `CR15NetEarlyQuitPenaltyExpression::operator()(SOutput&, SScriptThread&) const` 0x02321ba0 (384 B), first 0xa9bb6bfb | x0 this, x1 out, x2 thread (PC: 4 args; Quest: 3) | name + signature |
| `EarlyQuitFeatureFlagsCB` 0x1401618B0, mask byte at +9 (:43-48) | code patch: mask 0xdd -> 0xff | `CR15NetGame::EarlyQuitFeatureFlagsCB(STcpMsg<SNSEarlyQuitFeatureFlags> const&)` 0x0126ac24 (44 B), first 0xf9400428; mask = the word `and w8,w8,#0xdddddddd` 0x1202e908 at +0x18 (0x126ac3c) | x0 this, x1 msg; [x1+8] -> payload, byte 0 = flags; stored at this+0x64847 | name + signature; patch word MEASURED |
| `DispatchEventToSession` 0x1401A9FE0 (:50-58) | called: re-raise the penalty event | `CR15NetGame::SendComponentEventGlobal(CSymbol64)` 0x01244758 (F1 sec. 1); the stock setter tail-calls it through PLT 0xf21530 at 0x126ae1c | x0 netGame, x1 hash | shape-matched (F1) + MEASURED call site in the setter; OWNED by game/ (observer kNetEventGlobal): this feature only calls it |
| `SetEarlyQuitWarningShown` 0x1401ae430 (:50-51) | the menu's Continue (clears bit 46) | `CR15NetGame::SetEarlyQuitWarningShown()` 0x01292760, first 0xf956d008: clears bit 46 of [[x0+0x2da0]], raises the same event | x0 this | name; check only |
| fields (:21-25, :62-63) | held stamp, expiry, flags ptr, quits | this+0x64820 stamp, +0x64828 expiry (setter stores -1; expression reads it), +0x64830 quits (`stp w3,w4,[x11,#0x10]`), +0x2da0 -> u64 flags, +0x64847 flag byte | | MEASURED: the same offsets as PC |
| bits 45 / 46 (:25, lockout_rules.h:114) | running / show warning | the stock setter clears both (`and x9,x9,#0xffff9fffffffffff`) when the counters change; SetEarlyQuitWarningShown clears 46 | | MEASURED; "Update clears bit 45" is READ from the PC comment, not checked on Quest |
| expression output (:35-36) | +0 active, +0x10 seconds left | `strb wzr,[x1]` (active hard-coded false, as on PC), +1 = bit 46, +8 expiry, +0x10 = expiry-now when expiry>now and expiry != -1, else 0 (`subs/ccmp/csel`), now = `CSysTime::GetTime` | | MEASURED |

CSymbol64 constants (MEASURED, `E1/hashes.py`: 8-byte little-endian literal count in libr15, and the echo-symbols
Quest membership file `data/membership/echo_vr-quest.tsv`):
- `0xA2E48B35C7CD078F` penalty event (delegate_onearlyquitpenaltyupdate, PC :55-56): 1 literal in libr15, at 0x2ba7560
  (the setter loads it with `adrp 0x2ba7000; add #0x564; and ~7`). NOT FOUND in the echo-symbols Quest membership
  file (that file lists resource/asset hashes; script event names are not in it). Used: checked at Install.
- Notice buttons `0x9E171AFD326DD5B9` / `0x052C36430F4094CD`, key `0x3375A9C5CCDCC06A`, bar actors
  `0x20207787FBCCF88D` `0x9ADA32D27410ED7B` `0xF4411BA1EFC9B76D`: 0 literals in libr15, not in the membership file.
  INFERRED: they live in the script libraries' data, not in libr15. Not used (the parts that need them are not ported).

Resources edited: none on Quest. The PC patches x86 code in four script libraries (`18000621255c6ea5`,
`17d77f27d465760b`, `c18bafab7b6faa62`, `346ee5436c2e559e`.dll); NOT FOUND under
`CH/workspace/evr-quest-read/` (find by name, `E1/dis2.sh`). Requests sent: none.

Time: the Quest expression takes "now" from `CSysTime::GetTime`; this port uses `time(nullptr)` like the PC's
`_time64` (INFERRED same unit: the expression subtracts it from the expiry Atlas sends in Unix seconds,
lockout_rules.h:6).

## Stages and switches
- Stage A (default): the 3 hooks as pass-through observers. Logs (numbers only): `earlyquit setter #n stamp= held=
  expiry= now= level= early_quits= taken= lockout_s= new_quit= stage=A` (first 64), `earlyquit countdown on|off (N s
  left) [stage A: ...]` on each change, `earlyquit flags #n sent=0x.. kept=0x..` (first 16), and at Install the pin
  checks and `earlyquit installed observers=N/3 stage=A flags_mask=0 redispatch=0|1`.
- Stage B (file `evr-on-earlyquit` in the EVR folder): the PC behaviour as above. `evr-nohook-EqSetter`,
  `evr-nohook-EqExpression`, `evr-nohook-EqFlagsCB` skip one hook each (game/'s convention).
- The mask patch is written only when the word in memory is exactly 0x1202e908 (or already ours); anything else is
  logged and left alone. Write: mprotect RWX + one aligned store, /proc/self/mem when mprotect is refused.

## Tests (MEASURED 2026-12-20T05:33Z, arm64 container `rust@sha256:af306cfa...bfe0`, gcc 12.2, `--network none`)
Command from the repo root: `docker run --rm --network none --platform linux/arm64 -v "$PWD":/src:ro -v <vol>:/b
-v evrq-b4-build:/seed:ro rust@sha256:af306cfa71d987911a781c37b59d7d67d934f49684058f96cf72079c3626bfe0 bash
/src/runtime/quest/features/earlyquit/tests/run_container.sh` (lane script `E1/ct.sh`, output `E1/ct-earlyquit.out`).
- PC test `runtime/tests/earlyquit/test_lockout_rules.cpp`, unchanged: 17 / 17 passed.
- `test_earlyquit_core`: 10 / 10 (offsets, countdown, clear, dropped update, new quit vs login count, null flags,
  expression, warning steps, word classes, `WriteCodeWord` on an mmap'd read+exec page incl. misaligned/null refusals).
- `test_earlyquit_standin`: 6 / 6, through the real hook engine on stand-ins that mirror the stock Quest bodies (the
  flags callback in assembly carrying the game's own mask word, positive control asserted before install): stage A
  changes nothing (expiry stays -1, active stays 0, flags 0x23 -> 0x01, mask word stock); stage B: expiry restored, bit
  45, ONE re-raised event with the penalty hash, active 1 with 590 < s <= 600, mask word becomes 0x12001d08 and 0x23 is
  kept; clear and dropped update; a new quit raises twice (stock + ours) and bit 46 stays until Continue, then a
  client-set bit 46 is cleared; the login count sets no bit 46; Install with no handle hooks nothing and follows the
  switch file.
- Planted bug (a new quit no longer sets bit 46, in a copy): `EarlyQuitCore.NewQuitSetsBit46ButTheLoginCountDoesNot`
  fails, 9 pass, exit 1.
- Static library arm64 Linux `libevr_earlyquit_quest.a` (gcc `-Wall -Wextra -Werror`). NDK r27c (clang 18.0.3,
  `aarch64-linux-android29`) in `evrq-ndk` on the build machine (`E1/ndk.sh`, `E1/ndk_remote.sh`, output
  `E1/ndk.out`): both units with `-fexceptions` and `-fno-exceptions`, exit 0, 0 warnings; a probe .so calling
  `Install` and `OnFrame` links with `--no-undefined` against the archive + hook + log.

## What the integrator adds (exact lines; NOT run in the integration clone)
In `runtime/quest/game/game.cpp`:
- `#include "features/earlyquit/earlyquit_quest.h"` with the other feature includes.
- In `Work()`, after `evr::quest::wording::Install(h, m.bias, root);`:
  `evr::quest::earlyquit::Install(h, m.bias, root);`
- In `DR15GameUpdate`, replace `if (a1 == 0) g_passes.fetch_add(1, std::memory_order_relaxed);` by
  `if (a1 == 0) { g_passes.fetch_add(1, std::memory_order_relaxed); evr::quest::earlyquit::OnFrame(); }`
In `runtime/quest/CMakeLists.txt`, to the `evr-runtime` target:
  `target_sources(evr-runtime PRIVATE features/earlyquit/earlyquit_core.cpp features/earlyquit/earlyquit_quest.cpp)`
  `target_include_directories(evr-runtime PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../src)` (for `earlyquit/lockout_rules.h`)
No hook is shared with another folder: none of the 3 targets is in game/pins.h or another feature's table (READ).

## Headset check list (stage A first; then `evr-on-earlyquit`)
1. Launch: `earlyquit installed observers=3/3 stage=A ... redispatch=1` and `check SetEarlyQuitWarningShown ok`
   settle the pins and the event literal in the running game. Unworn is enough.
2. Login: `earlyquit setter #1 ... held=-1 ... taken=1` (the login update, Atlas's lifetime counters) and
   `earlyquit flags #1 sent=0x.. kept=0x..` (kept = sent & 0xdd in stage A) settle that Atlas reaches both. Unworn.
3. A lockout needs the backend to send an expiry (a moderator lockout or an early quit): stage A shows
   `lockout_s>0` in the setter line and `countdown on ... [stage A ...]` only once a script asks (the menu/tablet is
   on screen: a person in the headset, or the lobby loaded).
4. Then `evr-on-earlyquit`: `flags mask patched`, the flags line `kept` == `sent`, `countdown on (N s left)` without
   the stage-A note, and the lockout countdown visible on the menu (a person must look).
5. Order: stage A; then stage B; if stage B misbehaves, `evr-nohook-EqFlagsCB` first (it changes the most menus), then
   `evr-nohook-EqExpression`.

## Inside the script libraries (2026-12-21, needs `evr-on-scriptpatches`)
The tablet notice, the FIND MATCH bar's two bit-1 tests, the menu's EARLY QUIT page and card, the notice's buttons and the bar that
goes off right after it came on: all as on PC. The words and their checks are in `../scripts/script_patches.cpp`. The Quest's scripts
keep their node names, so each PC node was found by name (`dfb343f6` is the same node) or by what it reads. Tested on the store
APK's own scripts on the emulator; not tried on a headset.

Facts from reference trees: none used (all from EVR-Runtime's PC code and the game binary).
