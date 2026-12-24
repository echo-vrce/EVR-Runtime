# features/quit: the menu's QUIT closes the game

Every QUIT in the menus sends the global event `MenuQuit`. On PC that ends the game. The Quest build answers it with one call,
`CVR::ShowSystemUI()`: VrApi's old "quit?" window. Today's headsets do not have it, and our `libvrapi.so` answers "done"
without doing anything, so the button did nothing.

That function has no other caller. It is hooked and closes the activity (`ANativeActivity_finish`), which is what happens when
Android closes Echo: the main loop ends, settings are saved, the process ends. If it is still there after 10 seconds, the
process is ended. In a match QUIT asks "are you sure" first (`features/scripts`): the headset's window used to do that.

On by default, off with `evr-off-quit`. Test: `tests/test_quit.cpp` (stand-ins); the real close needs a headset.
