# arena: Echo Arena gets the lobby's CPU and GPU boost (Quest)

EchoCombat's library asks the headset for its highest CPU and GPU level (`XR_EXT_performance_settings`, boost) in Combat maps and the
lobby. In Echo Arena it goes back to "sustained high", and Echo's own request does nothing with that library.

Here the runtime asks for the boost while an Echo Arena level is loaded and no lobby is, and for the CPU again every 15 s, as the library does
in the lobby: the headset ends a CPU boost by itself. A lower level the library asks for meanwhile waits until the arena is left. The
function is the one the library looks up in OpenXR (`features/settingspage` has those hooks). Works with `libevr_vrapi.so` too.
`evr-off-speed` turns it off, with EchoCombat's own boost.

## Drawn as stock Echo draws it

The boost, the picked texture resolution and the picked refresh rate are all that is ours in Echo Arena. `in_arena.h` holds the answer of
the look at the loaded levels, and every hook in the drawing asks it first and then only passes the call on:

| Feature | elsewhere | in Echo Arena |
| --- | --- | --- |
| `fullview` | wider culling view, every piece marked visible, tables of what walls hide | Echo's own `COcclusionCullCS::Update` and cameras |
| `drawset` | shares the set of the draw before | Echo asks for every draw |
| `nullbuffers` | zeros in new sets, freed sets kept | the driver's own allocate and free; an unset slot is Echo's own fault again |
| `effects` | judges EchoCombat's particle effects | takes them all away: stock has none |

A new hook in the drawing needs the same question. Two things still differ from the store's Echo there: EchoCombat's VrApi library stays
loaded, and Echo's own foveation (level 4, dynamic: `kR15QuestFoveationLevel` 0x2b9e2c0, asked for with `vrapi_SetPropertyInt` in a match)
goes nowhere on OpenXR. Without it a full GPU has no relief in the arena; EchoCombat's adaptive resolution runs only in the lobby and its own maps.

The same look at the loaded levels (twice a second) tells `features/effects` to take every particle effect away there.

Tests: `tests/test_arena.cpp`, on a stand-in. **Not seen on a headset yet**: what the boost gains, and how warm the headset gets.
Log: `arena: in: drawn as stock Echo does`, `arena: CPU and GPU boost asked for (0, 0)`; 0 is OpenXR's "done".
