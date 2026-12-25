# features/cdn: posters, cosmetics and content packs from the public CDN

The Quest twin of `runtime/src/cdn/`, with the PC's own code for the manifest, the pack format and the merge.
**On by default; off with `evr-off-cdn`** in the EVR folder. EchoCombat is off with `evr-off-combat`, the Christmas lobby with `evr-off-maps`.

| File | What |
|---|---|
| `cdn_store_quest` | reads the manifest once per start, downloads (at most 6 MB/s, resumable), checks sha256, unpacks; `cdn.json` |
| `cdn_content_quest` | merges the content packs into one manifest over the installed one; scripts and side files |
| `cdn_redirect` | swaps the import slots for `open`, `fopen`, `stat`, `access`, so the game opens the merged files. No instruction is patched |
| `cdn_packs_quest` | poster and cosmetic textures, new items, item fixes, through `features/resources`; Delta-13, Jack and their boosters (`src/cosmetics/cosmetics_items.h`) when a cosmetics pack in use has their models |
| `cdn_terminal_quest` | download progress on the lobby's terminals, or how much storage to free; a full storage never holds matchmaking |
| `cdn_install` | the order, the switch, the way out |

## What happens
1. A download is used from the NEXT start, before the game reads its data. The player's `_data` is never written to.
2. Two starts in a row that do not reach the game: the next one runs without packs.
3. A content pack with scripts waits until the loader has listed it (`cdn.json` "in_use"), so its data and scripts always go together.
4. The Christmas pack is in the merged manifest but asleep: `features/maps` wakes it only for a server that hosts that lobby.
5. `config.json` in the EVR folder: `"cdn": false`, `"cdn_channel"`, `"cdn_manifest"`, `"cdn_url"`, `"cdn_kbps"`, `"cdn_free_mb"` (plays a full storage). When `cdn.readyatdusk.com` does not answer, the rest of that pass comes from `cdn2.readyatdusk.com` (not with a `"cdn_url"`); the manifest itself is on GitHub and has no second address.
6. "Remove Lobby Combat" in the game's menu (`features/settingspage`) leaves out the lobby's Combat section, for frames, and nothing else:
   the terminals still queue for Combat, and its matches work. The pack stays in use (`Part::kNoLobby`, "part" in `cdn.json`) but for the
   lobby's own resources (its walls and collision with the openings) and for the lobby's script `f808c072bb49da47`: Combat's copy of it
   loads the section on Quest, the game's own does not, and nothing else does. The terminals' pages are 20 other scripts. In the Christmas
   lobby the wall to the section stays closed.
   `"combat": false` in `config.json` turns all of EchoCombat off; its pack goes out of "in_use" but stays on disk. While the Christmas pack is in use, its VrApi library, its switches and what it adds to the data stay (`Part::kEffects`, "only" in
   `cdn.json`): the Quest game draws no particles itself, so without them the Christmas lobby has no snow. None of the game's own
   resources is replaced, no script is used, and `features/combat` stays silent. **Not seen on a headset yet.**

7. Every start asks for the manifest, and before each download the server for its file (`runtime/src/cdn/cdn_fetch.h`, PC too). A
   server that still has the file from before is not downloaded from; the pack here stays in use until the new one is
   whole and right. A server can say the hash itself with the header `X-Sha256`; without it, an upload this player never had is
   downloaded once to know, and never again. An unfinished download goes on only while the server has the same upload.

## Tests
`tests/run_device.sh` runs `cdn_test.cpp` on a device or emulator against `standin_cdn.py`. The packs themselves are checked by
`runtime/tools/quest_packs/verify.py`. Measured on an emulator 2026-12-22: 185 checks, 0 failed. **Not tested on a headset**: the
real CDN, any pack in the running game, terminals, memory and frame rate.
