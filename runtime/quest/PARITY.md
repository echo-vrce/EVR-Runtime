# Quest against PC, 2026-12-21

"Emulator" = our hooks went into the real patched game, or the tests ran on arm64 Android. Nothing below of the new work has been
seen on a headset. The switches are empty files in the EVR folder (`README.md`).

| PC feature | Quest | Switch | Checked |
|---|---|---|---|
| Loader, updates, going back a version | same, files in the EVR folder before the APK; one version number with PC in every release | on | PC tests, emulator: offer, download, damage, no network, restart, two kinds of broken version |
| UPDATES card and panel | same texts and buttons, download progress | on | tests |
| - card hidden without an update, panel opens by itself, news picture | same | on | tests; the picture is served in the emulator |
| Sign-in | with a code from the website, kept on the headset; or a password in `config.json` | on | real Atlas on the PC, emulator |
| Playing without a Meta account | own platform library: id, name, microphone | on | tests |
| Party | same, up to 10 | on, no switch | tests, emulator |
| Short network drops | the loss of the login or matchmaker connection is kept from the game for up to 60 s; party requests follow the new login connection (`login/held_loss.h`, `party/login_line.h`) | on, no switch | tests; on PC in the real game; on a headset: open |
| Crash when a party member leaves | from the moment of Leave the game is told it leads itself (`party/party_rules.h` HostForGame) | the same | tests; on a headset: open |
| The leader's match is full | asked for once, then the member waits for the leader's next lobby (`party/full_lobby.h`) | on, no switch | tests, the real game code on the emulator; a real party open |
| Stuck on "Logging in" | a lost login or profile request is sent again; after 4 tries or 90 s the failure page with RETRY (`login/login_watch.h`) | Quest only, on, no switch; PC has a limit for Meta's replies (`login/meta_replies.h`) | tests; on a headset: open |
| SEND LOGS | same | on, no switch | tests |
| Voices at lost packets and low FPS | same code (`runtime/src/voice`); Quest also sends the whole microphone after a slow frame (`ovrplatform`) | on, no switch | PC: with players; Quest: tests, headset open |
| Tablet: VOLUME on a player's page, which opens QUIETER, the level and LOUDER | same code (`runtime/src/tablet`); in Echo Arena too; levels in `evr-voice-volume.txt`, no names | on, no switch; off without the voice fix | PC: seen in VR; Quest: tests with a stand-in, headset open |
| Tablet: ADD FRIEND | stock on Quest; on PC the script's question for the headset is answered with yes (`party/tablet_friend.h`) | on, no switch | PC: seen in VR |
| Tablet: MOD tab, moderators only: lobby list, INFO, kick, server mute, suspend with a replay of the last 2 minutes, change name | same code (`runtime/src/tablet/moderator*`); needs the route on the website's server | on, no switch; hidden for everyone else | PC: seen in VR with invented players; real lobby and headset open |
| Friends list | names and online state | on | tests, stand-in |
| - panel in the menu: pictures, profile page, remove friend, invite | same | on; `evr-off-friendspanel` | tests on the emulator |
| Create game, join by code | same, code and expiry on the page; join through the menu's PLAY. No copy to a clipboard: nowhere to paste it in the headset | on; `evr-off-invite` | tests on the emulator, stand-in server |
| Regions and guild in the wizard | same; a guild change shows when the page loads again | on | tests |
| Wording | texts that go through the menu's text setter | on | headset (before) |
| - texts inside scripts | same | on; `evr-off-scriptpatches` | tests on the store APK's scripts |
| Early quit | level and lockout end | on | tests |
| - tablet notice, FIND MATCH bar, EARLY QUIT page and card | same | on; `evr-off-scriptpatches` | tests on the store APK's scripts |
| CHANGE CONFIG page | same, with `config.json` in the EVR folder | on; `evr-off-changeconfig` | tests on the emulator; the restart not |
| Matchmaker queue, times on the FIND MATCH bar | same; the gate itself is open on Quest | on; `evr-off-queue` | tests with stand-ins |
| Cosmetic items, rarity, colours | same | on | headset (before) |
| - card text colour | same | on; `evr-off-scriptpatches` | read in the script; not seen in the game |
| CDN: posters, cosmetics | same pictures in the Quest's formats | on; `evr-off-cdn` | emulator, `verify.py` |
| CDN: content packs, scripts outside the APK | same rules; merged without AddPackage | on; `evr-off-cdn` | emulator, `verify.py` |
| EchoCombat | same numbers, names, station layout and announcer as PC 2.0.10; MEDIGUN off as on PC | on; `evr-off-combat` | starts in the real game on an emulator; no match played |
| Christmas lobby | same question to the server | on; `evr-off-maps` | tests |
| Frame profiler | Quest only: names the cause of every slow frame, files in `EVR/profiler` | `evr-on-profiler` | its test program on the headset (no game): 8 us a frame, 0.07 % of a refresh, own thread 0.35 % of a core; the game with it: not tested |
| Kept shader pipelines | Quest only: writes the cache file Echo reads at each start | on; `evr-off-pipelines` | file format tests; in the game: not tested |
| Sharper menu picture | Quest only: asks the headset's compositor to sharpen, menu only | on; `evr-off-sharpmenu` | tests; in the game: not tested |
| Slow frames | Quest only: a slow frame does not wait for the display on top (`features/framewait`), no unused tables for each draw (`features/leandraw`); Echo Arena as Echo does | on; `evr-off-framewait`, `evr-off-leandraw` | on a Quest 3 the lobby went from about 62 to 75 FPS (different walks) |
| Settings pages EVR-Runtime | page 1/2 Quest only: resolution, refresh rate, flip hands, remove lobby combat, combat's particles on or off; page 2/2: Disable CDN Maps, on PC the only option (`menu/settings_page_pc.cpp`, from the next lobby on, no restart); one logic for both (`menu/evr_settings.h`) | on; `evr-off-settingspage` | tests; hooks install in the real game on an emulator; on a headset: not tested |
| QUIT in the menus | Quest only: Echo asked for a headset window that is gone; now it closes the game, in a match after "are you sure" | on; `evr-off-quit` | tests with stand-ins; on a headset: not tested |
| Particle effects without their actor | removed instead of playing on at 0,0,0 (`features/effects`, one rule with PC) | on; `evr-off-effects` | tests with stand-ins; hooks in on the emulator; on a headset: open |
| A gun vents when its button is pressed | the gun's own copy of the event names it again (`features/gunvent`, one rule with PC) | on | tests with a stand-in; on a headset: open |
| Echo Arena | Quest only: the lobby's CPU and GPU boost, and no particle effect (the Quest game makes none itself; all are EchoCombat's) (`features/arena`, `features/effects`) | on; `evr-off-speed`, `evr-off-effects` | tests with stand-ins; on a headset: open |
| FRIENDS button in the menus | taken away, as on PC | on; `evr-off-scriptpatches` | tests on the store APK's scripts |
| Hand tracking and OpenXR | through `libvrapi.so` | on | stage on the emulator |

## First headset round, in this order
1. Does the game appear in the headset's app list? (The original's manifest says `category.INFO`; if not, change it to `LAUNCHER`.)
   Empty EVR folder: does it start, are both hands and the picture right, does the menu come up?
2. Sign in with the code; restart; still signed in? Friends and party with a PC player.
3. UPDATES: no card without an update; with one, the panel opens by itself, UPDATE NOW counts up, RESTART NOW opens the game
   again with the new number; then a version that is broken on purpose: does it go back by itself?
4. `evr-on-invite`: create a game, join by code.
5. `evr-on-cdn`: download, restart, posters, cosmetics.
6. `evr-on-friendspanel` (with `evr-on-cdn`), `evr-on-changeconfig`, `evr-on-scriptpatches`, `evr-on-queue`.
7. `evr-on-combat`, then `evr-on-maps`, then both. Watch for a GPU hang in the Christmas lobby: PC had one. Steps: `features/maps/README.md`.
8. `evr-on-profiler` alone: menu, a lobby, a second lobby, shoot, stay 30 s, quit. Pull `EVR/profiler`, run
   `python runtime/tools/quest_profile.py <folder>`. Then add `evr-on-pipelines`, start twice and compare the first lobby of the second
   start. Then `evr-on-sharpmenu`: is the menu's text better?
9. `evr-on-settingspage`: the steps in `features/settingspage/README.md`.
Switches go in one at a time. A feature that passes becomes default-on in `game/switches.h`.

`features/station`: 13 of its 28 tests fail on a real Quest 3 (its stage B does not arm there; they pass on the emulator). Off by default; find out why before
any headset round with `evr-on-station`.
