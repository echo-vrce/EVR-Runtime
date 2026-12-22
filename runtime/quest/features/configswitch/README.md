# features/configswitch: CHANGE CONFIG

On by default; off with `evr-off-changeconfig`. The feature is the PC's (`runtime/src/menu/config_switch.cpp`: pages, texts, download, checks); this
folder gives it the Quest's parts: `config.json` in the EVR folder, the previous one and the cached list in the app's private folder,
the configs added with the Quest installer (`evr-configs-added.json` beside the game's `config.json`, the form of an `echo/configs`
reply; the game only reads it, and lists them before the ones on Atlas), canvas texts, and a restart through the loader's `EvrRestart`. A `config.json` is never logged. If one of the parts is missing the
page stays stock. The sign-in is kept per server (`session-<hash>.json`), so a switch never shows one server's token to another.

The menu runs its scripts on task threads as well: what those show is kept and handled in the game loop's next pass (it used to be
dropped, and the button said CHANGE LOBBY until the pointer touched it). The button is also known from the moment the game makes it
(`CUICanvasInstance::Initialize`).

Not tried on a headset: the restart (off Android `EvrRestart` answers 1) and how the page looks.
