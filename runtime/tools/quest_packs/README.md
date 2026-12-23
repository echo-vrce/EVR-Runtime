# Quest packs for the CDN

Makes `content-combat.zip`, `content-xmas.zip`, `posters.zip`, `posters-xmas.zip` and `cosmetics.zip` for Quest. Everything they read and write
is made from the game's files: it never goes to git, GitHub or a release.

    python -I prepare.py        --work <empty folder> --base _data.zip --addon <add-on zip> --orig <store apk> --working <combat apk>   # 5 GB
    python -I combat_libs.py    --work <work> --working <combat apk> --sources <echoquest-combat> --ndk <NDK r27c>
    python -I combat_sound.py   --work <work> --line <EchoCombat's assets/vo/point.wav>
    python -I build_content.py  --work <work> --out <out> --slim <slim.cpp, built with -O2>
    python -I sight.py ...           # its own text says how: puts afk/evr_sight.bin, _movers.bin and _blocks.bin into content-xmas.zip (minutes of ray casting)
                                     # and again with --combat <content-combat.zip>: afk/evr_sight_combat*.bin
    python -I build_textures.py --work <work> --pc <PC packs> --cosmetics cosmetics.zip --astcenc astcenc.exe --frost <the Christmas overlay, a picture> --out <out>
    python -I verify.py         --work <work> --packs <out>          # must end with everything holding
    python -I manifest_entries.py <out> [<CDN folder>]               # entries for cdn-manifest/manifest.json

`slim.py` with `slim.cpp` takes triangles nobody can see out of the packs' own models: a vertex goes only where place (0.3 mm on small
models, 0.7 mm on large ones, 1.2 mm on the lights overhead, more for far levels of detail), shading, picture, light and colour stay the
same. An audit then measures each draw anew with random points; a draw that fails keeps all its triangles. Only index lists get shorter,
and `verify.py` checks that nothing else changed. Test: `runtime/tools/test_quest_slim.py`. Most models are already near their smallest:
Christmas 630,000 -> 564,000 triangles, combat 1,473,000 -> 1,379,000.

`blocks.py` cuts the lobby-wide models into blocks (same triangles in another order). Test: `runtime/tools/test_quest_blocks.py`.

`compare_merged.py` compares the runtime's own merge, pulled from a device, with `verify.py`'s. The same input gives the same zips.

The Christmas lobby is not the add-on's as it is: `xmas_fix.py` (with `xmas_hub_tris.txt`) corrects it and `xmas_check.py` checks it, see
`runtime/quest/features/maps/README.md`. `python -I xmas_check.py --work <work>` shows the faults in the add-on's own data.
