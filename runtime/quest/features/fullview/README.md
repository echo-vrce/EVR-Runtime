# features/fullview: nothing in view is left out

**On by default; off with `evr-off-fullview`.** Two causes of models that vanish while the player looks at them, and the walls' share
of what Echo draws for nothing.

1. **The culling view was too narrow.** Echo decides what to draw with one symmetric view made from the headset's *suggested* field of view
   (`CVR::CombinedProjection`), but draws each eye with the eye's real view, which reaches further to one side and further down. What lay
   between the two was not drawn. After `CCanvas::UpdateCameras`, the culling view is widened to hold both eyes and its planes are made
   again. It is never made narrower, and nothing but culling uses it. The log says both angles.
2. **An occlusion test that Quest does not have.** `COcclusionCullContext::BoxVisible` always answers "visible" on Quest, yet
   `COcclusionCullCS::Update` hides a piece that leaves the view and starts jobs to show it again. When the job memory or queue is full
   the job is dropped without a word and the piece stays hidden while in view. The update now marks every piece visible. Shadows and
   cascades keep their own updates.

3. **What stands behind a wall is not drawn.** The test Quest lacks, made beforehand: `sight.h` reads a table (`afk/evr_sight.bin` in the
   Christmas pack, from `runtime/tools/quest_packs/sight.py`) that says which of the lobby's 741 Christmas pieces can be seen from which
   2 m cell. After each update, the pieces no nearby cell sees are hidden. A piece stays visible when the eye is in no known cell, when
   the table is missing or damaged, when its place in the game is not the table's, or when less than half of the pieces match (another
   level). Every 900 frames the log gives the averages, and the profiler's S lines give the eye's place and the hidden pieces (`at=`,
   `hidden=`). In the lobby `OcclusionCullingEnabled()` is 0 and Echo hides by the stock lobby's sight data instead, with tasks that write
   the masks later. In the table's level the table now replaces that; in every other level Echo's own update runs as before.

4. **Models that are drawn whole or not at all.** Echo tests an actor's model as one box (`CGScene::CullActorMeshes`) and then draws all of
   its meshes. In the lobby that costs most for combat's hologram of the arena (`2a164eab3ceec39f`, 117 draws; round15 on a Quest 3, same
   spot: 46 FPS with it, 84 to 87 without), the string of lights across the Christmas lobby (`7f0e0bee8f7fbb1d`, 43 meshes) and the 38
   light bulbs at its end. `movers.h` reads a second table (`afk/evr_sight_movers.bin`, `sight.py movers`) with a box and a row of seen
   cells for each of those parts. `CGScene::RenderActorMeshes` leaves a model out, `CGMesh::Render` a mesh, when no view of the last 60 ms
   both holds its box and sees it from its cell. Drawn as before: anything not in the table, a model that stands elsewhere, a place the
   table does not know, a level the wall table (3) does not fit. Every 900 frames the log says how many parts were left out.

5. **Models as large as the lobby, block by block.** About ten Christmas models reach across the whole lobby, so some of them is always in
   view and all of them was always drawn, about 150,000 triangles. `blocks.py` puts the triangles of the solid ones in blocks of at most
   384 that lie together; `blocks.h` reads `afk/evr_sight_blocks.bin` (a box, a surface and a row of seen cells per block). The game
   thread works out once per view which blocks can be seen; `CGDrawData::Render` drops a draw without any, and the engine's own pointer
   to `vkCmdDrawIndexed` (its table at `0x370f360`, +0x3b0, checked against `vkGetDeviceProcAddr`) draws only the stretches in sight, at
   most 12. A block that covers fewer than 10 pixels from the player's place is left out too; that is for the hologram's many small draws,
   which are in the same table with every draw as one block. A draw is known by mesh name, first index and number of indices; anything
   else is drawn as before. The log says every 900 frames how many triangles were left out.

   `CGMesh::Render` draws nothing: it hands its draws (`CGDrawDataSet::RenderCommon`) to a collector, and `CGDrawData::Render` runs later,
   without a word of the mesh. Until 0.11.6 the mesh was only known during the first, so no block was ever left out on a headset (no
   "triangles of large models" line in any log). Now a draw nobody sees is not collected, and the others keep their mesh by address
   until they run. Shadows go through functions of their own and stay whole.

6. **The ordinary lobby** has combat's hologram too. `afk/evr_sight_plain_movers.bin` and `_plain_blocks.bin` in the combat pack hold it
   alone, cast against that lobby's walls. They count while the lobby is not the Christmas one and the hologram stands in its place.

7. **Solid models were drawn twice** (`draw_once.cpp`). Echo on Quest runs with `EnablePrepass` on (1, and 0 for the full one): every solid
   draw first writes its depth in a draw of its own, then the main one draws where the depth is EQUAL. For the hologram that was 96,446
   of its 107,664 triangles a second time. Leaving out the depth draw alone would make it vanish: nothing would be equal. So while its
   draws are made (`CGMesh::Initialize`), their main one gets a copy of Echo's depth state with LESS_OR_EQUAL and depth writing, the
   stencil part as it was, and the set loses the two bits by which `RenderCommon` collects depth draws. The picture is the same: the
   nearest wins, and among equals the last one, as before. Only materials of type 0 and 1; type 10 cuts its holes in the depth draw.
   Nothing runs per frame. The gain has not been measured on a headset.
   The same goes for the other models with very many solid triangles (`kModels`): the holograms of Dyson (`202e31502c508f31`, 90,000),
   Combustion (`c00f28d90b8f1ebd`, 53,000) and Fission (`7c89003d12df93d7`, 51,000), two of each per map, and the Christmas lobby's
   string of lights (`7f0e0bee8f7fbb1d`, 80,412). Our states are kept per state of Echo's, at most four: its pool is small, and adding
   to a full one ends the game.
   Since 0.11.8 every other solid model too (switch `drawonce`; `evr-off-drawonce` goes back to those five). In the Combat maps nearly
   every solid triangle whose material could be read from the level files has a depth draw that only writes depth. Drawn twice as before, because
   their depth draw does more: materials of any type but 0 and 1, a set with a depth shader of its own (players and other things with
   bones; it may cut holes), one that can have an outline (the depth draw marks its stencil), one with a second, instanced depth draw.
   Echo's main pass on Quest (`CGRenderPassMainAndroid::Render`) draws pools 15, 9 and 10 first and all that needs their depth later,
   and nothing reads the depth between the two passes (ambient occlusion would, only with the full prepass).
   What it may cost: a wall no longer hides what is drawn before it, so a pixel can be coloured more than once. Not measured on a headset.
   Every 900 frames the log says how many draws were made each way, when that changed.

Tests: `tests/test_fullview.cpp`. On a Quest 3 (2026-12-22): both views reach 54.0 and 55.0 degrees, so 1 changes nothing there, and
pieces still vanished with 1 and 2 on. That was the pieces' own drawing distance (`features/maps/README.md`). Part 3 did
nothing in the lobby until it also ran while Echo's test is off; that has not run in the game yet.
