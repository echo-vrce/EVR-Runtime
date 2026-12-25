# EVR-Runtime on Quest

How a player gets it: the installer app takes the player's own store APK, patches it on the headset with
`evr-runtime-quest.zip` (the kit made here), signs it and installs it. After that the runtime updates itself from the
UPDATES menu in the game. Nothing of Echo VR is in this repository, in the kit or in a release.

| Folder | What |
|---|---|
| `build.sh` | builds every library of the kit, no Docker |
| `kit/` | `make_table.py` (byte table), `make_kit.py` (the zip), `check_kit.py` (kit against an APK), `release.sh`, `guard.py`, `check_release.py` (CI) |
| `vrapi/` | our `libvrapi.so` (`stage.c`) and the VrApi-on-OpenXR library behind it (`shim/`, MIT) |
| `checkelf.py` | page alignment of a built library |
| `../runtime/quest/` | the runtime itself; `../crates/evr-loader-quest` the loader; `../runtime/quest/ovrplatform` the stand-in for Meta's platform library |

## How it gets into the game

The game loads `libvrapi.so`. Ours needs `libevr_loader.so`, so the loader starts before the game's `libr15.so` is there.

- **Loader**: takes the installed version in `<EVR folder>/versions/<v>/` if there is a good one, else the runtime from the APK
  (`libevr_runtime.so`). A version that does not reach the game twice is left again. It checks every file against the signed manifest.
- **`libvrapi.so`** never changes. It passes every VrApi call on: to the `libvrapi.so` of a content pack in use (EchoCombat's)
  when there is one, else to `libevr_vrapi.so`, the OpenXR one.
- **EVR folder**: `/sdcard/Android/media/<package>/files/EVR`. Files there win over the APK. Uninstalling the game deletes it.
- **Private folder**: libraries are copied there before they are loaded (the shared folder cannot hold code): `/data/data/<package>` for the
  headset's first account, `/data/user/<n>/<package>` for a second one (`runtime/quest/platform/private_dir.h`). Never write a fixed
  `/data/data` anywhere: up to 1.0.2 a second account got plain Echo, with "no runtime could be loaded" in `evr-loader.log`.
- **Permissions**: with the microphone or storage missing, Android asks before the game starts (`runtime/quest/features/permissions`); the file
  `evr-off-permissions` in the EVR folder turns that off.

## Build

Needs Rust with the `aarch64-linux-android` target, cargo-ndk 4.1.2, NDK 30.0.16248370, CMake, Ninja, Python 3, git. Linux or Git Bash.

    ANDROID_NDK_HOME=<ndk> quest/build.sh                       # -> target/quest/lib/*.so, target/quest/symbols/
    EVR_RELEASE_BUILD=1 EVR_QUEST_HTTP_KEY=... quest/build.sh   # as players get it

A local build also loads an unsigned `<EVR folder>/evr-runtime.so` (adb push), a release build never does.
`EVR_QUEST_HTTP_KEY` is the community server's HTTP key for the website sign-in code. Optional; never in git.

## Kit

    python -I quest/kit/make_table.py --base <store.apk> --reference <working test build.apk> --out table.json
    python    quest/kit/make_kit.py   --libs target/quest/lib --table table.json --version <v> --channel beta --out <folder>
    python -I quest/kit/check_kit.py  <folder>/evr-runtime-quest.zip <store.apk>

The byte table says which bytes of the game's libraries change (offset, old, new). It is made from Echo's files and from other
people's patches, so it is NOT in git. The base for players is the original store APK, version 4987566, on the CDN as
`quest/base/echostore.apk` (sha256 `21c7dc914dba2fa44f8daf019aedffa4a17e14186283ef05805217fc80d30eaf`). A table fits one APK; every base ends in the same `libr15.so`, which the runtime knows
by its md5 (`runtime/quest/game/libr15_builds.h`). `patch.json` in the kit lists libraries to add and to replace with their
sha256, the byte changes with the hashes before and after, and the permissions to add.

## Release

The installer's check: `manifest.signed.json` has an entry `kit` (address, size, SHA-256 of `evr-runtime-quest.zip`), so the release
key covers all of the kit. An installer verifies the signature over the text of `manifest` with the `RELEASE` key of
`keys/pinned.txt` (Ed25519), checks `channel`, then downloads `kit.url` and compares its SHA-256. It must not enforce `expires`
(30 days: new installs would stop with no release in that time), and must not fall back to `evr-runtime-quest.zip.sha256`, which
stays only for older installers. Releases up to 1.0.5 have no `kit`.

`.github/workflows/release.yml`, for both channels. **Every release is for PC and Quest together, with the one number of
`Cargo.toml`.** A change for PC only still builds the Quest part again: its loader carries the new number, so every headset is
offered the update and shows the same version as a PC (files that did not change are not downloaded again). If one half fails, is
missing or has another number, nothing is published for either. These must be set in the GitHub repository (as repository
secrets: the Quest job runs outside the `release`/`beta` environments):

| Setting | What |
|---|---|
| secret `EVR_QUEST_HTTP_KEY` | optional: the community server's HTTP key. Without it a new player gets no website code, only the server's own (Discord `/link`); an account with a password then needs its login in `config.json`; the release says so in a warning |
| secret `QUEST_BYTE_TABLE` | the text of `table.json` made from the original store APK (about 17 KB, the limit is 48) |
| secret `EVR_SIGNING_KEY` | as before, on the two environments; must be the key pinned as `RELEASE` in `keys/pinned.txt` |

The first job step names a missing secret before anything is built. `kit/release.sh` puts the Quest part together, `guard.py`
refuses any file that is not our own build, and `check_release.py` looks at everything that would be uploaded: both platforms in
one signed manifest, one number everywhere (manifest, loader, kit), every file as listed, the players' key pinned and the
developers' not. `python -I quest/kit/test_release.py` tests all of that on made-up files. The publish steps were run on a PC with
a throwaway key and a stand-in for GitHub (beta, stable, with and without update art); the workflow itself has not run on GitHub.

## Tests

    bash quest/vrapi/test_stage.sh              # libvrapi.so on a device or emulator (variables: see the script)
    bash runtime/quest/tests/run_device.sh      # every feature test on a device or emulator

An Android emulator with ARM translation runs the real patched game up to the first VrApi call: the loader starts, `libr15.so` is
recognised and all hooks go in. It has no OpenXR, so pictures, menus and matches need a headset.

## On a headset

Log: `adb logcat -v time -s EVR:V`, started before the game. Never save the unfiltered log: it can hold a password.
Switches are empty files in the EVR folder: `evr-disable` turns the whole runtime off; the others are in `runtime/quest/README.md`.

## Older files

`pack.sh`, `repack.py`, `docker/` and `stub/` are from before the kit: they put the loader into an existing patched build
(`com.readyatdawn.afk`). Nothing here uses them any more, except that the older container tests still use the image.
