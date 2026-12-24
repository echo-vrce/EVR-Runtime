# gameheap: room in the game's own memory pool

Echo makes its "System" pool once, at 400 MB. Loaded levels, players and their pictures all take from it. When it is full
an allocation returns nothing; `CGRenderTexturePool::AcquireInternal` (0x18b3fe4) does not check and writes to address 8.
That was the crash of 2026-12-22 03:39, after a second lobby.

EchoCombat (`afk_memsys.cpp`) raises the pool too, from a thread that waits for `libr15.so`. On that start, and on two
others the same night, the game was faster and kept 400 MB. Here the change runs on the thread that loads the libraries:
Android calls `JNI_OnLoad` after each `System.loadLibrary`, our `libvrapi.so` passes that on (`EvrRuntimeVrapiReady`), and the
game's thread does not exist before the second one has returned. EchoCombat then finds the words changed, says "NOT SET" and
leaves them.

- 640 MB, 512 on Quest 2 (EchoCombat's sizes). Pages nobody touches cost no memory.
- 1024 render target layouts in place of 512, as EchoCombat does.
- `Free()` gives the free MB of the game's seven pools; the profiler writes them every two seconds (`P` lines).

On by default; off with `<root>/evr-off-gameheap`.
