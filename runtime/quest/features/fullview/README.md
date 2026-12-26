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
   1 m cell (2 m until 2026-12-25: too coarse, see 8). After each update, the pieces no nearby cell sees are hidden. A piece stays visible when the eye is in no known cell, when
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

7. **The Christmas lobby from combat's rooms.** Those rooms (x 14 to 87) are a level of their own, in the combat pack, so the tables were
   cast without their walls: from inside, 97 % of all directions met no wall, and nearly everything counted as seen. By the
   tables, looking from (36, 2, -20) at the window to the main lobby: 534 of 741 pieces, all of the light string, all 38 bulbs behind
   the spawn, about 340 draws and 1,040,000 triangles, of which 182 pieces, 4 lights, no bulb, about 160 draws and 400,000 triangles
   are in the line of sight (by the new tables: 215 pieces, 4 lights, no bulb, about 170 draws and 450,000 triangles). The Christmas pack has a second set, `evr_sight_combat*.bin`, cast with those walls and with the wall
   between open. `features/cdn` puts it in place of the first when all of the combat pack is in use, not when it is there for the snow
   only (log: `the Christmas lobby as seen with combat's rooms: 4 of 4 tables`).

8. **The Christmas lobby's slow views** (Quest 3, Medium, 100 Hz, 2026-12-25): 50 to 75 FPS with 330 to 370 draws where other views
   have 150 to 170 and hold 100. Ray casting from those places found two kinds of draws for nothing. The Christmas pieces' cells were
   2 m wide, so at (0.4, 1.5, -17.4) 374 pieces counted as seen of which 244 are; the cells are 1 m now. And the lobby's own 86 draws
   were in no table: Echo tests each of its 78 meshes as one box, and most reach across a room. They are in the blocks' table (5) now,
   in the order their triangles have, so no resource changes. 11 of them are things taken out of the lobby, triangles without a surface
   that Echo still drew; their block lies far below the level, in no view.

9. **What pieces hide of each other, and combat's part** (2026-12-25). Until now only walls hid things, and combat's own 869 placed pieces
   were in no table. From the middle of the lobby towards combat about 510 draws were made and about 210 can be seen; most of the
   rest were combat's pieces behind walls, and the hologram's 117 parts, of which 66 show no pixel from there. The tables for use
   with combat are now made by drawing the lobby on a PC from every place (`runtime/tools/quest_packs/see.py`): a piece counts as seen
   where it shows 16 pixels or more (of an eye's 5 million), and the runtime adds the cells within 12 cm of the eye, not 35. A fourth table, `evr_sight_combat_pieces.bin`, holds combat's pieces and is used only while the
   Christmas lobby stands beside them (`features/cdn` offers it only with all of combat's content, as `evr_sight_pieces.bin`). The tables also hold what comes after the placed pieces in the game's lists: 209 loose models
   of the lobby, and combat's 28 models and 77 decals. Such things hide nothing, and are shown whenever they are not in their place.
   Quest 3, 2026-12-26, at the same heavy places: 56 FPS before, 66 with these tables. They are in no pack: the runtime has
   them itself (`features/cdn/cdn_sight.h`) and uses them only with the two packs they were made for. When either pack changes, make them again
   (`see.py`), pack them (`features/cdn/sight/make.py`) and put the new hashes in. Log: `N of M pieces of combat's part cannot be seen and were not drawn`.

Not a cause: solid models are not drawn twice on Quest. 0.11.7 and 0.11.8 had a part that made each draw write its own depth so that the
depth draw before it could go. It never changed a draw: Echo's Quest device makes only `CGRenderPassMainAndroid`, and
`CGRenderPassPrepass`, for which `RenderCommon` still collects depth draws, is made nowhere. `EnablePrepass` being 1 says nothing.

Tests: `tests/test_fullview.cpp`. On a Quest 3 (2026-12-22): both views reach 54.0 and 55.0 degrees, so 1 changes nothing there, and
pieces still vanished with 1 and 2 on. That was the pieces' own drawing distance (`features/maps/README.md`). Part 3 did
nothing in the lobby until it also ran while Echo's test is off; that has not run in the game yet.
