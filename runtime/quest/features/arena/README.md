# arena: Echo Arena gets the lobby's CPU and GPU boost (Quest)

EchoCombat's library asks the headset for its highest CPU and GPU level (`XR_EXT_performance_settings`, boost) in Combat maps and the
lobby. In Echo Arena it goes back to "sustained high", and Echo's own request does nothing with that library.

Here the runtime asks for the boost while an Echo Arena level is loaded and no lobby is, and for the CPU again every 15 s, as the library does
in the lobby: the headset ends a CPU boost by itself. A lower level the library asks for meanwhile waits until the arena is left. The
function is the one the library looks up in OpenXR (`features/settingspage` has those hooks). Works with `libevr_vrapi.so` too.
`evr-off-speed` turns it off, with EchoCombat's own boost.

The same look at the loaded levels (twice a second) tells `features/effects` to take every particle effect away there.

Tests: `tests/test_arena.cpp`, on a stand-in. **Not seen on a headset yet**: what the boost gains, and how warm the headset gets.
Log: `arena: CPU and GPU boost asked for (0, 0)`; 0 is OpenXR's "done".
