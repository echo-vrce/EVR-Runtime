# fencepool: no two uploads get the same fence (Quest)

**What happened.** Echo stood still for 10 to 60 s while a lobby loaded, and players closed it: three of three starts on a Quest 2
(1.0.13), one of about four on a Quest 3 (1.0.12). `evr-freeze.txt` of the Quest 3: the game's thread waits for a job, and the job, a
texture upload (`OVRA Update #0`), sleeps in the graphics driver's `vkWaitForFences`, in the branch for a fence that was never handed to the GPU.
Echo gives up after 300 ms and goes on with the next upload, which waits again.

**Why.** Echo keeps its 128 free fences in a stack without a lock (libr15: the count at 0x379b1ac, the places from 0x379c4d8). Giving one back
raises the count, then writes the place; taking one lowers the count, then reads the place. A thread that takes one between those two steps
reads what lay there before: a fence that somebody else is using. One of the two resets it while the other waits. Uploads hold one lock,
temporary command buffers another, and some users none. The double fence goes back into the stack, so it does not end by itself.

**The change.** Thirteen instructions, the seven that read a place and the six that write one, become a jump to a few of ours. A take
swaps the place with 0 and waits while it is 0; a put waits until the place is 0. So each place is handed over exactly once. Nothing else
changes. The takes are changed first, so that stopping half way leaves the game as it was. Off when the game's code differs or the
stack is no longer empty, and with `evr-off-fencepool`. In Echo Arena too: it is a bug of loading, not of the picture.

**Test.** `tests/real_fences.cpp` lets threads take and give back fences with the functions of a real libr15.so (never in git). Quest 3,
4 s each: as it is, 17 to 19 million takes of a fence in use and 35 to 81 of 128 fences lost or double; changed, none, with 1 to 8 threads, at the same speed.

**Not known.** Why it shows since 1.0.12 only. The bug is as old as the game; framewait and leandraw make the lobby's frames shorter, which may be enough.

After a wait of 300 ms Echo counts the upload as done even if it is not. That is left as it is.
