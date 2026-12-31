# Scripts in maps

A map can come from anybody, so map packages carry no program files. A map's scripts are one of these:

| Script | What the map file holds | What runs |
| --- | --- | --- |
| One of the game's own | its name | the file from the player's own game folder |
| Made or changed by the map maker | the steps of the script, as data (`.ecsp`) | our script host, after a check |
| A compiled one (`.dll`, `.so`) | | nothing: the map is not loaded |

## What the check does

Before the game sees anything of such a script, the checker reads the whole file: sizes, counts, every jump, the type of every
value. Each step has to be on a fixed list, which is part of the loader and not of the map. If one point fails, the map isn't loaded
and the log says why.

**A script can't** open or write files, start programs, load libraries, or read or change memory that isn't its own. There is no
step for any of these, and a number can't be turned into an address. It can't open a connection of its own either.

**A script can** use the game's own steps, as the game's scripts do. Most of them move and show things, play sounds, wait, count and
send events. These reach further, and a map from a stranger can use them too:

| Steps | What they do |
| --- | --- |
| Friends and party | read the names and account ids of the party and of friends, send invites and friend requests, answer invites, leave the party, remove a member or hand it over |
| Matches and voice | look for, create and join matches, mute or ghost players |
| Profile and login | read and set values of the player's own profile, equip items, start the game's own login |
| Settings | step through and reset the game's settings, as its settings page does |
| Metrics | send entries to the game's statistics |
| Shop | start the game's purchase of an item, a product or battle pass tiers |
| Web links | open an `https` address in the player's browser, at most one a second on PC |
| Groups | open the link of a community group from the login server's list |

All of them go through the game and its login server, which decide what the account may do. Three steps are kept for the game's own
scripts: buying a shop bundle, setting a settings value directly and changing posters.

A web link may be made while the script runs, so names and ids the script can read can be in it. It is checked at that moment:
only `https://`, a host name and the characters of a web address. No file, network share, other protocol or command line opens.

A script that does too much work in one frame is stopped. The rest of the map goes on.

This is no promise that every map is harmless: the game itself still reads a map's models, textures and level data.

## For players

- Nothing to set. The Christmas lobby and Echo Combat go on working.
- A script you changed in your own game folder is yours: it isn't checked and isn't blocked.
- An older map with compiled scripts doesn't load any more. Ask its maker for a new version. If the map replaces a level of the
  game, the game's own one loads. On PC, a map with a level of its own shows why it can't be played, and the game closes.

## For map makers

- Open the project in a version of EchoConstruct that writes script programs, and export it again. There is nothing to compile.
- PC: the scripts are in the `.kfclvl` as `overlay/scripts/<hash>.ecsp`. `runtime/tools/add_map_scripts.py` puts programs into a map that is
  already packed. Such a map needs EVR-Runtime 1.0.14. An older one shows the game's own level if the map replaces one; a map with a level
  of its own makes the game crash there.
- Quest: a content pack holds them as `scripts/<hash>.ecsp`, listed in `pack.json`. The Quest game has fewer steps than the PC game; a
  script that uses a missing one is refused, and the message names the step.

## For game servers

EVR-Runtime treats a map's scripts on `-server` as on a player's PC. Update servers and players before a map with script programs is
published.

## Known compiled scripts

Two fixed lists name compiled scripts that still run, by the sha256 of the whole file. One changed byte makes it another file.

| List | For |
| --- | --- |
| in `EvrMapLoader.dll` (EchoConstruct, `loader/plugin/reviewed_dlls.hpp`) | the Christmas lobby on PC |
| `keys/pack_libraries.inc` | EchoCombat and the Christmas lobby on Quest |

Both are part of the signed release. Nothing on the CDN or in a player's folder can add to them. They have no end date.

### A new EchoCombat or Christmas pack for Quest

1. `python -I runtime/tools/quest_packs/pack_libraries.py content-combat.zip content-xmas.zip`, with every pack version players may still
   have. It writes `keys/pack_libraries.inc` new.
2. Look at the diff. Each new line is a program that will run on every headset.
3. Release that. Loader and runtime are both built with the list.
4. Then publish the pack on the CDN. A headset without the new release goes on with the pack it has until it is updated; one that has none
   plays without it. Both download the new pack again at every start until then, so don't turn steps 3 and 4 around.

A pack whose `.so` files didn't change needs no release.
