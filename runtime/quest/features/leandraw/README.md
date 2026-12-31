# leandraw: no unused tables for each draw (Quest)

Before each draw, `CGDrawData::Render` (libr15 0x1836d34) clears a table of 10 KB on its stack, in 128 calls, and copies the draw's inputs
into it. It does so up to five times. On Quest nothing reads the table: the function that took it on PC is empty here. What
the function really does is little: the shared part (`CGDrawDataBase::Render`), white blend constants, the draw's own constants, and
`RenderPS`, which sends the draw.

Here only that is done, through the same calls. Replaced in the game's import table, and only when the function's code is the one
this was read from (its hash is checked) and no other hook stands there. `features/fullview` hooks the same function and runs first. Echo
Arena keeps Echo's own. `evr-off-leandraw` turns it off. Log: `leandraw: on`.

By the CPU samples of three recordings this function is 0.3 to 0.5 ms a frame of the game thread in slow views (upper estimate). The gain
has not been measured on a headset yet.

Test: `tests/real_lean.cpp` gives random draws to Echo's own function in a real libr15.so (never in git) and to this one, and compares every
call, every constant and all of the context and draw afterwards.
