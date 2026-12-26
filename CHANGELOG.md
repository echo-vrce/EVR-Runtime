# Changelog

Every release of EVR-Runtime, newest first. "Beta" is the DevTest channel, "stable" is Main. The current stable release is
1.0.1: everything above it is new for stable players.

## 1.0.6 beta (2026-12-26)

**Party (PC and Quest)**
- The host can queue again once everyone is back from a match. A terminal kept saying "Party Member In Match", which was
  most likely with three or more in the party.
- After a host transfer the old host follows the new one into matches. They no longer hold on to old party data, and the
  new host shares theirs at once. The new host needs 1.0.6 for that.
- Both were tested with a simulated party of four, not yet with real players.

**Quest**
- The early-quit lockout shows its timer and looks as on PC.
- Smoother Christmas lobby with Combat on: pieces that cannot be seen are no longer drawn, Combat's own included, and the
  game spends less time on graphics memory. A walk through the whole lobby on a Quest 3: 70 FPS on average, 48 in the
  heaviest tenth.

**PC**
- Outside the main menu the game no longer stands still for 10 to 25 ms twice a second.

**Releases**
- The Quest kit's address, size and hash are in the signed manifest, so an installer can check what it downloads.

## 1.0.5 beta (2026-12-25)

- Without room for a download the lobby terminal says how much storage to free, and matchmaking stays open (PC and Quest).
- The download starts by itself once there is room.

## 1.0.4 beta (2026-12-25)

- PC: a third snowball shader of the Christmas lobby is corrected; breaking a snowball could hang AMD cards. Not yet
  confirmed on a Radeon.
- PC: a plugin that crashes is switched off and Echo plays on, also when another app put it there.
- PC: CHANGE CONFIG no longer reads a menu the game has just freed.
- /beta reaches players who log in with a link code (PC and Quest).

## 1.0.3 beta (2026-12-25)

- SIGN IN button on the login-failed page when the account is not linked. RETRY works: QUIT used to lie on top of it (PC
  and Quest).
- A player without a config.json gets a default one. An existing file is never touched (PC and Quest).
- PC: a login never waits forever for Meta's Oculus platform.
- Quest: Echo Arena is drawn as stock Echo draws it, with Echo's own foveation there only.
- Quest: a faster Christmas lobby.
- Quest: a headset's second account gets the runtime. This needs the new app from the installer.
- Quest: Echo asks for the microphone and storage permissions before it starts.

## 1.0.2 beta (2026-12-24)

- Particle effects no longer play on at the middle of the map (PC and Quest).
- Quest: Echo Arena gets the CPU and GPU boost of the lobby, and none of Combat's particle effects.
- Quest: "Remove Combat Particle Effects" in the settings.

## 1.0.1 stable (2026-12-24)

- PC: players whom Meta's platform does not sign in are heard again.

## 1.0.0 stable (2026-12-24)

- A drive that does not answer no longer freezes the game (PC and Quest).
- The main menu shows the build number, beta or release.
- The project has a licence: Apache 2.0 with a credit condition.

## 0.11 betas (2026-12-22 to 2026-12-24)

- **0.11.16:** update messages show the poster of the new version.
- **0.11.15:** game servers update by themselves. Quest: QUIT closes the game, and Remove Lobby Combat takes out the lobby's
  Combat section only.
- **0.11.14:** friends, recents, parties and saved configs work without a password in the config. The friends page says why
  there is no list.
- **0.11.13:** party members' stats, Combat and lobby work, and the party tab says where each member is.
- **0.11.12:** Quest: ready for new cosmetics (Delta-13, Jack and their boosters, once a pack has them).
- **0.11.11:** safer content downloads. Quest: quitting early in the Christmas lobby no longer turns it off.
- **0.11.10:** CREATE GAME makes the match you choose; AI TEAMMATES makes a private Arena without bots.
- **0.11.9:** the new friends menu with stats, party requests and recent players. Popups wait for the lobby.
- **0.11.8 and 0.11.7:** Quest: less drawing for solid models and the Combat table (gain not measured). The queue pop-up shows
  on every search, and a second download address is asked when the first does not answer.
- **0.11.6:** party members see each other in the staging area and what they queue for.
- **0.11.5:** PC: closing the update panel with -spectatorstream no longer crashes the game.
- **0.11.4:** Quest: removing Combat keeps the menus and the Christmas lobby's snow.
- **0.11.3:** PC: no more crashes when several game threads use the menus at once; a second attempt at the AMD hang.
- **0.11.2:** Quest: a restart no longer leaves a black window without tracking. The update channel is remembered.
- **0.11.1:** Quest: Combat, content downloads, the Christmas lobby and the FPS fixes are on by default. Terminals are locked
  while content downloads. The tablet can invite players who are no friends.
- **0.11.0:** PC and Quest come in one release.

## 0.10 (2026-11-18 to 2026-12-22)

- **0.10.10 to 0.10.13:** PC: work on the Christmas lobby hanging AMD cards. After such a hang the stock lobby loads.
- **0.10.9:** lobby terminals show the download's progress. Updates have their own art.
- **0.10.8:** Quest: nine features on by default, and crashes are logged.
- **0.10.7:** also released as stable: the first release on the stable channel.
- **0.10.6:** an install zip for PC.
- **0.10.5:** the first Quest runtime.
- **0.10.4:** CREATE GAME lists the live server regions and your guilds. Parties are always on.
- **0.10.3:** nEVR's sign-in is found.
- **0.10.2:** PC: runs on top of nEVR, a 2 FPS problem fixed, cosmetics from the content server, links for Public Watch and
  EchoCombat.
- **0.10.1:** parties in beta builds.
- **0.10.0:** the first beta above the development installs.

## 0.1.0 beta (2026-11-18)

- Release channels: Main is stable, DevTest is beta. Every build is signed.
