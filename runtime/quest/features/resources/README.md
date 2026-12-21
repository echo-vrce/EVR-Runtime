# runtime/quest/features/resources: serve replacement resource buffers on Quest (lane R1, 2026-12-20)

## Default (since 2026-12-21, game/switches.h)
At **stage B by default**: `evr-look-resources` puts it back to stage A (look only). level 2 (serve) by default. `evr-off-resources` keeps its meaning: the registry is off entirely. `evr-observe-resources` now asks for level 1 (observe) INSTEAD of the default; `evr-on-resources` is still accepted, changes nothing, and wins over `evr-observe-resources`. `evr-on-resources` is still accepted and changes nothing. Off beats on when both files exist. The decision is made in ONE place, `runtime/quest/game/switches.h` (tested by `tests/switches_test.cpp`); where older text below says stage B needs `evr-on-resources`, read it as this default.


Port of `runtime/src/core/resources_pc.cpp` (and the observer half of `core/packages_pc.cpp`) onto libr15.so md5
2b58d424. Design: lane F2's FOUND-F2-resource-serving.md, sec. 4 pick (b) and sec. 6 (the briefs folder). Labels:
MEASURED (ran it: what), READ (path:line), INFERRED (from what), NOT FOUND (what was searched).

## Files
| File | What |
|---|---|
| `resources_pins.h` | F2's pins in `game/pins.h`'s Pin format: the callback (name+signature, first word 0x17d50572, near only), Ducky's stub 0x1a84a10 and its 4 words, the slot 0x37d2560, the stub's dlopen names, `CMemoryContext::context` 0x37688c0, request/resource offsets, CAllocator slots +0x30/+0x40, AddPackage, manager global 0x376ed60, last stock return 0x2aa9040. |
| `resources_core.h/.cpp` | The mechanism, free of libr15 (a `Target` of addresses): checks, slot chain by compare-and-swap, the handler, the PC registry and its matching, removal. Defines the PC API `evr::RegisterResourceTransform`, `evr::RegisterResourceOverride`, `evr::InstallResourceHook` (runtime/include/evr/resources.h, unchanged). |
| `resources_quest.h/.cpp` | `evr::quest::resources::Install(void* libr15, uint64_t bias, const std::string& root, const std::string& libr15_md5)`: resolves the pins by dlsym (must equal bias + vaddr), reads the level files, fills the Target. |
| `packages_quest.h/.cpp` | The package side, observer only by default; defines the PC API of evr/packages.h (`OnStockPackagesAdded`, `OnBeforeStockPackages`, `AddPackage`). No hook of its own. |
| `CMakeLists.txt` | `evr_quest_resources` (static). Works under `add_subdirectory` and standalone. |
| `tests/` | `standin_r15.S/.cpp` (the libr15 stand-in), `standin_assetpatch.cpp` (built as `libassetpatch.so`), `test_resources.cpp`, `run_container.sh`. |

## The API kept (READ runtime/include/evr/resources.h:12-29, runtime/src/core/resources_pc.cpp:90-156)
- `RegisterResourceTransform(type, name, fn, user, label)` and `RegisterResourceOverride(type, name, data, size, label)`:
  same signatures (the header is included, not copied), same keys and matching as PC: buffer 0 matches `type` ==
  the class symbol at res+0x28 or `Symbol64("Win10", class)`; buffer 1 matches `Symbol64("Win10GPU", class)`;
  transforms chain in registration order; an override is served once (pending) and ends the walk. So friends,
  updates, cdn, cosmetics and create/join keep their registration lines. The "Win10"/"Win10GPU" seeds are kept as
  REGISTRY KEYS only: the matcher never needs the Quest packaging type (F2 sec. 3 last item).
- Differences from PC, both deliberate: (1) an override's `pending` flag is claimed with an atomic exchange under the
  shared lock (PC writes it under a shared lock: two threads could serve it twice); (2) Quest adds
  `evr::quest::resources::UnregisterResource(type, name)` (drop entries; the threads test needs it).
- `InstallResourceHook()` returns whether the slot is chained now; the work is `resources::Install`, which needs libr15.

## Levels (files in the loader's folder, `/sdcard/Android/media/com.readyatdawn.afk/files/EVR`)
- **0, default:** every check runs and is logged (`res checks ok ...`, `res slot at install = ...`); NOTHING is
  written; no dlopen.
- **1, `evr-observe-resources`:** the slot is chained; the handler calls the previous function first, then logs F2's
  observations for the first 20 calls (two lines per call, pointers and hashes only), never serves.
- **2, `evr-on-resources`:** replacement active (plus the same 20 observations). Nothing is served unless a feature
  has registered an entry.
- `evr-off-resources`: no checks, one line. (`evr-disable` stops the whole runtime, game.cpp.)
- Install refuses, logs `res install refused: <why>; nothing written` and writes nothing on ANY failed check: md5 !=
  2b58d424..., any of the stub's 4 words, the callback's first word, slot not 8-aligned / unreadable / not in a
  writable mapping (/proc/self/maps) / already ours, memory context unreadable, a pin that does not resolve to
  bias + vaddr.
- The chain: `v = slot`; v == 0: resolve as the stub would (dlopen the r15 path, then `libassetpatch.so`, dlsym
  `assetpatch_on_io`; failure = 1); v == 1: no previous function (Ducky's library already failed to load in this
  process; we do not retry, as the stub does not); else keep v. Then one compare-and-swap v -> handler; if the stub
  resolved at the same moment, take its value and retry (4 times at most, then refuse).
- **Removal** (`resources::Remove()`): one compare-and-swap handler -> the previous value (the resolved pointer, or 1
  when the library did not load, or what the slot held). If the slot no longer holds our handler it is left alone.
- Serving: same size or smaller: memmove into the stock buffer, rewrite cb+0x20. Larger: `AllocAligned(A, align, n)`
  through the request's own allocator A = cb+0x28 with align = cb+0x30, write cb+0x18 and cb+0x20, leave the stock
  buffer (as resources_pc.cpp:83-84). Guard: A must equal `(*CMemoryContext::context)[+0x10]` for buffer 0 or
  `[+0x18]` for buffer 1 (the equality F2 sec. 2 INFERRED), else `NOT served: the request's allocator is not the
  memory context's for this buffer`.

## Proven off the headset (all MEASURED 2026-12-20T05:2xZ, lane output `port-scratch/R1/ctest.out`)
arm64 container `gcc@sha256:88d9a01a...` (gcc 14.4.0): the three feature sources with `-Wall -Wextra`: 0 warnings;
`libevr_quest_resources.a` 60,562 bytes; a probe `.so` calling `Install` links with `--no-undefined`.
The stand-in (`tests/standin_r15.S`): a callback whose first word is `b stub`; a stub whose first four words have
Ducky's shape (`stp x0,x30,[sp,#-16]!; adrp x9; add x9; ldr x10,[x9]`) and the 0 / 1 / pointer protocol, calling
through a hidden .bss slot; a stock body that copies cb+0x18/+0x20 into res+0x40/+0x50 (+8 x index); a memory
context; an allocator with Itanium slots (AllocAligned +0x30, FreeAligned +0x40) that records what it gets and
aborts on a pointer it did not hand out; a `libassetpatch.so` stand-in (in place only, as F2 sec. 1 reads it).
Each case runs in its own forked child, through the real chain (callback -> stub -> slot -> handler).

| # | Case | Result |
|---|---|---|
| 0 | encoders give F2's real words (b 0x2543448->0x1a84a10 = 0x17d50572, adrp = 0xd000ea69, add = 0x91158129); the stand-in has the same shape | PASS |
| 1 | slot already holds Ducky's pointer: both run, Ducky's first (its in-place "DUCKY" is overwritten by ours; order DSDS) | PASS |
| 2 | slot 0: Install loads the stand-in by soname the stub's way, chains; the stub never resolves; Remove stores the resolved pointer | PASS |
| 3 | slot 1 (Ducky absent): no previous function, serving works, no second load attempt, Remove stores 1 | PASS |
| 3b | slot 0 and the library absent: previous none, restore value 1 | PASS |
| 4 | same-size replacement: in place, no allocation | PASS |
| 5 | smaller: in place, size rewritten | PASS |
| 6 | larger, buffer 0 (align 64) and buffer 1 (align 256): new buffer from the request's allocator with the request's alignment; the game-style free through ctx[+0x10]/[+0x18] FreeAligned accepts it; stock buffer left allocated | PASS |
| 6b | larger with an allocator that is not the context's: not served, bytes untouched | PASS |
| 7 | no registry entry (other name; index-1-only key; status != 4): bytes, size and pointer untouched | PASS |
| 8 | 8 failed checks (md5, stub word 1, stub word 3, callback word, misaligned slot, read-only slot, no memory context, no resolve names): each refused, slot / stub / callback unchanged, no dlopen | PASS |
| 9 | removal: one CAS store back; the handler leaves the chain; a slot someone else re-chained is left alone | PASS |
| 10 | level 0: checks logged, slot untouched, no dlopen | PASS |
| 11 | level 1: 25 calls, bytes untouched, exactly 40 observation lines (20 calls), alloc_is=ctx10/ctx18 right per index, main=1 | PASS |
| 12 | transforms chain in registration order; a Win10-seeded key matches buffer 0; larger result served | PASS |
| 13 | 2 threads x 2000 calls through the chain while a third registers/unregisters overrides and transforms (3220 registry rounds, 1966 replacements): 0 torn | PASS |
| 14 | package side: callbacks never run in observer mode; with evr-on-packages once, only after the last stock return; AddPackage refuses a non-null root | PASS |

17 passed, 0 failed. **Positive control:** a copy of `resources_core.cpp` whose larger buffer comes from plain
`malloc` (the line marked PLANT-SITE): exactly ONE case fails, case 6, by `FreeAligned: 0x... was not handed out by
this allocator: abort`. **ThreadSanitizer:** NOT RUN: it stops at start with `unexpected memory mapping` in this
container (exit 66; `setarch -R` is refused there), so case 13's no-torn-read is a functional check only.

Re-run (from the repo root, Apple-silicon Mac or any arm64 Docker host):

    docker run --rm --platform linux/arm64 -v "$PWD":/src:ro -v evrq-r1-b:/b \
      gcc@sha256:88d9a01a358648badc61610626de8e576d67aaa619f013159442fdb304cac595 \
      bash /src/runtime/quest/features/resources/tests/run_container.sh

**NDK** (MEASURED, build machine, `evrq-ndk`, clang 18.0.3 NDK r27c, arm64-v8a android-29, this folder standalone,
lane scripts `R1/ndk.sh` + `R1/ndk_remote.sh`, output `R1/ndk.out`): build exit 0, **0 warnings**,
`libevr_quest_resources.a` 991,216 bytes (md5 e156f25d...), probe `.so` links with `--no-undefined`; `llvm-nm`
shows the PC API and `resources::Install/Remove/Handler/UnregisterResource` defined.

## Package side (observer; READ packages_pc.cpp:15-81, FOUND-F2 sec. 5)
- What is ported: the PC API, a recorder of each AddPackage call (manager vs the global 0x376ed60, set, root
  null/non-null, return address as libr15+offset, last_stock = return address == 0x2aa9040, result), and the
  before/after callbacks with the PC's once-only rules.
- What it will not do without `evr-on-packages`: run any registered callback, or call AddPackage. With it,
  `evr::AddPackage` still refuses a non-null root.
- No hook here: game.cpp already owns the one inline hook on AddPackage (READ game/pins.h:47, game.cpp:94-99); its
  detour calls `Before`/`After` (lines below).
- Open points, not guessed: what root = 0 means and what a non-null root does (INFERRED "default root", untested);
  the return value's meaning (0 = ok INFERRED from PC); the Quest platform folder of the sets (NOT FOUND, F2 did not
  search); from which thread a late AddPackage is safe (INFERRED from DownloadManifestAndPackages+0x520).

### Why our AddPackage hook turned the Christmas lobby off, and the fix (lane B13, 2026-12-20)
- **Why (READ, reference facts only):** Ducky's runtime (`libvrapi.so`) mounts the season package itself, in
  `afk_season.cpp` (ducky `runtime/native/afkxr/afk_season.cpp:1-36`, the same file under `native/afkxr/shipped_rt/`).
  Its verdict is made ONCE, early (pthread_once from `vrapi_Initialize`, `afk_tap.cpp:170-175`), and refuses the
  whole season unless, among 17 code words of libr15, `r15+0x2543238` (`CResourceManager::AddPackage`) still holds
  its stock first instruction `0xa9be53f5` (`stp x21, x20, [sp, #-0x20]!`, `afk_season.cpp:476`, check `:491-499`)
  and the JUMP_SLOT `r15+0x36c1d30` still points at `r15+0x2543238` (`:609-611`). When valid, it swaps that ONE
  JUMP_SLOT to its own wrapper, which calls the original and, after the language add (return `r15+0x2aa9040`), adds
  the season package (`:722-735`). A refusal leaves the season fx words read but creates no season effect (`:28-33`).
  Our hook engine's near patch replaces exactly that first word with a `B` to our trampoline (READ `hook/hook.h:7-10`;
  the relocated `stp` lives in the trampoline), and game.cpp installs it as soon as libr15 is mapped, which is before
  the game calls `vrapi_Initialize` (INFERRED from the 2 ms poll in `game.cpp:365`; not timed). So Ducky's code-word
  check sees our `B`, refuses, and the lobby is the plain one. MEASURED by the tab (brief B13): `xmas` lines 7 with the
  runtime disabled, 0 with every hook, 7 with only `evr-nohook-AddPackage`.
- **The fix:** game.cpp installs the `AddPackage` hook ONLY when `evr-on-packages` exists (its one consumer,
  `packages_quest.*`, does nothing without that file anyway). Default: `hook AddPackage not installed (no
  evr-on-packages: ...)`, one main hook fewer. The check that would have caught it: `runtime/quest/tools/season_check.sh`.
- **For the day the mount is ported (not built):** both can live on the function by chaining at the JUMP_SLOT
  instead of patching the body, the way the resource I/O hook chains through Ducky's slot: wait until the season
  verdict has swapped `r15+0x36c1d30` (or found it stock and declined), then compare-and-swap that slot to our
  observer, which calls the value it replaced. The function's code words stay stock, so the verdict passes, and
  InitGlobals' two adds (they go through the PLT, `afk_season.cpp:7-9`) reach both wrappers. Calls that do not go
  through that PLT slot would not be seen (INFERRED; none counted).

## What the integrator adds (exact lines)
`runtime/quest/CMakeLists.txt`, after the `add_library(evr-runtime SHARED ...)` block:

    add_subdirectory(features/resources)
    target_link_libraries(evr-runtime PRIVATE evr_quest_resources)

`runtime/quest/game/game.cpp`, with the includes:

    #include "features/resources/packages_quest.h"
    #include "features/resources/resources_quest.h"

as the last statements of `Work()` (identity checked; `h`, `m`, `id` and `root` in scope there, READ game.cpp:236-250):

    evr::quest::resources::packages::Init(h, m.bias, root);
    evr::quest::resources::Install(h, m.bias, root, id.md5);

and `DAddPackage` (game.cpp:94-99) becomes, keeping its log line:

    evr::quest::resources::packages::Before(reinterpret_cast<void*>(a0), a1, reinterpret_cast<const char*>(a2));
    const Ret r = Orig(kAddPackage, EVR_PASS);
    evr::quest::resources::packages::After(reinterpret_cast<void*>(a0), a1, reinterpret_cast<const char*>(a2),
        reinterpret_cast<uint64_t>(__builtin_return_address(0)), static_cast<uint32_t>(r.x0));
    return r;

(`__builtin_return_address(0)` in the detour is the game caller's: the entry patch is a plain branch that does not
touch x30, INFERRED from hook/hook.cpp's near/far patch shapes.) B5's M9 observer on the callback's first word stays:
the order in the game becomes M9 observer -> Ducky's stub -> our handler -> assetpatch -> back in our handler -> stock.

## Check list for the headset lane (filter: our tag only, never a raw log; AssetPatchBoot as a COUNT only)
Try in this order, one launch each, removing each file after:
1. **Level 0, no file.** Expect `[EVR] res: level 0 requested (default: checks only)`, `[EVR] res checks ok: md5, stub
   words a9bf7be0 d000ea69 91158129 f940012a, callback word 17d50572, slot writable`, `[EVR] res slot at install =
   <v>`, `[EVR] res level 0: slot not touched ...`. Settles: the checks pass in the real process (any `res install
   refused: <why>` names the failed one), and F2 obs. 1: `<v>` = 0 (not resolved yet: install ran before the first
   IO), 1 (Ducky's library failed), `libassetpatch.so+0x5e10` (loaded), other. Count `AssetPatchBoot`: 0 = the
   stub's own resolve found the library.
2. **Level 1, `evr-observe-resources`.** Expect `[EVR] res resolve: assetpatch_on_io loaded the stub's way at
   libassetpatch.so+0x5e10` (or `res resolve: dlopen ... failed ... restore value 1`), then `[EVR] res chained at
   level 1: previous = <p> (called first), restore = <p>`, then up to 20 pairs:
   `[EVR] res io #n status=4 idx=<0|1> type=0x... name=0x... size=... data=0x... tid=... main=<0|1>` and
   `[EVR] res io #n alloc=0x... vt=libr15.so+0x... align=0x... ctx10=0x... ctx18=0x... alloc_is=<ctx10|ctx18|other|null>`.
   Settles: F2 obs. 2 (`alloc_is=ctx10` on idx=0 and `ctx18` on idx=1 confirms the allocator rule the guard
   enforces; `vt=libr15.so+0x362e238` = CMemoryMTAllocator, F2 sec. 2), obs. 3 (type/name nonzero; look the hashes
   up in echo-symbols), obs. 4 (which threads; more than one tid = the reentrant path is live). Ducky's features
   must still count the same (`on` 68 as B5 measured) and AssetPatchBoot 0.
3. **Level 2, `evr-on-resources`** only once a feature registers an entry (none does on Quest yet). Expect
   `[EVR] res override <label> served idx=.. bytes A -> B` or `res [<labels>] served ...`; a `NOT served: <why>`
   names the refusal. A larger replacement is only served when step 2 showed the matching `alloc_is`.
Kill files: `evr-off-resources` (feature), `evr-disable` (whole runtime). Removing the level file returns to level 0.

## Still INFERRED until the level-1 lines
cb+0x28 equals ctx[+0x10]/[+0x18] (enforced at run time, so a mismatch only means "larger not served"); the soname
fallback loads libassetpatch in the app's namespace; `vt=` offsets map to libr15 vaddrs (dladdr base == vaddr 0);
which thread(s) run the callback; that Install runs before the first IO callback (CAS covers the race either way).
Not covered at all: sync loads through `SyncResourceIOCallback` 0x2543434 (F2 sec. 4 (c), INFERRED not seen by the
slot); freeing the swapped-out stock buffer (leaked as on PC until obs. 2).

## Sources (facts, not code)
All addresses, words, offsets and the stub/assetpatch behaviour: FOUND-F2-resource-serving.md sec. 1-6 and FOUND-F2.tsv
(lane F2's static read of libr15 and of Ducky's libassetpatch.so md5 d592a9e4, a reference). The callback observation:
CH/workspace/evr-quest-port/returns/B5.md item 7. No code was copied from Ducky's tree or any other reference.
