# drawset: less work for each draw (Quest)

Every draw (`CGDrawData::RenderPS`, libr15 0x1837198) binds three descriptor sets. Two belong to the draw and are kept with it. The third holds
the eight inputs of the thread's context (offset 0x38), which many draws share, yet Echo asks for it anew at every one: it makes a
`CGDescriptorSetRef`, whose two small tables take a block of memory each (two allocations, two frees), clears a table of 7 KB, hashes the
inputs, and takes the cache's lock to search it (`CGStateCache::GetDescriptorSet`).

Here the reference carries its offsets inside itself, and the set comes from the inputs the same thread asked for in the last three frames
(1024 of them, found by a hash), if all that Echo's key is made of is equal: `SameKey`. Until 2026-12-25 it knew only the last four of the
same frame: on a headset 35 of 218 draws a frame hit, so most paid for both. The two offsets of a buffer with a dynamic offset are not in the key, they are
worked out for each draw, as Echo does. Otherwise Echo is asked as before, and its offsets are compared with ours: if they ever differ, the
feature turns itself off and says so. So the same sets are bound with the same offsets, and the picture is the same.

A set may be kept because `InvalidateDescriptorSets` (once, in `CGS::EndFrame`) drops only sets not drawn with for six frames. `RenderPS`
writes the frame's number into each set it binds (+0x28); a set known from an earlier frame counts only while that number says so. The count of its users goes up and down as in Echo's code.

The three calls are hooked in the game's import table and changed only where `RenderPS` makes them (by return address). `evr-off-drawset`
turns it off. Log: `drawset: N draws a frame, M of them with a set known here`, after 900 frames and then every 9000.

Found in a recording of 2026-12-23: shooting cost 7.1 ms a frame for sending draws against 2.6 ms before it. What this saves of that has not
been measured on a headset yet.

Tests: `tests/test_drawset.cpp` on stand-ins. `tests/real_render.cpp` runs Echo's own `RenderPS` from a libr15.so in a folder of yours (the
library is never in git) over a Vulkan that only writes down what it is told: 100,000 draws in 200 frames, all binds, offsets and freed sets
the same with and without this. On the emulator (translated ARM, a Vulkan that does nothing) a draw went from 1036 to 203 ns.
