# features/scripts: the game's scripts from outside the APK

Always on. The engine loads a script (`lib<16 hex>.so`) with `dlopen`; that one import slot of `libr15.so` is swapped. The loader is
asked first (`EvrFind`): installed version, then the CDN packs in use, each file checked against its sha256 and copied to the app's
private folder under its own name. Nobody has it: the APK's, as before. Test: `runtime/quest/tests/kit_test.cpp` (device or emulator).

## Edits inside scripts (`script_patches`, needs `evr-on-scriptpatches`)
Right after a script is opened, before the game runs any of it, single code words are replaced: the early-quit nodes (rules in
`runtime/src/earlyquit/lockout_rules.h`), the FRIENDS buttons (gone from the main menu and the match menu: they opened a Meta
window that does nothing), the "are you sure" before QUIT in a match (`features/quit`) and the two texts that skip the text setter (`runtime/src/menu/wording.h`, both in
`lib30b4ca0fb0a1ee02.so`; "Arena Ties" becomes "Early Quit", there is no room for the plural). Each node is checked with a hash over
its whole function; a script that differs stays as it is. The two that change while the game runs (tablet notice, EARLY QUIT page)
hold the library open while they write. Test: `tests/test_script_patches.cpp`, on the store APK's own scripts.
