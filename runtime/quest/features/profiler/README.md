# features/profiler: what cost each frame

**On only with `evr-on-profiler`.** Without it nothing is hooked, no thread runs, and each stopwatch call is one load.

Every slow frame gets a cause. The time a frame lost (its length minus one refresh) is handed out in this order, measured things
first, remainders last (`profile_rules.h`, `Attribute`):

| Cause | From |
|---|---|
| `shader-compile` | time in `vkCreateGraphicsPipelines` / `vkCreateComputePipelines`, any thread. Echo holds a busy lock meanwhile, so every thread that draws waits |
| `evr-runtime` | each feature's `OnFrame`, our event and text hooks |
| `file-read` | `read` and `AAsset_read` called by libr15 on the game thread |
| `game-log` | `NWriteLog::WriteLogV` on the game thread |
| `gpu` | waits in `vkWaitForFences`, `vkGetQueryPoolResults`, `vrapi_SubmitFrame2` (also the render thread's), or a late frame while the app's GPU time fills the refresh |
| `no-core` | ready but not running: `/proc/self/task/<tid>/schedstat` |
| `page-fault` | blocked while major page faults were counted (`getrusage`) |
| `level-load`, `player-join` | the rest, while a level loads or within 2 s of a join or leave (seen from the log's format strings, never the values) |
| `low-clock` | the part of the CPU time a full clock would have saved |
| `game-cpu`, `thread-wait`, `display-wait` | the remainder: working, blocked, or on time but shown late |

These are rules, not proof: a compile on another thread counts in full although the game thread may not have needed the lock, and
`thread-wait` does not say which thread.

## Files, in `<EVR folder>/profiler/`
- `summary.txt`: written every 10 s. Causes ranked for the run and for each place (menu 1, lobby 1, lobby 2 ...), our own work per
  feature, the busiest threads, the profiler's own cost, which sources worked. `summary.previous.txt` is the last run's.
- In `frames.log`, `G` lines: what the images, buffers and Vulkan memory made since the menu take, by kind, again whenever the sum
  has moved by 64 MB (`gpu_memory.h`).
- `frames.log`, `frames.1.log` ...: 6 files of 2 MB at most. `S` a second's totals (`players`: the other players the game moves, `bodies`: those its physics holds together, both a frame), `F` its longest frames, `E` events (loads, joins,
  low memory, thermal, no frame for 2 s), `V` Meta's statistics line, `M` memory, disk, clock, resolution, `T` threads, `O` downloads and
  hashing.
  `W` and `w` lines, every 2 s: what one frame draws (`draw_census.h`). `W` all draws and the time they took the threads that made them;
  `w L|A|I <resource> ` by model (level, a model that moves, copies; `copies` = how many of it); `w l <number>` the level's meshes one by
  one with their place. Off with `evr-nocensus`.
- `runtime.log` ...: 4 files of 1 MB at most, a copy of the private `evr-runtime.log`, led by its last 192 KB (a crash of the run before
  is there). `log/redact.h` hides links, addresses, ids, tokens, codes and names.

- `samples.log` ...: 4 files of 8 MB at most, about 3 MB a minute, and `maps.txt`. Every 5 ms of the game thread's own CPU time: where it
  is in the code and the return addresses on its stack (`sampler.h`). Off with `evr-nosamples`.

`python runtime/tools/quest_profile.py <folder>` ranks the causes over all files. `python runtime/tools/quest_samples.py <folder> --lib
<libr15.so> --slow 12` names the game's functions that fill the seconds in which a frame took the game thread 12 ms or more.

## What cannot be measured from inside the app
- The GPU time of a single frame: Meta's line gives one average a second, and only while its log line reaches us (`logcat --pid`).
- Which shader or effect is expensive on the GPU, and what the compositor does.
- GPU page faults: the kernel's log is closed to apps.
- Android's low-memory kills of other apps and `onTrimMemory`. Free memory and swap are recorded instead.
- Other apps' CPU use. It shows only as `no-core`.
- Swap-ins per thread other than the game thread.
- Pipelines made before frame 120, when the Vulkan functions are not hooked yet (EchoCombat must find them first).

## Cost
Per frame three system calls and about 20 clock reads, plus two clock reads per timed call. `summary.txt` gives the cost measured in that
run. Numbers so far: PARITY.md. **Not yet run inside the game on a headset.**

Meta's line comes from a `logcat` child behind a small shell. The shell waits on a pipe only the game holds, so both end with the game.

Hooks: `vrapi_WaitFrame`, `vrapi_BeginFrame`, `vrapi_SubmitFrame2`, `vrapi_CreateTextureSwapChain3`, `read`, `AAsset_read` in libr15's import
table (each off with `evr-nohook-<name>`); `WriteLogV` inline (near patch only; **only with `evr-hook-WriteLogV`**: with EchoCombat's content in use the game dies at the start with it, cause unknown; without it `game-log`, `level-load` and `player-join` are not told apart); four entries of the engine's Vulkan
table, after three others were found to hold the driver's own functions.
