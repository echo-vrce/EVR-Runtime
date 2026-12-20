# EVR-Runtime on Quest: build, pack, install, check, way back

What this folder does: builds the Quest loader `libevr_loader.so` (crate `crates/evr-loader-quest`) and a stub
runtime `evr-runtime.so` (`quest/stub/`, a placeholder until the real runtime in `runtime/quest/` replaces it), puts
the loader into an existing signed build of the app, and installs it on a Quest over adb.

All commands run on the build machine (Linux with Docker, adb, `zipalign`, `apksigner`), from the repo root.
Where the user is not in the docker group, prefix the scripts with `DOCKER="sudo docker"`.

## 1. Toolchain image (once)

```sh
bash quest/docker/fetch-ndk.sh                 # NDK r27c zip next to the Dockerfile, sha256-checked
docker build -t evrq-ndk quest/docker          # Rust 1.88 + aarch64-linux-android + cargo-ndk 3.5.4, NDK, cmake, ninja, patchelf
```

## 2. Build

```sh
bash quest/build.sh      # -> target/quest/libevr_loader.so, evr-runtime.so, evr-runtime.stripped.so (arm64-v8a)
```

`evr-runtime.so` is the real runtime from `runtime/quest` (CMake, tests off; see `runtime/quest/README.md`), with the
platform layer (`runtime/quest/platform`) and the features (`runtime/quest/features/cosmetics`, `.../wording`)
linked in; `build.sh` builds its Rust HTTP library (`crates/evr-http-quest`) first, and writes both the runtime with
symbols (`evr-runtime.so`, for reading crash frames) and `evr-runtime.stripped.so`: PUSH THE STRIPPED ONE as
`<EVR folder>/evr-runtime.so` (the loader copies the file on every start). Measured 2026-12-20T00:0xZ (lane B6):
rc=0, 9,499,376 bytes unstripped (md5 3058cc20), 2,434,600 stripped (md5 5077f3aa).
Switch files in the EVR folder (each read once at start, no rebuild): `evr-disable`, `evr-nohook-<label>`,
`evr-selftest-http` (one HTTPS GET of example.com, logged; without the file no request is made), per feature
`evr-on-<feature>` (stage B) and `evr-off-<feature>` (the feature off). The C stub
in `quest/stub/` is no longer built; it stays as the smallest possible runtime for testing the loader alone.
The runtime is NOT inside the APK: installing a new runtime is one `adb push` (section 4), no repack, no reinstall.

Kill switch (no reinstall): `adb shell touch /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-disable` makes
the runtime log `[EVR] disabled by file` and install nothing; `adb shell rm` that file to turn it back on. One hook
alone: a file `evr-nohook-<label>` in the same folder (labels in `runtime/quest/game/pins.h`).

The update feed check (network) is OFF by default. Turn it on with `CARGO_FEATURES=net-update bash quest/build.sh`
(it enables the loader's worker thread that checks the signed feed; the feed URL and channel come from
`<root>/config.json` keys `feed` / `channel`, see `crates/evr-loader-quest/src/lib.rs`).

## 3. Pack and sign

```sh
bash quest/pack.sh [in.apk] [out.apk]
#   default in : ~/evrq/out/online-n1.apk   (only read, never changed)
#   default out: target/quest/evr-quest.apk
#   KS / KS_PASS env: keystore and its pass file (default ~/evrq/keys/echovrce-quest.{jks,pass})
```

How the loader gets into the process: `pack.sh` adds `lib/arm64-v8a/libevr_loader.so` to the APK and one DT_NEEDED
entry `libevr_loader.so` to `libopenxr_loader.so` (with patchelf, then `quest/checkelf.py` checks the PT_LOAD
alignment). The app's Java code loads `libvrapi.so`, which needs `libopenxr_loader.so`, which now needs the loader: so
the loader's ELF constructor runs before `libr15.so` is loaded. `libopenxr_loader.so` is not pinned by anything
(Ducky's `libvrapi.so` pins only `libr15.so`'s md5), so `libr15.so` and `libvrapi.so` stay byte-identical.
The APK is then zipaligned (`-p`, page-aligned .so) and signed with `apksigner --ks-pass file:` (the same key as the
installed build, so it updates in place).

## 4. Install, check, stop

```sh
# adb on the build machine; the headset must show as "device" in `adb devices`.
adb push target/quest/evr-quest.apk /data/local/tmp/evr-quest.apk     # push, then install: a streamed install hangs if the headset sleeps
adb shell pm install -r /data/local/tmp/evr-quest.apk && adb shell rm /data/local/tmp/evr-quest.apk
adb shell mkdir -p /sdcard/Android/media/com.readyatdawn.afk/files/EVR
adb push target/quest/evr-runtime.stripped.so /sdcard/Android/media/com.readyatdawn.afk/files/EVR/evr-runtime.so
# nobody wearing it: wake, fake the proximity sensor, dismiss the (non-secure) lock screen
adb shell input keyevent KEYCODE_WAKEUP
adb shell am broadcast -a com.oculus.vrpowermanager.prox_close
adb shell wm dismiss-keyguard
adb shell am start -n com.readyatdawn.afk/com.oculus.gles3jni.MainActivity
adb logcat -d -s EVR:V                                            # only our tag
adb shell am force-stop com.readyatdawn.afk                       # every launch signs the owner in: keep it short
adb shell am broadcast -a com.oculus.vrpowermanager.automation_disable   # restore the proximity sensor
```

Expected log (measured 2026-12-20T04:12Z on a Quest 3, app com.readyatdawn.afk):

```
[EVR] loader: loader start v0.10.3 pid <pid> pkg=com.readyatdawn.afk root=/sdcard/Android/media/com.readyatdawn.afk/files/EVR net-update=false
[EVR] loader: copied .../files/EVR/evr-runtime.so -> /data/data/com.readyatdawn.afk/files/evr/evr-runtime.so (9992 bytes)
[EVR] runtime 0.10.3-stub started pkg=com.readyatdawn.afk libr15 base=0x7382a0d000 size=58533176 md5=2b58d424ad2be76fb2cc1b9a50004a77
```

With the real runtime (measured 2026-12-20T04:25Z, lane B3), after the two loader lines:

```
[EVR] runtime dev (build 0.10.3) started pkg=com.readyatdawn.afk root=/sdcard/Android/media/com.readyatdawn.afk/files/EVR
[EVR] hook self-check ok (hooked=1013 (want 1013) original=13 (want 13) after=13 (want 13) detour_runs=1 near)
[EVR] loader: runtime /data/data/com.readyatdawn.afk/files/evr/evr-runtime.so start -> 0
[EVR] libr15 base=0x737b029000 size=58533176 md5=2b58d424ad2be76fb2cc1b9a50004a77 build-id=b243509c08ce677aeb95fa348016949b3fc45230 path=/data/app/...
[EVR] symbols 9/9
[EVR] hook AddPackage ok at libr15+0x2543238 (near)        ... one line per hook
[EVR] hooks 9/9 installed
[EVR] frame 1 (CR15Game::Update arg=0)                     ... then AddPackage / event / actor / text lines
```

With the platform layer and stage 3 (measured 2026-12-20T04:50Z, lane B5), the runtime's first line is
`[EVR] platform ok data=/data/data/com.readyatdawn.afk/files/evr/data write-test ok`, then as above with
`symbols 13/13`, `friends pins 5/5 ok; ...`, `hooks 13/13 installed`, `io #1..#20`, `rate s=1..20 ...`.

The main log buffer is 256 KiB and rotates within a minute: capture `adb logcat -v time -s EVR:V` in the background
from BEFORE the launch (never the raw log: it carries the owner's password).

The loader looks for the runtime at `<root>/versions/<installed>/evr-runtime.so` (from `state.json`), else at
`<root>/evr-runtime.so` (an adb drop), copies it into the app's private files dir (inferred, not tested: shared storage
is mounted without exec, so the linker should not map a library from it) and dlopens it there. No runtime, a failed copy, a failed dlopen: logged, and the game goes on.

## 5. Way back

```sh
adb push ~/evrq/out/online-n1.apk /data/local/tmp/o.apk && adb shell pm install -r /data/local/tmp/o.apk && adb shell rm /data/local/tmp/o.apk
adb shell md5sum "$(adb shell pm path com.readyatdawn.afk | sed s/package://)"   # bd2e9332... = online-n1.apk
```

Measured once (2026-12-20T04:2xZ): after that reinstall the installed base.apk md5 was bd2e9332 and the game ran.
The stub left in `files/EVR` is harmless to that build (nothing loads it).
