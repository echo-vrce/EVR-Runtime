# Changelog

Every release of EVR-Runtime, newest first. "Beta" is the DevTest channel, "stable" is Main. The current stable release is
1.1.0. A beta raises the last number; when the betas go to Main, the second one goes up.

## 1.1.0 stable (2027-01-02)

Everything of the betas 1.0.8 to 1.0.14, in short. What stable players get that 1.0.7 did not have:

**New**
- PC and Quest: how loud each player is, on the tablet: LOBBY or PARTY, press a player, then VOLUME. Only for you, and remembered.
- PC and Quest: SEND LOGS in the main menu. Private values such as tokens and addresses are taken out first.
- PC and Quest: SIGN IN opens the website with your code already filled in.
- PC and Quest: a lobby terminal in the Combat section, between the two equipment stations.
- PC: ADD FRIEND on the tablet, as on Quest.
- PC and Quest: a MOD tab on the tablet, for moderators only. SUSPEND saves the last 2 minutes as a replay, with the voice of the
  suspended player only.

**Fixes (PC and Quest)**
- Voices cut out less when packets get lost or the FPS is low.
- After a network drop of up to 60 seconds the game goes on, and parties work again without a restart.
- Party members no longer ask for the leader's full match again and again.
- The crash when a party member leaves, and crashes by empty or wrong values from the server.
- Friends' stats show on the tablet again. The log keeps 3 days and 10 MB at most.

**Fixes (PC)**
- The crash in the lobby when the party changes, from the second lobby visit on.

**Fixes (Quest)**
- Freezes while a lobby loads and in Combat's part of the lobby, and the crash on leaving a lobby.
- "Logging in" no longer lasts for ever, and the friends list shows for players with about 30 or more friends.
- More FPS in the lobby.

## 1.0.14 beta (2027-01-01)

**New (PC and Quest)**
- MOD tab: SUSPEND saves the last 2 minutes as a replay and puts its link into the moderator notes: where everyone and the disc were,
  and the voice of the suspended player only. The link opens on echovrce.com, in 3D, only for the moderator who did the suspension and for
  senior ones. The game records in memory, for moderators only, and sends nothing unless somebody is suspended.
- MOD tab: after SUSPEND the tablet says CLIP SAVED only when the replay has arrived, and CLIP NOT SENT when it has not. It is
  tried for 10 minutes.
- MOD tab: SUSPEND also asks WHO REPORTED?, for the list of replays on the website.
- MOD tab: LAST 30 DAYS (kicks and suspensions) instead of DISCORD AGE.
- MOD tab: CHANGE NAME gives a player with a bad name a random one, such as ChangeName12345678. They can pick another in Discord. It
  works once the website's server has its part.
- A lobby terminal in the Combat section, between the two equipment stations.

**Fixes (Quest)**
- Fixed: the game, and with it the whole headset, could freeze while a lobby loaded or a few seconds after. Three bugs in Echo's own
  loading, when two things load at once.
- Fixed: the game could stand still in Combat's part of the lobby when a new effect loaded just as another one ended.
- If these freezes had switched the Christmas lobby off on your headset, it is back.

**New (Quest)**
- The log (SEND LOGS) says where the game stood when it froze, and once a minute how many FPS the lobby runs at.

## 1.0.13 beta (2026-12-31)

**Fixes (PC and Quest)**
- MOD tab: STREAMER no longer takes the tab off the tablet. It still hides history and Discord names, and MOD stays where it is.
- MOD tab: moderators whose game connects to global.echovrce.com get the tab too. It only worked with g.echovrce.com.
- PC: tabs that other mods add to the tablet can be pressed again. The MOD parts on the tablet's page, there for everyone, switched
  them off.
- The BACK button no longer goes missing in SETTINGS, LEGAL and CREDITS after joining a game failed or was cancelled. Since 1.0.8, with
  SEND LOGS (PC and Quest).

## 1.0.12 beta (2026-12-31)

**New**
- PC and Quest: a MOD tab on the tablet, for moderators only: who is in the lobby, who left in the last hour, INFO, kick, server mute and suspend. It shows once
  the website's server answers it. Seen in VR on PC with invented players; not yet tried in a real lobby or on a headset (Quest).

**Fixes (PC and Quest)**
- Parties: when the leader's match is full, a member waits for the leader's next lobby instead of asking for the full one again and
  again. Not yet tried in a real party.
- The tablet's page of a friend shows their stats again: the game asked the server with a number it does not know.
- An empty or wrong value from the server for an invite, a region or a guild no longer crashes the game. By brysonak.

**Fixes (Quest)**
- More FPS when it is slow, with the same picture: a slow frame no longer waits for the display on top of its own work, and each
  draw costs a little less. On a Quest 3 the lobby went from about 62 to 75 FPS (two different walks). Echo Arena is as it was.

## 1.0.11 beta (2026-12-30)

**New**
- PC and Quest: how loud each player is, on the tablet. Open LOBBY or PARTY, press a player, then VOLUME: QUIETER and LOUDER, from 0
  to 200 %. Only for you, and remembered. Tested in VR on PC; not yet on a headset (Quest).
- PC: ADD FRIEND on the tablet, as on Quest. Tested in VR.

**Fixes (PC and Quest)**
- Voices no longer cut out so easily when packets get lost or the FPS is low. Only what was really lost is missing, and what
  comes late is still played. Tested with players on PC; not yet on a headset (Quest).
- The crash when a party member leaves a match or a lobby. For a moment the game still looked for the leader's lobby after
  its own was gone. Seen in a Quest player's log; not yet tested on a headset.
- PC: the crash in the lobby when something changed in the party, from the second lobby visit on. The runtime still spoke to
  the terminals of the lobby before. Seen six times in a player's log; not yet tried in a real party.

## 1.0.10 beta (2026-12-29)

**Fixes (Quest)**
- "Logging in" no longer lasts for ever. A login that got lost is sent again by itself; if that does not help, the page
  with RETRY comes after 90 seconds at most. Not yet tested on a headset.
- The friends list was empty for players with about 30 or more friends, in the menu and on the tablet. Not yet tested on a
  headset.
- SEND LOGS: the buttons work again. They did nothing about a second after the page opened. Not yet tested on a headset.

**Logs**
- Quest: the log says what a login is still waiting for.
- A click on UPLOAD that is not used says why.

## 1.0.9 beta (2026-12-29)

**Fixes (PC and Quest)**
- Quest: the crash on leaving a lobby. The game followed memory that was already gone when an effect was taken away. PC has
  the same check. Not yet tested on a headset.
- A short network drop no longer ends on "Service is unavailable" or "Matchmaker is unavailable" until a restart: when the
  connection is back within 60 seconds the game goes on. After longer drops the page still comes.
- Parties work again after a network drop, without a restart. The party you were in is gone: make a new one.

**Logs**
- The log says when the login connection changes and when a party request gets no answer.
- Our own lines about the login keep their words in a sent log; names, codes and tokens stay hidden.

## 1.0.8 beta (2026-12-29)

**Logs (PC and Quest)**
- New: SEND LOGS in the main menu, between LEGAL and QUIT. Pick 1, 2 or 3 days and send; only evr-runtime.log and
  evr-loader.log go, with your Discord name and ID, and private values such as tokens and addresses are taken out first.
  Once every 10 minutes. Not yet tested on a headset.
- evr-runtime.log keeps the last 3 days only, and never more than 10 MB.
- Quest: evr-runtime.log is in the EVR folder, beside evr-loader.log.

**Sign in (PC and Quest)**
- SIGN IN opens the website with your code already filled in: press Authorize Device there, then RETRY.

## 1.0.7 beta (2026-12-27)

**Settings**
- New: "Disable CDN Maps", Off or On. On, seasonal maps such as the Christmas lobby are not used and the normal lobby loads.
  Echo Combat, posters and cosmetics stay. When a new map is released it goes back to Off, and players who do not want that
  map turn it on again. PC: the page EVR-Runtime, works from the next lobby on. Quest: the page EVR-Runtime 2/2, needs a
  restart.
- Quest: "Remove Combat Particle Effects" is now "Combat Particles", On or Off. What a player picked before stays.

**Fixes**
- PC: JOIN on a private match invite works again; since 0.11.5 a click on it did nothing.
- PULSAR: the gun vents again when its button is pressed (PC and Quest). Not yet tested on a headset.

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
