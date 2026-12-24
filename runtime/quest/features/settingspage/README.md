# features/settingspage: the page "EVR-Runtime" in the game's settings menu

**On by default; off with `evr-off-settingspage`.** The picks are kept in `evr-settings.json` in the EVR folder. What can be picked, the file and the
page's JSON are in `runtime/src/menu/evr_settings.h`, which knows no platform: the PC can show the same page from it.

| Row | Values | Works | Without |
|---|---|---|---|
| Texture Resolution | Very Low .. Ultra, sizes per headset | 0.7 s after the last press, live | a headset without a size table: no row |
| Refresh Rate | Automatic and what the headset reports | live | no `XR_FB_display_refresh_rate`, or one rate only: no row |
| Flip Hands | Off, Turn Palms Over, Swap Left And Right | live | - |
| Remove Lobby Combat (Requires Restart) | Off, On | from the next start | cdn off: no row |
| Remove Combat Particle Effects (Requires Restart) | Off, On | from the next start | cdn off: no row |

## How
- **Page.** The game reads its settings pages from JSON. For the menu's component (a GAMEPLAY page and AUDIO) one page is appended; the
  game draws it and tells us about presses as for its own. A reset in the menu does not reset these picks.
  The names are asked for as `pages[0]|name`, the game's own form. Asked for as `pages|0|name` they came back empty, so on the headset
  the page never showed up although the log said "page ready" (fixed 2026-12-22; the test's stand-in took the wrong form too). The log
  now says `page added: ...`, or for which settings file it was not.
- **Resolution.** The engine's own `CVR::SetRTSizeOverride` and `CEngine::Resize`, called on the frame thread through the import slot of
  `CEngine::CheckForResize`, while no upload runs. If the game cannot make the size, it goes back and the pick is dropped.
  EchoCombat's own Texture Resolution (`texres`) uses the same slot and turns itself off if someone is in it, so ours goes in once the
  start counts as good and calls EchoCombat's. The engine looks at the override first (`CVR::RefreshRTSize`), so the pick wins. With a pick,
  EchoCombat's eye cap is off (`eyecap.off`); after the first pick that may take a restart. Nothing picked: nothing is touched.
- **Refresh rate.** The only owner is here: whoever asks OpenXR for a rate through a VrApi library (the game, EchoCombat's `hz*` files)
  gets the pick instead. Automatic: they get what they ask for.
- **Hands.** The game's `vrapi_` imports for buttons, poses and vibration. The menu button stays on the game's left hand.
- **Remove lobby Combat.** Only the lobby's Combat section goes, for frames; the terminals still queue for Combat. `cdn.json` "in_use" says so
  at once, for the next start (`features/cdn`, point 6). The pack stays on disk and in use. The start counts as good, so quitting is no
  failed start. Until 0.11.13 this row removed all of EchoCombat; the pick is kept under the same key.

- **Remove Combat particle effects.** Kept as `"combat_effects": false`. EchoCombat's library does not find its switch files for them
  (`features/effects`), also when the player put those there. Bullet marks, sounds and damage stay as the library has them without effects.

Cost: one atomic read per frame, and a compare per controller call. All functions are pinned to their first bytes; one that differs costs
only its own row.

## Flipped hands: the cause
Read in the code, not measured:
- Nothing exchanges left and right. The game takes the hand from the controller's capability bits, and `libevr_vrapi.so` always lists left,
  then right, whatever connected first.
- EchoCombat's `libvrapi.so` turns both hands 180 degrees about the forearm on every headset except Quest 2 (`hollywood`). So a Quest 1 gets
  the Quest 3's turn, and a Quest 2 with Pro controllers gets none: it looks at the headset, never at the controllers.

Fixed for Quest 1 (`monterey`) with that library: "Turn Palms Over" is the default and undoes the turn. That Quest 1 needs no turn is a
**guess**, as is that Pro controllers need one; those players have the option. To check: `adb shell setprop debug.echoquestcombat.handrot 0`
(Quest 1) or `180` (Quest 2 with Pro controllers), then start the game.

## Tests
`runtime/tests/menu/test_evr_settings.cpp` on PC; `tests/test_settingspage.cpp` on arm64 with stand-ins for menu, engine, controllers and
OpenXR; combat off and on in `features/cdn/tests`. In the real game on an emulator the page and hands hooks install; it stops before any
menu, and has no size table or OpenXR. **Not tested on a headset.**

## In the headset
1. Settings: is EVR-Runtime the last page, with five rows? Leave and open the menu again: same values?
2. Texture Resolution High: sharper about a second later, no black eye, no crash? Then Low, then one while in a lobby.
3. Each Refresh Rate, with the headset's own frame counter; keep one, restart, look again.
4. Flip Hands: each value; hands, buttons, sticks, vibration. Without EchoCombat too: our library turns no palms.
5. Remove Lobby Combat on, quit, start: no Combat section, its wall closed, more frames? Can the terminal still find a Combat match, and is
   that match whole? Off, quit, start: the section is back, no download?
