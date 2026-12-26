# vkheap: the graphics driver's memory without a lock (Quest)

Echo gives Vulkan its own memory functions (`VkAllocationCallbacks`: libr15 0x18dc8c0, 0x18dc91c, 0x18dc978), so every small block the
driver wants comes from Echo's "System" heap: a spin lock, a mutex, a search in the heap's lists. The driver asks for such blocks while it
writes down draws. In a recording of 2026-12-25 (Christmas lobby, Quest 3) the heap cost the game thread 1.2 to 1.5 ms a frame in the
slow places and 0.7 ms in the smooth ones, nearly all of it for the driver, in `CGDrawData::RenderPS` and `CGS::EndFrame`.

Here blocks up to 16 KB come from `pool.h`: 96 MB of address space (only what is used takes memory), blocks of 18 sizes, a list of free
blocks for each thread, a common store they trade with in batches. Larger blocks, and all when the room is used up, still come from Echo.
A block is known by its address, so what Echo gave out before goes back to Echo. In Echo Arena new blocks are Echo's (`in_arena.h`).

On by default; `evr-off-vkheap` turns it off. Log: `vkheap: on`. Tests: `tests/test_vkheap.cpp`.
Quest 3, 2026-12-26, one walk without this and without drawset's longer memory: 0.4 to 0.9 ms more CPU a frame than the four walks
before it, at the same draws and clock; the game's heap took 2.4 % of the samples instead of 1.2 %.
