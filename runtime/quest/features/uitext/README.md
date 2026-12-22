# features/uitext: text into the game's menus

`evr::PostUiText` on Quest (PC: `runtime/src/core/ui_text_pc.cpp`). Any thread may post; the text is written on the game loop with the
functions the game's own SetText script node uses. The canvas is looked up for every write, never kept. A page that is not loaded yet
is tried twice a second for ten minutes. Hooks nothing; off when one of its three pins differs.
Used by `features/invite` for the created code. Tests: `tests/test_uitext.cpp`. Not seen on a headset yet.
