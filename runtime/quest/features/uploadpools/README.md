# uploadpools: two uploads at once do not spoil each other's commands (Quest)

**What happened.** One to three seconds after a lobby appeared, the graphics chip stopped with `CP opcode error` (Quest 3, 2027-01-01, two
starts out of four; `adb logcat -b all`, tag `kgsl-3d0`): Echo had handed it commands that were garbage. Everything then waits for frames
that never come, the headset's own menu too, so it looks as if the whole headset had crashed.

**Why.** `CGUploader` has 32 slots for uploads, each with a command buffer, all out of one command pool (`Initialize`, libr15 0x18e03f8). A
thread takes a slot under a lock, lets the lock go, and then writes its commands (`SGUploadBufferContext::End`, `SGUploadImageContext::End`).
Vulkan does not allow two threads to write into command buffers of one pool: they share the pool's memory. In both freezes one thread was
uploading a picture and the other a buffer.

**The change.** After `Initialize` each slot gets a pool and a command buffer of its own. Before `Shutdown` Echo's own are put back, since it
frees them from its pool. If a pool cannot be made, all stays as it was. `evr-off-uploadpools` turns it off. In Echo Arena too: it is a bug of
loading, not of the picture. Log: `uploadpools: on`.

**The second bug.** A thread that finds no free slot (or not enough of the 76 MB for uploads) asks again and again and keeps the lock. The
oldest slot may belong to a thread that is still writing, and that one needs the lock to hand its upload in: both wait for ever. Four more
loops wait for all uploads to end in the same way (`DeferredFree`, `DeferredDestroy`, `Flush`, `FlushGPU`). Now each round lets the lock go for
a moment (`sched_yield`). Whether this one froze a player's lobby is not known; the test below hits it within seconds.

**Test.** `tests/real_uploads.cpp` uploads from several threads with the functions of a real libr15.so (never in git) and a stand-in for
Vulkan that notices two threads in one pool.
