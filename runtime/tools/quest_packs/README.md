# Quest packs for the CDN

Makes `content-combat.zip`, `content-xmas.zip`, `posters.zip`, `posters-xmas.zip` and `cosmetics.zip` for Quest. Everything they read and write
is made from the game's files: it never goes to git, GitHub or a release.

    python -I prepare.py        --work <empty folder> --base _data.zip --addon <add-on zip> --orig <store apk> --working <combat apk>   # 5 GB
    python -I combat_libs.py    --work <work> --working <combat apk> --sources <echoquest-combat> --ndk <NDK r27c>
    python -I combat_sound.py   --work <work> --line runtime/combatpack/circuit_breaker.wav
    python -I build_content.py  --work <work> --out <out> --slim <slim.cpp, built with -O2>
    python -I sight.py ...           # its own text says how: puts afk/evr_sight.bin, _movers.bin and _blocks.bin into content-xmas.zip (minutes of ray casting)
    python see.py ...                # the tables for use with combat, afk/evr_sight_combat*.bin, by drawing the lobby on a graphics card;
                                     # its own text says how. Pieces hide each other in these, and combat's own pieces are in them
    python -I build_chassis.py  --pc <PC cosmetics.zip, unpacked> --base <work>/base/_data/5932408047/rad15/android
                                --astcenc astcenc.exe --decimate <decimate.cpp, built with -O2> --tmp <folder> --out <models>   # minutes
    python -I build_textures.py --work <work> --pc <PC packs> --cosmetics cosmetics.zip --astcenc astcenc.exe --frost <the Christmas overlay, a picture> --models <models> --out <out>
    python -I verify.py         --work <work> --packs <out>          # must end with everything holding; --only cosmetics.zip: that one alone
    python -I manifest_entries.py <out> [<CDN folder>]               # entries for cdn-manifest/manifest.json

`slim.py` with `slim.cpp` takes triangles nobody can see out of the packs' own models: a vertex goes only where place (0.3 mm on small
models, 0.7 mm on large ones, 1.2 mm on the lights overhead, more for far levels of detail), shading, picture, light and colour stay the
same. An audit then measures each draw anew with random points; a draw that fails keeps all its triangles. Only index lists get shorter,
and `verify.py` checks that nothing else changed. Test: `runtime/tools/test_quest_slim.py`. Most models are already near their smallest:
Christmas 630,000 -> 564,000 triangles, combat 1,473,000 -> 1,379,000.

New picture items (tags, decals ...) are listed in a file like `runtime/tools/cosmetics/eml_tags.json`. `runtime/tools/add_cosmetics.py` puts them in the
PC's `cosmetics.zip`; `build_textures.py` then takes them over into the Quest's. Who owns them is Atlas's: its cosmetics catalogue.

`build_chassis.py` with `decimate.cpp` makes the Quest's versions of the PC's added models, under the PC's names. Triangles:

| | PC | Quest, near to far | the Quest's own |
|---|---|---|---|
| Delta-13 | 64,325 | 18,000 / 11,000 / 7,500 / 5,500 / 4,000 | about 4,200 / 3,000 / 1,600 / 800 / 270 |
| Jack | 76,249 | the same | the same |
| first person, arms and torso | 59,856 and 66,540 | 17,000 + 5,000 | about 7,800 + 2,400 |
| boosters, Delta-13 and Jack | 1,036 and 3,510 | 800 .. 90 and 1,500 .. 130 | 270 .. 2,000 |

A PC body is hundreds of loose plates, cables and bolts (Series-11: 527 pieces; the Quest's own: 37). Below about 15,000 triangles its
cables and wrists tear, and 26,000 look the same as 18,000. The forearms, the head and what glows count more than the rest. Tried and
given up: 12,000 everywhere (torn hands), and one skin around everything (smeared arms, and cuts across smooth plates).

The game shows a body's picture from its **second** size on: of a 2048 picture one sees 1024, which blurs badges and text. So the
body has a 4096 one (5.6 MB). The pieces of the picture are the PC's own, whose cuts lie in creases; with cuts across smooth plates
the headset showed thin dark lines along them.

The texture places after the first differ between the game's models (picture again, front view, player's decal), so `places()` reads
them from the model it replaces: decal places within 0..1 paint the decal over everything. Look at every level next to the PC model,
with the cooked picture from its second size on, before a release, then in the headset: `verify.py` cannot see a torn hand. Test: `runtime/tools/test_quest_decimate.py`. A runtime from before these items ignores the models;
the item names in the pack need no such runtime.

**A live player's suit is not the model's picture.** The game draws the mesh flat into a new picture for every player (tint, decal,
number), by the texture places the material's `baseuvset` names: 2048 on PC, 1024 without smaller sizes on a Quest. What no triangle
covers stays blank, so the Quest's bodies have a set of places 1.5 pixels wider at every edge. The decal and number go where their own
sets lie within 0..1: a copy of the suit's places there paints them over the whole suit. A plain picture of the model shows none of it.
An emote is painted on the glass by its second set, which must be that of the game's own visor. `runtime/tools/fix_pc_chassis.py`
puts a PC pack right that has either wrong.

`blocks.py` cuts the lobby-wide models into blocks (same triangles in another order). Test: `runtime/tools/test_quest_blocks.py`.

`compare_merged.py` compares the runtime's own merge, pulled from a device, with `verify.py`'s. The same input gives the same zips.

The Christmas lobby is not the add-on's as it is: `xmas_fix.py` (with `xmas_hub_tris.txt`) corrects it and `xmas_check.py` checks it, see
`runtime/quest/features/maps/README.md`. `python -I xmas_check.py --work <work>` shows the faults in the add-on's own data.
Its "make it snow" storm is made thicker and kept inside its room by `xmas_storm.py`, which the PC map uses too.
