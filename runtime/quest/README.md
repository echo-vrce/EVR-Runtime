# runtime/quest: the Quest (AArch64 Android) half of EVR-Runtime

Written from scratch for the Quest port; the PC runtime (`runtime/src`) is untouched and `runtime/src/quest/` is not
used. No dependency beyond the NDK (or a plain AArch64 compiler for the tests). No reference project's code is in here.

## What is here

| Path | What |
|---|---|
| `hook/arm64_reloc.*` | AArch64 relocator, pure functions over encodings: B, BL, B.cond, CBZ/CBNZ, TBZ/TBNZ, ADR, ADRP, LDR/LDRSW (literal, integer), LDR S/D/Q (literal), PRFM (literal); refuses everything else that is PC-relative or unrecognised. |
| `hook/hook.*` | `Install(target, detour, &original)` / `Remove(target)`, each returning a `Result` with a reason on failure. |
| `hook/import_hook.*` | `HookImport(module, symbol, replacement, &original)` / `UnhookImport`: rewrites the module's GOT slots (`.rela.plt` JUMP_SLOT, `.rela.dyn` GLOB_DAT/ABS64). |
| `module/module.*` | `Find` (base, size, path, executable segments), `Scan`/`ScanUnique` (masked pattern; `ScanUnique` fails on more than one match and says how many), `Identify` (md5 of the file, GNU build id). |
| `log/log.*` | `Log(fmt, ...)`: Android log, tag `EVR`, every line starting `[EVR] `; stderr elsewhere (and on Android too when `EVR_LOG_STDERR` is set). |
| `runtime_quest.cpp`, `selfcheck.S` | `evr-runtime.so`, exporting `EvrRuntimeStart(const char* version)` and `EvrRuntimeVrapiReady()` (called by the loader's signature, `crates/evr-loader-quest/src/lib.rs:152`). |
| `game/pins.h` | THE pins table: the known libr15 identity (md5, build id) and each hooked function's mangled name + `.dynsym` vaddr + size. |
| `game/game.*` | The game thread: wait for libr15, identity check, resolve the pins with `dlsym` (cross-checked against the vaddr), install the pass-through hooks. |
| `CMakeLists.txt` | `evr-runtime.so` + the test programs. |
| `tests/` | `reloc_test`, `e2e_test`, `module_test` (+ `libevrt.so`), `bti_test`, `runtime_start_test`; `gen_vectors.sh` + `reloc_cases.txt` → `reloc_vectors.inc`; `run_tests.sh`. |

`EvrRuntimeStart` (called by the loader inside its ELF constructor, before `libr15.so` is loaded):
1. logs `[EVR] runtime <version> (build <x>) started pkg=<package> root=<root>`; `<root>` is the loader's folder
   (`EVR_ROOT`, else `/sdcard/Android/media/<pkg>/files/EVR`);
2. **kill switch**: if `<root>/evr-disable` exists it logs `[EVR] disabled by file (...)` and installs nothing
   (`adb shell touch /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-disable`; `rm` it to turn back on);
3. hooks its own `evr_quest_selfcheck_target`, checks detour + original, removes the hook, logs
   `[EVR] hook self-check ok (...)` or `FAILED` (then nothing of the game is hooked, return 1);
4. starts the game thread (`game/game.cpp`) and returns 0. That thread polls for `libr15.so` every 2 ms (60 s at
   most), logs `[EVR] libr15 base=.. size=.. md5=.. build-id=.. path=..`, and installs NOTHING unless md5 and build id
   equal `game/pins.h`; then resolves each pin with `dlsym(dlopen("libr15.so", RTLD_NOLOAD), name)`, requires it to
   equal load bias + the table's vaddr (else `pin not used`), logs `[EVR] symbols <found>/<wanted>`, installs each
   hook (`[EVR] hook <label> ok at libr15+0x.. (near|far)` or `refused: <reason>`) and `[EVR] hooks <n>/<m> installed`.
   A file `<root>/evr-nohook-<label>` skips that one hook (bisecting a bad hook without a rebuild).

Every hook is pass-through: log (rate-limited), call the original with x0-x7, return its x0/x1 unchanged. Assumes
the hooked function takes no float/vector arguments and does not return through x8 (true for the table's functions:
their argument registers are read off their first instructions, noted in `pins.h`). Strings are read with
`process_vm_readv` on our own process, so a bad pointer prints `(unreadable)` instead of faulting.

| label | function | logs |
|---|---|---|
| AddPackage | `CResourceManager::AddPackage(CSymbol64, const char*)` | first 64 calls, then every 100th: set hash + root |
| R15GameUpdate | `CR15Game::Update(u64)` | call 1 and every 600th: `frame <n>` |
| ExclusiveUpdateGame | `CncaGame::ExclusiveUpdateGame()` | call 1 and every 600th: `tick <n>` |
| SendComponentEvent / ...Global / ...AllLoaded | `CncaGameSpace::SendComponentEvent*(SComponentEvent const&, u32)` | first 24 distinct first-words of the event (= the event's name hash, measured) |
| EnableActor / DisableActor | `CncaGameSpace::{En,Dis}ableActor(SActor, EActorEnableCategory)` | first 16, then every 2000th |
| AsyncResourceIOCallback | `CResourceManager::AsyncResourceIOCallback(SIORequestCallbackData&)` | first 20: request + 4 words (near patch only, under Ducky's jump) |

`R15GameUpdate` also counts **frames**: calls with x1 == 0 are passes of `CncaGame::RunLoop` (lane F1: Update runs
four times per pass, x1 = 0..3). For 10 s after the hooks: `frames s=<n> passes=<p>/s (CR15Game::Update=..,
ExclusiveUpdateGame=..)`. Measured unworn 2026-12-20T00:04Z (lane B6): 120/s steady in one launch, 188-273/s in the
next; Update = 4 x passes and ExclusiveUpdateGame = passes in every second checked (all ten of the first launch). The worn rate is not measured.

Lane F1's functions (2026-12-20, lane B6): pass-through observers, first 10 calls each, logging ONLY what is listed
(they carry account data: never a token, an address string, a payload or a log text). Ending with
`f1 calls after the sample: <label>=<n> ...`. Measured unworn (two launches, same results):

| label | function (libr15 vaddr) | logs | unworn |
|---|---|---|---|
| NetEventGlobal | `CR15NetGame::SendComponentEventGlobal(CSymbol64)` 0x01244758 | the hash | 6 calls: delegate_* events, incl. F1's literal 0xa2e48b35c7cd078f (delegate_onearlyquitpenaltyupdate) |
| Social | `CNSProvider::Social(u64)` 0x0192fe20 | called + return address | 1 call from libr15+0x12866a8 (= F1's one call site 0x12866a4 + 4) |
| MetricLog | `NR15Logger::MetricLog(const char*, u64)` 0x0120cc50 | the length | 1 call, len=797 |
| CreateConnection | `CSysHttp::CreateConnection(u64&, const char*)` 0x00f96c08 | length, begins with `https://127.0.0.1` y/n | 2 calls: len=19 yes (F1's patched slot), len=27 no |
| GetGlobal | `CEnvironment::GetGlobal(CSymbol64, u64)` 0x00f92f2c | only symbol 0xdcbf969253dc35f8: `token-global ptr-nonnull=0/1` | 0 calls with that symbol (no queue unworn); hot, filter first; no frame cost seen |
| TcpRaise | `STcpBroadcasterData::Raise(CSymbol64, STcpPeer, const void*, u64)` 0x024fb39c | symbol + size (x4) | 14-15 calls: STcp*/SNS* message types |
| ProviderCreate | `CNSProvider::Create(u64&, const char*, ...)` 0x0192f3e4 | name if printable < 32 B, else length | `pnsovr`, `pnsrad` |
| DynTexInit | `CR15DynLoadTextureBehavior::Initialize(...)` 0x020f2ebc | x0, w1, w2, x3, x4 | 5 calls, w2 = 0..4 |
| TextureAttach | `CGTextureResource::Attach(SResourceAttachContext&)` 0x018e75c4 | x0, x1, the 64-bit name at +0x38 | 94 calls; +0x38 = texture names (font_default, common_white, ...) |
| BeginLobbyId | `CR15NetGame::BeginMultiplayerWithLobbyId(SUuid const&, u16)` 0x0128bf64 | that it was called | 0 calls (no lobby unworn) |

(Names of hashes read offline from echo-symbols `subsets/hash_lookup.json`; nothing of it is built in.)

## Features (`features/<name>/`)
Each feature resolves and hooks its own table after the identity check (`game.cpp` calls `Install` after its own
hooks). Which stage each feature runs at is decided in ONE place, `game/switches.h` (table below; since 0.11.1 everything for players is on by default).
`cosmetics/` (lane P1; owns SetItemRarity, SetSelectedRarity, RarityStr, AssignmentStr, SetColor,
Enable, SetSpriteUV, FindItem) and `wording/` (lane B6; owns SetText). Before 2026-12-20 `game/pins.h` hooked
SetText, SetItemRarity, SetRarity and SetColor itself; they moved to the features so no entry is hooked twice.

### Switch files (the EVR folder; `game/switches.h`, since 2026-12-21)
The runtime logs it once at start: `features stage B: <name> (default|on-file), ...; stage A: <name> (off-file|look-file|no on-file), ...`. Off beats look beats on. `evr-disable` still turns the whole runtime off first.

| feature | default | back to stage A (`evr-look-<name>` for each default-B one, and) | turn on | note |
|---|---|---|---|---|
| resources | B (level 2, serve) | `evr-off-resources` (off entirely, as before) | `evr-on-resources` (no change) | `evr-observe-resources` = level 1 instead |
| createjoin | B | `evr-off-createjoin` (off entirely, as before) | `evr-on-createjoin` (no change) | |
| cosmetics | B | `evr-off-cosmetics` (off entirely, as before) | `evr-on-cosmetics` (no change) | |
| wording | B | `evr-off-wording` (off entirely, as before) | `evr-on-wording` (no change) | |
| updates | B | `evr-off-updates` (off entirely, as before) | `evr-on-updates` (no change) | |
| earlyquit | B | `evr-off-earlyquit` (stage A, new) | `evr-on-earlyquit` (no change) | |
| social | B | `evr-off-social` (stage A, new) | `evr-on-social` (no change) | sends: token exchange |
| friends | B | `evr-off-friends` (stage A, new) | `evr-on-friends` (no change) | sends: roster |
| regions | B | `evr-off-regions` (off entirely, as before) | `evr-on-regions` (no change) | sends: Atlas |
| login | B | `evr-off-login` (off entirely) | `evr-on-login` (no change) | sends: device code, token renewal |
| party | always on | - | - | no switch, as on PC |
| scripts, uitext | always on | - | - | scripts from outside the APK; text into menus |
| invite | B | `evr-off-invite` (off entirely) | `evr-on-invite` (no change) | sends: Atlas |
| cdn | B | `evr-off-cdn` (off entirely) | `evr-on-cdn` (no change) | downloads: posters, cosmetics, content packs |
| combat | B | `evr-off-combat` (off entirely) | `evr-on-combat` (no change) | needs cdn |
| maps | B | `evr-off-maps` (off entirely) | `evr-on-maps` (no change) | the Christmas lobby; needs cdn |
| friendspanel | B | `evr-off-friendspanel` (off entirely) | `evr-on-friendspanel` (no change) | the panel in the menu; needs cdn |
| changeconfig | B | `evr-off-changeconfig` (off entirely) | `evr-on-changeconfig` (no change) | CHANGE CONFIG |
| scriptpatches | B | `evr-off-scriptpatches` (off entirely) | `evr-on-scriptpatches` (no change) | texts and rules inside scripts |
| queue | B | `evr-off-queue` (off entirely) | `evr-on-queue` (no change) | the FIND MATCH bar's times |
| gameheap | B | `evr-off-gameheap` (off entirely) | `evr-on-gameheap` (no change) | room in the game's own memory pool |
| speed | B | `evr-off-speed` (off entirely) | `evr-on-speed` (no change) | EchoCombat's CPU and GPU boost, lobby and combat maps, and ours in Echo Arena (`features/arena`); needs cdn but for Echo Arena; files in `files/afk` win |
| station | A | - | `evr-on-station` | `evr-observe-station` = look only |
| packages | A | - | `evr-on-packages` | the AddPackage hook: kills the Christmas lobby |
| veilnet | A | - | `evr-observe-veilnet` | look only; `evr-on-veilnet` decides nothing today |
| profiler | A | - | `evr-on-profiler` | names the cause of every slow frame, files in `EVR/profiler` (`features/profiler`) |
| pipelines | B | `evr-off-pipelines` (off entirely) | `evr-on-pipelines` (no change) | keeps the compiled shader pipelines for the next start |
| nullbuffers | B | `evr-off-nullbuffers` (off entirely) | `evr-on-nullbuffers` (no change) | zeros in the buffer slots a draw leaves empty (GPU page faults) |
| fullview | B | `evr-off-fullview` (off entirely) | `evr-on-fullview` (no change) | models that vanish in view: the culling view holds both eyes |
| drawset | B | `evr-off-drawset` (off entirely) | `evr-on-drawset` (no change) | less work for each draw (`features/drawset`) |
| fencepool | B | `evr-off-fencepool` (off entirely) | `evr-on-fencepool` (no change) | no two uploads get the same Vulkan fence: Echo froze while loading a lobby (`features/fencepool`) |
| uploadpools | B | `evr-off-uploadpools` (off entirely) | `evr-on-uploadpools` (no change) | two uploads at once spoiled each other's commands and the graphics chip stopped (`features/uploadpools`) |
| leandraw | B | `evr-off-leandraw` (off entirely) | `evr-on-leandraw` (no change) | no unused tables for each draw (`features/leandraw`) |
| framewait | B | `evr-off-framewait` (off entirely) | `evr-on-framewait` (no change) | a slow frame does not wait for the display on top (`features/framewait`) |
| sharpmenu | B | `evr-off-sharpmenu` (off entirely) | `evr-on-sharpmenu` (no change) | the headset sharpens the menu's image |
| foveation | B | `evr-off-foveation` (off entirely) | `evr-on-foveation` (no change) | Echo's own foveation, in Echo Arena only; `evr-test-foveation`: everywhere, for a test |
| settingspage | B | `evr-off-settingspage` (off entirely) | `evr-on-settingspage` (no change) | the page EVR-Runtime in the settings menu |
| quit | B | `evr-off-quit` (off entirely) | `evr-on-quit` (no change) | the menu's QUIT closes the game (`features/quit`) |
| effects | B | `evr-off-effects` (off entirely) | `evr-on-effects` (no change) | no particle effect plays on at 0,0,0 when its actor is gone (`features/effects`) |

Test switches (`evr-test-*`, `evr-nohook-<label>`, `evr-selftest-http`, `evr-off-crashlog`, `evr-off-guard`) are not in the table and keep their meaning. Tools: `tools/season_check.sh` clears every switch file before its launch, so with no argument it now measures the DEFAULT (the nine at stage B); `stageA` as its second argument lays the nine `evr-look-` files (every feature at stage A, the old no-file folder). `tools/worn_check.sh` reads the recorder only and touches no switch file.

## Build

Everything for the kit, without Docker: `quest/build.sh` (`quest/README.md`). Only the runtime:

    cmake -S runtime/quest -B build-quest -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29
    cmake --build build-quest        # build-quest/evr-runtime.so and the tests

The version comes from the workspace `Cargo.toml`. `-DEVR_QUEST_TESTS=OFF` builds only the runtime.

## Tests

All feature tests on a device or an emulator, no Docker: `tests/run_device.sh` (what it needs is at its top; game tables for
two of them: `tests/make_tables.py`, never commit its output). The engine tests in a container:

Container (any AArch64 host with Docker, e.g. an Apple-silicon Mac), image pinned by digest:

    docker run --rm --platform linux/arm64 -v "$PWD/runtime/quest":/q \
      gcc@sha256:88d9a01a358648badc61610626de8e576d67aaa619f013159442fdb304cac595 bash /q/tests/run_tests.sh

`run_tests.sh` regenerates the relocator vectors with GNU as + ld, builds and runs all five programs, then builds the
relocator with one deliberate bug (the conditional far form skipping 16 bytes instead of 20) and requires both
`reloc_test` and `e2e_test` to FAIL with it (positive control).

Headset: push the programs (and `libevrt.so`, `evr-runtime.so`) to `/data/local/tmp/<dir>` and run them from
`adb shell` (`LD_LIBRARY_PATH=<dir> ./module_test <md5> <build-id>`, `EVR_LOG_STDERR=1 ./runtime_start_test
<dir>/evr-runtime.so`). They touch only their own code.

What the tests cover:
- `reloc_test`: 45 assembler-derived vectors (every kind at both edges of its range, near and far form, input
  assembled at A and expected output assembled at O by `ld --defsym T=… -Ttext=…`), 8 refusals (BC.cond, the
  CMPBR class, UDF, unallocated classes, SVE, an unallocated SIMD literal load), and block rules (branch into the
  overwritten range, X17 in use, a refusal anywhere in the block).
- `e2e_test`: 20 assembly functions, each beginning with the kind under test, hooked in five modes (near 4-byte B;
  far 16-byte patch with the trampoline more than 4 GiB away so every far form runs; far through `/proc/self/mem`;
  the BTI/PAC layouts near and far); each call checked before, during (detour + original), on the trampoline alone,
  and after Remove, with the bytes compared after Remove; plus 2000 Install/Remove rounds while another thread calls
  the function (near patch).
- `module_test`: md5 against RFC 1321 vectors, `Identify` against `md5sum` and `readelf -n` run outside the program,
  unique / multiple / no-match scans, bad patterns, the import hook on a RELRO (`-z now`) library (PLT call and
  address-taken slot change, other modules do not, restore works).
- `bti_test`: guards its own page with `PROT_BTI`, proves the guard is live (an indirect call to a function without
  a landing pad dies with SIGILL in a child), hooks a `BTI c` function and a `PACIASP` function and calls them
  indirectly, and repeats the control after Remove. Skips (says so) where the kernel refuses `PROT_BTI`.

Measured 2026-12-20 (UTC) at commit of this README:
- Container, gcc 14.4.0 / binutils 2.44, arm64 (CPU flags `paca` and `bti` present): reloc_test 145/145,
  e2e_test 553/553 (concurrent: 2000 rounds, ~65 million calls on the other thread, 0 bad results), module_test
  27/27, bti_test 22/22 (control SIGILL before and after hooking), runtime_start_test self-check ok; both mutated
  builds failed (4 FAIL lines; SIGILL).
- Quest 3 (`2G0YC5ZF8S00DX`), NDK r27c build, page size 4096, from `/data/local/tmp`: reloc_test 145/145,
  e2e_test 553/553 (2000 rounds, ~44 million calls, 0 bad), module_test 27/27, bti_test SKIP (the kernel refused
  `PROT_BTI`: no BTI on this CPU, so BTI enforcement is not measured on the headset), runtime_start_test:
  `[EVR] runtime 0.10.3 started pkg=./runtime_start_test libr15 not loaded yet` and `[EVR] hook self-check ok`.
  Not measured: anything inside the game process (the libr15 identity line, SELinux rules for an app process).

Measured 2026-12-20T04:25Z (UTC) INSIDE the game (Quest 3, app com.readyatdawn.afk, evr-quest.apk with the loader,
this runtime pushed to `files/EVR/evr-runtime.so`, nobody wearing the headset, 40 s launches, force-stopped after):
- the hook self-check passes in the app process (`hook self-check ok (... near)`): the app may mprotect code pages and
  run anonymous RX trampoline pages; all 9 game hooks went in with the near patch, none needed `/proc/self/mem`;
- `[EVR] libr15 base=0x737b029000 size=58533176 md5=2b58d424ad2be76fb2cc1b9a50004a77
  build-id=b243509c08ce677aeb95fa348016949b3fc45230` ~0.3 s after the loader; `[EVR] symbols 9/9`; `hooks 9/9 installed`;
- AddPackage: 2 calls in 40 s, both with root NULL; CR15Game::Update and CncaGame::ExclusiveUpdateGame both run with
  nobody in the headset (Update ~4 calls per ExclusiveUpdateGame call); the events' first 8 bytes are name hashes
  (29 of 29 named `delegate_*` / `evt_*` / `event_*` by the echo-symbols list, offline); SetText's x3 is the UI text
  ("MAIN MENU", "FRIENDS LIST", ...). Kill switch: with `evr-disable` present the runtime logged `disabled by file`
  and the game ran.
- Engine fix found here: `Install` now stores `*original` BEFORE the patch goes live (a function running on another
  thread, e.g. the per-frame update, could enter the detour before the trampoline address was published). The detours
  also spin until their slot is set. reloc_test 145/145 and e2e_test 553/553 on the headset after the change.

## Stage 3 (lane B5): platform layer wired in, M8, M9, cosmetics observers

What changed:
- `platform/` (lane B4's layer) is part of `evr-runtime.so`: `add_subdirectory(platform)`, `evr_quest_platform`
  linked, `-Wl,--gc-sections` and `-Wl,--exclude-libs,ALL` (EvrRuntimeStart stays the only export, MEASURED with
  llvm-readelf). `quest/build.sh` builds `crates/evr-http-quest` before the CMake step. The test build of this folder
  now also needs that Rust library (`tests/run_tests.sh` compiles without CMake and needs no change: NOT re-run
  tonight; the NDK test build of `identity_test` and `fake_r15` passed).
- `EvrRuntimeStart` first sets `evr::SetDataDir(<folder of evr-runtime.so>/data)`; in the game that is
  `/data/data/com.readyatdawn.afk/files/evr/data` (found with `dladdr`, no package name compiled in), writes and reads
  back `write-test` there and logs `[EVR] platform ok data=<dir> write-test ok`.
- ONE log function: `evr::Log` (core.h's PC interface, implemented in `platform/files_quest.cpp`: Android log tag
  `EVR` + `evr-runtime.log` in the EVR folder, beside `evr-loader.log`, private values hidden). `log::Log` (B2's) is now only a printf formatter that passes `"[EVR] <line>"` to
  it. Kept `evr::Log` because the PC code still to be ported calls it and it writes the PC's log file. The engine's
  test programs link without the platform layer, so `log.cpp` references `evr::Log` weakly and prints itself when
  it is absent.
- HTTP self-test, OFF unless asked: with a file `evr-selftest-http` in the EVR folder the runtime does one GET of
  https://example.com/ on its own thread and logs `selftest http status=<n> sha256=<first 8> bytes=<n>`; without the
  file no request is made.
- Pins table: each pin may carry `first` (the first instruction word that must be in memory, else no hook) and
  `near_only`. New hooks: `AsyncResourceIOCallback` (M9: first 20 calls, the request's address and first four 8-byte
  words), `SetItemRarity`, `SetRarity`, `SetColor` (first 10 calls each, x0-x3). Check-only table `kFriendsPins` (M8).
- After the hooks the game thread logs `rate s=<k> CR15Game::Update=<n>/s CncaGame::ExclusiveUpdateGame=<n>/s` once
  a second for 20 s.
- `tests/identity_test.cpp` + `tests/fake_libr15.cpp`: the unknown-build rule off the game.

AsyncResourceIOCallback in this libr15 does NOT start with a compiler prologue: its first word is `b 0x1a84a10`, into
code added by Ducky's patch (it calls a function pointer stored at libr15+0x37d2560 when set, runs the displaced
`sub sp,sp,#0x70` and jumps back to +4). Our hook replaces only that first word (near patch, enforced) and the
trampoline carries the relocated `b`, so Ducky's code still runs after our detour. A 16-byte patch would break it.

Measured 2026-12-20T04:50-04:54Z (UTC) on the Quest 3, app com.readyatdawn.afk, runtime stripped (md5 729681a5),
nobody wearing it, 45 s launches, force-stopped:
- `platform ok data=/data/data/com.readyatdawn.afk/files/evr/data write-test ok`; `symbols 13/13`;
  `friends pins 5/5 ok; behaviour type at libr15+0x2ba17a0 = 0xd50027525038ec0a ok`; `hooks 13/13 installed`, all near.
- With `evr-selftest-http`: `selftest http status=200 sha256=25ddf2c8 bytes=577`, 0.1 s after start. Without: no line.
- With `evr-nohook-AddPackage`: `hook AddPackage skipped (evr-nohook-AddPackage present)`, `hooks 12/13 installed`.
- Rates (unworn): CR15Game::Update 1768-2317/s, CncaGame::ExclusiveUpdateGame 442-580/s, a steady 4:1. The display
  modes listed by `dumpsys display` are 60/90 Hz (and 98/99): neither function runs at a display rate with nobody
  in the headset (INFERRED: the unworn app is not paced by the compositor; re-measure worn).
- io: 20 calls in the first second after the hooks; `w0=0x4`, `w1` a pointer shared by two calls with `w2=0` and
  `w2=1`, `w3` a pointer. Read with the Quest function's own loads (0x2543460-0x2543480: `[x0+0x10]` index,
  `[x0+8]` resource, `[x0+0x18]` stored to resource+0x40+index*8, `[x0+0x20]` to resource+0x50+index*8, `[x0]`
  compared with 4), the request is laid out as on PC (`runtime/src/core/resources_pc.cpp:5-6`).
- Cosmetics: SetColor 3 calls (x1 = primitive id 0x7, 0x10, 0xc; x2 the colour's address), SetItemRarity and
  SetRarity 0 calls (no item frames shown with nobody in the headset).
- identity_test (shell process, /data/local/tmp): a library named libr15.so with md5 2ce2d742 -> `libr15 is not the
  known build (...); installing nothing`, no symbols/hook line, the fake's first word unchanged.
- Ducky's counts (streaming count): `is none of` 11, `md5 ... is none of` 11, `on` 68, FATAL 0 with 13 hooks, with 12,
  and with `evr-disable` (nothing installed); lane B3 measured `on` 69, so the drop of one is not this build's.

Size of `evr-runtime.so` (MEASURED, NDK r27c Release): before 1,622,160 bytes (440,768 stripped), after 9,075,864
bytes (2,407,184 stripped). The stripped file is what is pushed (`target/quest/evr-runtime.stripped.so` in lane B5's
build; `quest/build.sh` leaves the unstripped one in `target/quest/evr-runtime.so`).

## The season check: run it after EVERY build you install (lane B13, 2026-12-20)
`runtime/quest/tools/season_check.sh`, copied to the build machine and run there (it drives adb):
`bash season_check.sh` = one unworn 45 s launch with NO switch file, then the COUNT of the base app's `xmas` lines for
that game pid (the standing recorder's file, plus its own in-memory stream count); more than 0 = PASS (exit 0), 0 =
FAIL (exit 1). Optional: `bash season_check.sh 45 evr-on-packages` (a control with switch files), a third argument for
another recorder file. It prints counts only, never a log line. Why: an inline hook on a function Ducky's runtime
checks the code words of (AddPackage) turned the Christmas lobby off with no error anywhere
(`features/resources/README.md`). A new main hook on any libr15 function is a candidate for the same failure: read
Ducky's `CodeMatches` tables (afk_season.cpp, and the other afk_*.cpp files' word checks) before adding one.
MEASURED by lane B13 (2026-12-20, 45 s, recorder and stream counts equal): runtime 8fa90b7c (AddPackage hooked)
FAIL, xmas 0, `SEASON: refused` 1 (its reason line names `r15+2543238`); runtime 853a932b (this fix) PASS, xmas 7 (and 4cfb8332, the same fix after comment edits, PASS, the same counts),
refused 0, `SEASON: ... added` 1, `hooks 15/16 installed`; control `evr-on-packages` FAIL, xmas 0, refused 1, 16/16.

## The worn-round check: run it on every worn round's game pid before blaming the runtime (lane B15, 2026-12-20)
`runtime/quest/tools/worn_check.sh`, copied to the build machine: `bash worn_check.sh <game pid>` reads the standing
recorder's file by COUNTS only and says CONFOUNDED (exit 1) when, inside that round, the headset came off (system
`DonController` doff lines), the app's VrApi lines stopped for more than 20 s (out of VR focus) or the app opened more
than 60 audio streams in any 20 s; else CLEAN (exit 0). Why: the owner's round m1 (runtime 604d854e, no switch file:
silent Combat, "a smoke billowing animation" before the lobby, twice) against m2 (`evr-disable`: sound, no smoke)
looked like ours, but m1 holds a headset removal during the first load (MEASURED from the recorder: doff 17:53:58,
don 17:56:27 local; no VrApi line for 188 s; the game loop unthrottled at ~450 passes/s; 2589 audio-stream lines,
peak 380 per 20 s, against the system audio service's 1802 error lines in that gap; the lobby loaded only after the
don). m2 and the four earlier worn rounds r1-r4 had no removal and peaked at 10 per 20 s. Unworn, the base app's
counts are equal with the runtime on and off (lane B15: ASB 9/9, AAudio 4/4, Loading level 2/2, xmas 7/7, every
`FX2_` word and every Ducky first token the same but `olgate` 6/5); an unworn launch never reaches the lobby load
(no VR focus), so a lobby-time or match-time sound fault cannot be seen unworn. MEASURED results:
m1 (pid 3639) CONFOUNDED, m2 (7795) CLEAN, r1-r4 (13855, 16168, 17963, 21613) CLEAN.

## Limits of the engine (read before hooking a game function)

- Hook FUNCTION ENTRIES only. X17 is clobbered by the patch and the trampoline's jumps (AAPCS64 IP1: free at a
  function entry, not in the middle of one).
- Absolute jumps are `LDR X17, #8; RET X17; .quad` (not `BR X17`): `BR` into a BTI-guarded page must land on a
  landing pad and the jump back into the middle of a function never does; `RET` needs none. Found by bti_test
  (`BR X17` back into a guarded page died with SIGILL). Cost: a return-stack mispredict per jump.
- Refused, never guessed: any PC-relative or unrecognised encoding outside the list above (including BC.cond and
  the compare-and-branch class), a branch inside the overwritten range that targets the range, a branch in the next
  256 bytes back into the range, X17 used by the overwritten instructions when the trampoline needs X17 (the check
  over-approximates: any 5-bit register field holding 17 counts), and, for the 16-byte patch, a BR/RET/far B in the
  first three instructions (the function may be shorter than the patch). A branch into the range from further away
  is NOT detected.
- The near patch needs a free page within ±128 MiB of the target; otherwise the 16-byte patch is used.
- Concurrency: every word is one aligned 32-bit store, so no half-written instruction is ever executed; the near
  patch is one word, so a thread entering the function sees old or new. Not guaranteed: a thread executing inside
  the first 16 bytes (20 with the BTI/PAC layouts) while the 16-byte patch is written or removed.
- Trampoline pages are one per hook and are never unmapped (a thread may still be inside one): Remove leaks a page.
- Writes use `mprotect(RWX)` and restore the mapping's own protection (keeping `PROT_BTI` on a guarded page), and
  fall back to `/proc/self/mem` when mprotect is refused. The trampoline page is mapped RW and then made RX
  (anonymous executable memory). Whether an app process's SELinux domain allows both is NOT measured (INFERRED to
  be allowed from the JITs apps run; the headset run was a shell process).
- 64-bit literals in far forms are 4-byte aligned, not 8: fine on Linux/Android user space (alignment checking off).
- PRFM (literal) out of range becomes NOP (a prefetch has no architectural effect); ADR/ADRP into XZR become NOP.
- `Identify` on a library mapped straight out of an APK (`base.apk!/lib/...`) hashes the ELF's bytes inside the
  APK, located through `/proc/self/maps`; that path is NOT exercised by any test yet.
- Import hooks do not read DT_REL, DT_RELR or Android-packed relocations (a GLOB_DAT inside a packed `.rela.dyn` is
  missed); FORTIFY can turn a call into a different import (`strlen` → `__strlen_chk`, measured on the headset).

## Hook owners: one hook per function entry (lane B7, 2026-12-20)

Every libr15 function entry carries at most ONE mechanism. The owner is the feature that will act on the function;
the others' logging moved into the owner. MEASURED in the game (launch L0, pid 9870): `symbols 16/16`,
`hooks 16/16 installed`, `cosmetics: stage A hooks 8/8`, wording 1, `friends observers 2/2`, `[EVR.CDN] observers
1/1`, resources: no inline hook (slot chain, levels by file).

| Function (libr15 vaddr) | Owner | Mechanism | Switch | Moved here from |
|---|---|---|---|---|
| `CResourceManager::AsyncResourceIOCallback` 0x2543448 | `features/resources` | chain through Ducky's slot 0x37d2560 (no code patch); `res io` lines = the old observers' content | `evr-nohook-AsyncResourceIOCallback` (keeps the slot chain out: checks only); `evr-off-resources` | game.cpp M9 inline observer (removed), cdn `cdn.AsyncIO` inline observer (removed) |
| `CGTextureResource::Attach` 0x18e75c4 | `features/cdn` | inline observer `cdn.Attach`, now also the name at +0x38; every Attach of common_white / evr_lobby_poster logged (first 4) | `evr-nohook-cdn.Attach` | game.cpp TextureAttach (B6) |
| `CR15DynLoadTextureBehavior::Initialize` 0x20f2ebc | `features/friends` | inline observer `DynLoadInit` (logs the same registers B6 logged) | `evr-nohook-DynLoadInit` | game.cpp DynTexInit (B6) |
| `CR15DynLoadTextureBehavior::LoadAndApplyTexture` 0x20f31c8 | `features/friends` | inline observer `DynLoadApply` | `evr-nohook-DynLoadApply` | (only owner) |
| `CResourceManager::AddPackage` 0x2543238 | `game/` | inline; calls `resources::packages::Before/After` around the original | `evr-nohook-AddPackage` | (resources' package side is a call, not a hook) |
| `CR15Game::Update` 0x11fd81c | `game/` | inline; calls `friends::OnFrame()` on x1 == 0 | `evr-nohook-R15GameUpdate` | |
| SetText, cosmetics' 8, F1's 8 others | wording, cosmetics, game/ | inline | `evr-nohook-<label>` | (lane B6) |
| `CR15NetGame::SetEarlyQuitPenaltyLevel` 0x126ad54, `CR15NetEarlyQuitPenaltyExpression::operator()` 0x2321ba0, `CR15NetGame::EarlyQuitFeatureFlagsCB` 0x126ac24 | `features/earlyquit` | inline (its own 3; no other owner); stage B patches the mask word at 0x126ac3c | `evr-nohook-EqSetter`, `-EqExpression`, `-EqFlagsCB`; stage B `evr-on-earlyquit` | (lane E1; wired by B8) |

### Callbacks the six features of lanes U1, Y1, E1 take from existing hooks (lane B8, 2026-12-20)
No new hook on a shared function: every one rides a detour above. MEASURED in the game (launches L0-L8 of lane B8,
runtime 0d0cfd27 stripped): `symbols 16/16`, `hooks 16/16`, earlyquit `observers=3/3`, no crash in 9 launches.

| Hook (owner) | Callback added | Feature |
|---|---|---|
| `CR15Game::Update`, x1 == 0 (game/) | `friends::OnFrame`, `party::OnFrame`, `updates::OnFrame`, `earlyquit::OnFrame`, `invite::OnFrame(x0)` in that order | friends, party, updates, earlyquit, invite |
| `CncaGameSpace::SendComponentEvent` (game/ `EventCommon`) | `updates::OnComponentEvent(x0, x1)` | updates |
| `CNSProvider::Social` (game/ `DSocial`) | result through `party::OnSocialAccessor` (stock unless party stage B) | party |
| `STcpBroadcasterData::Raise` (game/ `DTcpRaise`) | `party::OnTcpRaise`; true (party stage B only) eats the message | party |
| `NR15Logger::MetricLog` (game/ `DMetricLog`) | `invite::OnMetricLog(x0, x1)` (lengths only in stage A) | invite |
| `CCanvasUICS::SetText` (wording) | `updates::FilterText(x2, text)` before wording's own table | updates |
| resources registry (slot chain) | updates' 3 and createjoin's 2 transforms for `mnu_master_lowspec` | updates, createjoin |

Install order in `Work()`: cosmetics, wording, earlyquit, social, the token source (`social::Token`) handed to friends
and invite, friends, cdn, party (with libr15's executable range), invite, resources, updates, createjoin. Every callback
is safe before its feature's Install (each returns at once on an unset atomic stage; READ in each .cpp).

Menu cards for the owner (send nothing; display only): on
`adb shell touch /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-on-resources /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-on-createjoin`,
off `adb shell rm /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-on-createjoin /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-on-resources`.

Resources housekeeping (lane B8): after a larger-buffer serve, the stock buffer goes back through the request
allocator's `FreeAligned` (vtable +0x40) when its `MemIsInAllocator(ptr, size)` (+0x70, a pure range check) says the
allocator owns it; else it stays leaked and counts as kept. Line: `res stock buffer after the new one: freed N, kept M`.
MEASURED in the game: same bytes through the allocator (L7) freed 2 kept 0; the cards (L8) freed 1 kept 0; 60 s each,
no crash.

## Resources: what lane B7 added (all behind `evr-on-resources`, level 2)
- Quest keys: `resources::RegisterQuestTransform(packaging_type, name, index, fn, user, label)` matches by the resource
  NAME and the buffer INDEX (0 descriptor, 1 payload), whatever the runtime type (MEASURED in the game: every texture
  has runtime type 0xb3ebe9e0bf0eb81f = CGTextureResource). Served on every load. A served Quest entry logs
  `res replaced type=<file type> name=<name> size=<bytes> idx=<0|1> (in place | new buffer from the request's allocator)`.
- Local files: `res-<type 16 hex>-<name 16 hex>.bin` in the EVR folder, type = 0xe2efe7289d5985b8 (Quest descriptor,
  buffer 0) or 0x489bb35d53ca50e9 (Quest payload, buffer 1), at most 16 MiB each; one `res local file registered` line
  each. Nothing is read without `evr-on-resources`.
- Watch lines (level 1 and 2): `res watch name=... idx=... type=... size=...` and, for a descriptor, its 14 u32 fields
  at 192..247 (numbers only), for common_white, evr_lobby_poster and every local file's name.
- Test switches (level 2 only): `evr-test-res-same` (common_white served with its own bytes, both buffers);
  `evr-test-res-alloc` (every served replacement takes the larger-buffer path: AllocAligned through the request's
  allocator, same guard).
- The test poster (1024x512, made by lane C2's converter from a generated picture): turn on with
  `adb shell touch /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-on-resources`, off with
  `adb shell rm /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-on-resources`. It shows only once something
  requests the resource `evr_lobby_poster` (0x85c8a8ec5d6c774a): that is EVR-Runtime's own name (PC `cdn_pc.cpp`), not
  in the stock Quest packages (echo-symbols' Quest membership has no such hash), and the names set that would mount it
  is not ported; unworn in 150 s it was never requested (lane B7 launch L4).

## Crash safety (lane CS1: `crash/`)

The PC's `InstallCrashLog` + `InstallFaultGuard`, for the Quest. At start, right after the kill switch, ONE line:
`crash log on, guard on` (variants: `crash log off (evr-off-crashlog)`, `guard off (evr-off-guard)`, `guard on (stops
a hook after N faults)`, `crash log FAILED (...)`). With BOTH `evr-off-crashlog` and `evr-off-guard` in the EVR folder
nothing is installed, every guarded read is the plain read it was before, and there is no line. `evr-disable` still
means nothing loads (it is checked first).

**The crash line.** A fatal SIGSEGV, SIGBUS, SIGILL, SIGFPE or SIGABRT writes one line, once per process, to
`evr-runtime.log` in the EVR folder and to the Android log (tag `EVR`, priority E), then the handler that was there before ours
runs exactly as if we were not there (debuggerd's tombstone is still written):

    00:12:19.828 E [EVR] [EVR.CRASH] SIGSEGV (11) code 1 addr 0x0000000000000010 pc libr15+0x1a2b4c lr libr15+0x1a2a10 tid 4321

Read it as: the signal and its number; `code` (> 0 = a fault of this thread: 1 = SEGV_MAPERR no page there, 2 =
SEGV_ACCERR wrong permission; <= 0 = the signal was SENT, e.g. -6 = tgkill from abort()); `addr` the faulting data
address (for a sent signal it is not an address); `pc` the instruction and `lr` the return address (normally the
caller), each as `<library without .so>+0x<offset>`. For `libr15` the offset is the vaddr the pins and
`objdump --start-address` use (load bias subtracted); `evr-runtime+0x..` is our own code (`llvm-addr2line -e
evr-runtime.so 0x..` on the unstripped build); `?` = no module (a jump to garbage, or anonymous memory such as a hook
trampoline page: then `lr` usually still names the caller). The module table is read at install and again once
libr15 is identified (no line for that).

**The guard** (`crash/guard.h`). Every hook body that reads memory the game handed it does it through the guard: one
`process_vm_readv` on our own pid per read, so a bad pointer is a failed read, never a signal. Failed = fail closed: the
hook calls the original with the game's arguments unchanged and returns its result; one line
`guard: <hook> bad read at 0x... (fault k/N); the call passes through unchanged`; after N faults (file
`evr-guard-faults` in the EVR folder, 1..1000, default 3) `guard: <hook> stops reading for this session (N faults)`
and that hook reads nothing more (it still passes every call through). Why not `sigsetjmp` + a jump from the crash
handler: it would break if anyone replaced our handler later, and a jump out of a fault inside a callee leaves that
callee's locks held (updates' `FilterText` compares the text under a mutex). Cost per guarded read: ~320-420 ns (8 or 32
bytes or a 24-character string; plain read 0.3-2.2 ns, `sigsetjmp` 4 ns), MEASURED in the arm64 container on an
Apple-silicon Mac, 5 runs; not measured on the headset.

Guarded hook bodies (C4): the three SendComponentEvent hooks (`game/game.cpp` EventCommon: event words 0-3, a copy is
handed to updates' callback), SetText (`features/wording`: the text, up to 4096 bytes, before updates, regions,
TextToPass and strlen read it), SetEarlyQuitPenaltyLevel (`features/earlyquit`: this+0x64820..+0x64834) and the
early-quit expression (out+0x00..+0x18), AsyncResourceIOCallback at serve level (`features/resources`: the request
header +0x00..+0x38), the GUILD row's canvas name (`features/regions` GameCanvasAsset: canvas+8, then +0x38). Every
other hook body either reads nothing the game handed it (values and counters only) or already read through
`process_vm_readv` (SafeRead / SafeStr in game.cpp, cosmetics, friends, cdn, party, social, invite, earlyquit's flags).

**Tests** (`crash/tests/run_container.sh`, the gcc image above): 34 tests (C1 line per signal, pc/lr naming, no
allocation in the handler, stack overflow on the alternate stack; C2 chain to SA_SIGINFO / plain / SIG_DFL / SIG_IGN,
the previous sa_mask, one line, installing twice refused, a handler replaced later; C3 fail closed, stop after N,
config, page edges, pass-through through a real inline hook; C5/C6 switches and the start line), the bench, and five
planted bugs each of which must fail only its own rule's tests.

**Headset check list** (the headset lane):
1. Start the game as usual: the line `crash log on, guard on` right after `runtime ... started`; no `guard:` lines
   in a normal session (a `guard:` line names a hook that got a bad pointer: report it).
2. Deliberate crash, TEST-ONLY: `touch <EVR>/evr-test-crash <EVR>/evr-test-ok`, launch: 30 s after start
   `guard: test-crash bad read at 0x10 (fault 1/3)...`, `test-crash: faulting now on purpose ...`, then
   `[EVR] [EVR.CRASH] SIGSEGV (11) code 1 addr 0x0000000000000010 pc evr-runtime+0x... lr evr-runtime+0x...` and the
   game dies. C2 on the headset: a NEW tombstone (`adb shell ls -l /data/tombstones/` before and after, or
   `adb bugreport`-free: `adb shell dumpsys dropbox --print | grep -c TOMBSTONE` counts) for com.readyatdawn.afk, and
   Ducky's runtime / the game behave as before the fault. Remove BOTH files afterwards (`evr-test-crash` alone does
   nothing).
3. `touch <EVR>/evr-off-crashlog <EVR>/evr-off-guard`: no crash/guard line at all and the session as at fd32378.

**The game's breakpad takes SIGSEGV after us** (lane B16, MEASURED on the headset 2026-12-20). libr15 installs
`google_breakpad::ExceptionHandler::SignalHandler` (libr15+0xfb1c20) about 4 s after our start and does not chain to
ours; having written its minidump it kills the process by SIG_DFL, so Android writes NO tombstone and no dropbox
native-crash entry for this app, with or without our runtime (the system's record of a crash is only ActivityManager's
"has died" and Zygote's "exited due to signal 11", the same with our crash log off). So `crash::Reassert()` runs from
the frame hook (every 600 Update calls): once per process, if SIGSEGV is no longer ours, ours goes back in front,
chaining to the handler that took over, with ONE line: `crash log: SIGSEGV had been taken over by libr15+0xfb1c20;
ours put back in front of it (5 signals, 0 still ours), it still runs after our line`. A second entry into our handler
goes to the Install-time handler (debuggerd's, `linker64+0x...`), so a breakpad that declines and restores ours cannot
loop. The test crash also logs `test-crash: SIGSEGV handler now OURS|NOT ours (<module+off>); ours chains to ...`.
