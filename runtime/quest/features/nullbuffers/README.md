# nullbuffers: zeros in the slots a draw leaves empty

**Fault.** `CGStateCache::GetDescriptorSet` (libr15 `0x182f2e8`) makes the descriptor set of a draw: 8 dynamic uniform
buffers and 16 fixed samplers. An input without a buffer is skipped (`cbz` at `0x182f6c0`), so that slot of the new set
keeps what its memory held before. A shader that reads the slot sends the GPU to a wild address, or to a buffer that was
another draw's. The kernel log then says `GPU PAGE FAULT: addr = 1FF0000000000 name=readyatdawn.r15` (or that plus a
small offset). Measured on a Quest 3 on 2026-12-22: up to about 1700 in 5 s, in the ordinary lobby and in the Christmas
lobby, at some views and not at others.

**Fix.** The game's Vulkan table entry for `vkAllocateDescriptorSets` (`+0x2b8`) points at a function that calls the
original and, for a set of the draw layout (`0x379b2e8`), first writes a 64 KB buffer of zeros into slots 0 to 7. The
game then writes the inputs it has over that. Cost: one more `vkUpdateDescriptorSets` per *new* set (about 1000 a second
in the Christmas lobby), nothing per draw.

**Freed sets are used again.** Echo frees a set 6 frames after its last use and soon makes another. The driver's free alone
took about 1.5 ms a frame of the game thread in the lobby's slow views (Quest 3, 2026-12-22, about 35 new sets a frame).
`vkFreeDescriptorSets` (`+0x2c0`) now keeps sets of the draw layout, and the allocation hands them out first, with the zeros
written again (`set_store.h`). When the pool is full, the kept sets are really freed and the allocation is tried again.
Echo's own walk through its table of sets in `InvalidateDescriptorSets` stays. The gain has not been measured yet.

**Limits.** Sets made before the start counts as good (600 passes, in the menu) are not filled. Any difference in the
table, the layout or the code leaves the feature off with a line in the log. On by default; off with `<root>/evr-off-nullbuffers`.

**State.** Test on a Quest 3's own Vulkan (`tests/test_nullbuffers.cpp`). In the game on a Quest 3
(2026-12-22): no more `GPU PAGE FAULT` lines. Models went on vanishing, so the faults were not the cause of that
(`features/maps/README.md` has it). About 170,000 new sets a minute in the Christmas lobby.
