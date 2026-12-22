# features/combat: EchoCombat

**On by default; off with `evr-off-combat`** (needs cdn, which brings the pack).

The game side of EchoCombat on Quest is `afk_ec`, inside the pack's `libvrapi.so`. This folder sits between it and the network:
VeilNet goes over the game's own connection when the server speaks it there, raw packets count only from the server being played
on, and a server without EchoCombat gets the stock lists. The rules are in `link_rules.h` (no game, no sockets), the hooks in
`combat_quest.cpp`, the pack's on/off question in `content_switch.h`.

**Compared with PC (EchoCombat 2.0.10):** the weapon and gear numbers PC and Quest share are equal, the names too (CIRCUIT
BREAKER). `runtime/tools/quest_packs` adds what the working Quest APK lacked or had only for itself:
- `libvrapi.so` knows the kit's `libr15.so`; its 55 switches come as `files/afk` side files of the pack (it read them from its APK)
- the equipment station has PC's layout, and CIRCUIT BREAKER has PC's announcer line
- the stage library loads it `RTLD_GLOBAL`: the scripts find its page with `dlsym(RTLD_DEFAULT)`
- its file opens are swapped before the game starts VrApi (`EvrRuntimeVrapiReady`), or the switches would be missed

MEDIGUN is off on PC and not in the pack. Kept on purpose: volumes set by the port to sound like PC (POINT 4 dB lower, it clipped),
and the Quest's own effects. A few PC-only resources are not identified (one material-like set, MEDIGUN's beam).

Tests: `tests/run_host.sh` (rules, any PC), `tests/run_arm64.sh` (hooks, arm64). Measured on an emulator 2026-12-21 with the real
game, kit and pack: every part of `afk_ec` that checks the game's version starts, none refuses. The emulator has no VR, so the game
ends there. **Not tested on a headset**: any match, the station, the sounds.
