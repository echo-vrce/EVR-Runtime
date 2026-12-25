# EVR-Runtime

In-game features and updates for Echo VR (PCVR first, Quest later). The player installs one small loader once.
After that, the runtime and its content arrive as signed updates, offered in the game's own main menu.

Server side, it talks to Atlas (the Nakama-based backend) over the game's own login socket and
Atlas's REST API.

## What it adds to the game

| Feature | Where | What it does |
| --- | --- | --- |
| Updates | `runtime/src/updates` | An **UPDATES** card and panel on the main menu: version, changelog, **Update** / **Skip** / **Restart now**. |
| Friends panel | `runtime/src/friends` | A **FRIENDS** panel on the main menu (replaces SEASON INFO), with avatars and a friend profile pop-up. |
| Social | `runtime/src/social` | Friends list and party state from Atlas, with the player's own token (`POST /evr/runtime/token`). |
| Party tablets | `runtime/src/party` | The tablet's **PARTY** tab: create, invite, accept, kick, leave, as SNS party messages to Atlas. Optional build (see below). |
| Matchmaker queue | `runtime/src/menu/queue_pc.cpp` | The FIND MATCH bar shows queue position, estimated and elapsed time from Atlas's queue. |
| Create / join via code | `runtime/src/menu/create_join*` | **CREATE GAME** and **JOIN VIA CODE** cards, backed by Atlas invite codes. |
| Early-quit info | `runtime/src/earlyquit` | Shows the early-quit lockout countdown and info pages that the stock client never shows. |
| Login declaration | `runtime/src/login` | Adds an `evr_runtime` object (version, build, platform, channel) to the game's login request. |
| Update channel | `runtime/src/updates/channel_after_login.h` | After the login, asks Atlas whether the player is a beta tester (`/beta`) and saves the answer for the loader, which goes by it at the next start. |
| CDN | `runtime/src/cdn` | Maps, posters and cosmetics from cdn.readyatdusk.com, listed in github.com/echo-vrce/cdn-manifest: downloaded and checked now, in use from the next start. |
| Wording | `runtime/src/menu/wording*` | Replaces stock menu texts that still name Oculus. |

Every patch checks the game's bytes first. On a mismatch it is skipped and logged, never applied blind.

## Repository layout

```text
crates/
  evr-loader/     hid.dll: the proxy DLL the player installs (cdylib)
  evr-updater/    update client: feed, offer, skip, download, verify, stage, promote at boot
  evr-manifest/   the signed release manifest the loader trusts (shared by PC and Quest)
  evr-sign/       key generation and manifest signing (CI and local testing)
runtime/          evr-runtime.dll (C++, CMake): the in-game features above
  src/            one folder per feature; *_pc.cpp holds the hooks, *.h / *_rules.h the testable logic
  tests/          unit tests (evr_tests), run without the game
keys/             pinned public keys (release manifests, CDN)
docs/             PLAN.md (design and release pipeline), TESTING.md
tools/dev-run.ps1 dev cycle: install the fresh build, launch, print the runtime log
```

## How it loads (PC)

Next to `echovr.exe` (`bin\win10`):

```text
hid.dll                    the loader (evr-loader)
plugins\
  config.json              runtime settings (below)
  versions\<ver>\          installed releases; evr-runtime.dll lives here
  evr-runtime.log          the runtime's log
  local\                   dev mode only: extra plugin DLLs
cdn\                       what the CDN gave: maps on their way in, unpacked packs
```

As it is loaded, the loader writes the default `_local\config.json` when there is none (see Configuration). Before the
game's entry point runs, it:

1. promotes a staged update and counts the boot (rolls back after repeated failed boots),
2. loads `evr-runtime.dll` from the active release,
3. in dev mode only (`"dev": true` in `plugins\config.json`), loads every `*.dll` in `plugins\local\` in name order,
   calling an optional `EvrPluginStart` export.

A worker thread then checks the update feed; the runtime's UPDATES panel drives the update through the loader's
`EvrUpdate*` exports.

## Game servers (PC)

`echovr.exe -server -headless -noovr -timestep 120 -autoupdate` (`-server` and `-timestep` come from the server's own patch, not from EVR-Runtime).

| Switch | What EVR-Runtime does with it |
| --- | --- |
| `-server` | Downloads everything missing from the CDN before the game itself starts, so before anyone can join, then restarts once with the same switches. If the CDN can't be reached it starts after a few tries with what it has. |
| `-autoupdate` | Installs a newer release before the game starts, without the menu's update panel. Without it a server stays on its version. |
| `-headless` | The update panel never opens by itself. |

Several servers of one install may start together: one downloads, the others wait. The restart is a new process, so a
script that starts a server again whenever it ends would start a second one. `-autoupdate` needs a `hid.dll` that knows
it: the game itself refuses the switch.

## Configuration

`plugins\config.json`:

| Key | Default | Meaning |
| --- | --- | --- |
| `dev` | `false` | Load local plugins from `plugins\local\` (loader). |
| `queue_gate` | `false` | Let any account use Atlas's matchmaker queue (the FIND MATCH bar). |
| `queue_estimate_scale` | `1` | Test aid: multiplies the queue estimate before the bar reads it. |
| `log_events` | `0` | Dev aid: log the first N distinct component events. |

The game's own `_local\config.json` says which servers Echo uses. When there is none, the loader writes one with the public
EchoVRCE addresses (`g.echovrce.com`) before the game reads it; a file that exists is never changed, not even an empty or
broken one (`plugins\evr-loader.log`, "game config"). On Quest the runtime does the same.

Social features read the Atlas address (`apiservice_host`) from that file. They sign in by
the game's own login, so a player who linked with the code needs no password in that file; login credentials in it are
used when they are there. This needs an Atlas that knows login keys (`runtime/src/social/login_key.h`).

## Building

Requirements: Rust (stable), CMake, and MinGW-w64 (the runtime is built with MinGW Makefiles).

```bash
cargo build --release
```

builds the loader as `target/release/hid.dll` and the other crates.

```bash
cmake -S runtime -B runtime/build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build runtime/build -j8
```

builds `runtime/build/evr-runtime.dll`, with tablet parties (`src/party`) built in.

## Testing

```bash
cargo test --release
```

```bash
ctest --test-dir runtime/build --output-on-failure
```

For a quick in-game check, `tools/dev-run.ps1` closes Echo, installs the fresh `hid.dll` and `evr-runtime.dll`,
launches the game and prints `plugins\evr-runtime.log`. Manual test plans are in `docs/TESTING.md`.

## Releases

Releases are signed manifests: `evr-sign` builds them and the loader only accepts one that matches a public key pinned in
`keys/pinned.txt`. The branch, review and signing rules are in `docs/PLAN.md`.

## Credits

EVR-Runtime is made by:

- **[heisthecat31](https://github.com/heisthecat31)**: main development, including matchmaking, the friends panel, party tablets,
  the CDN, the in-game EVR-Runtime settings, stat fixes and major performance improvements.
- **[tekemperor](https://github.com/tekemperor)**: development of the Quest runtime.
- **[marshmallow-mia](https://github.com/marshmallow-mia)**: the Quest graphics upgrade (`echoApkPatch`, the source of the texture
  resolution setting) and the Echo launcher.
- **[Mr-Crumbs](https://github.com/Mr-Crumbs)**: Echo Combat on Quest, and the event lobbies.
- **[Dualgame](https://github.com/Dualgame)**: in-game menu changes, and the
  [echo-symbols](https://github.com/Dualgame/echo-symbols) names used during research.
- **[DC Coffey](https://dccoffey.com/)**: in-game menu design.
- **[Furo](https://github.com/Furofloof)**: help throughout the project.

It also builds on these projects:

- [EchoFrame](https://github.com/heisthecat31/EchoFrame) / EchoQuestXR (MIT): VrApi on OpenXR for Quest (`quest/vrapi/shim`), and
  the design of the PC platform stand-in (`runtime/ovrplatform`).
- [EchoCombat](https://github.com/heisthecat31/EchoCombat): the combat content pack.
- EchoConstruct (MIT): the map loader, `EvrMapLoader.dll`.
- Libraries: [MinHook](https://github.com/TsudaKageyu/minhook), [nlohmann/json](https://github.com/nlohmann/json),
  [zstd](https://github.com/facebook/zstd), [zlib](https://github.com/madler/zlib),
  [GoogleTest](https://github.com/google/googletest), the [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK), and the
  Rust crates in `Cargo.lock`.

## License

EVR-Runtime is under the [Apache License 2.0 with the EVR-Runtime Credit Condition](LICENSE). Both parts apply. You may
use, change and share the code, but
**if you share it, or anything made with it, you must give visible credit and link directly to this repository**.
Put this in your README, and on the download page, website or in-app credits of any release:

```markdown
Uses code from [EVR-Runtime](https://github.com/echo-vrce/EVR-Runtime) by heisthecat31 and contributors
```

Also include `LICENSE` and `NOTICE`, and say so if you changed the code. A mention only in a code comment or commit
message is not enough. Third-party parts keep their own licenses. The full terms are in [LICENSE](LICENSE).
