#!/bin/bash
# Build the Quest loader (libevr_loader.so) and the runtime (evr-runtime.so, runtime/quest) inside the evrq-ndk image.
# Run from anywhere on the build machine; outputs land in target/quest/: libevr_loader.so, evr-runtime.so (with
# symbols, for reading crash frames) and evr-runtime.stripped.so (the one to push as <EVR folder>/evr-runtime.so).
#   DOCKER="sudo docker" quest/build.sh        (when the user is not in the docker group)
#   CARGO_FEATURES=net-update quest/build.sh    (turns the update feed check on)
set -eu
REPO="$(cd "$(dirname "$0")/.." && pwd)"
DOCKER="${DOCKER:-docker}"
CACHE="${CARGO_CACHE:-$HOME/.cache/evrq-cargo}"
mkdir -p "$CACHE" "$REPO/target/quest"
FEAT=""
[ -n "${CARGO_FEATURES:-}" ] && FEAT="--features ${CARGO_FEATURES}"
$DOCKER run --rm --user "$(id -u):$(id -g)" -e CARGO_HOME=/cache -e HOME=/tmp \
  -v "$CACHE:/cache" -v "$REPO:/src" -w /src evrq-ndk bash -euc "
    cargo ndk -t arm64-v8a --platform 29 build --release --locked -p evr-loader-quest $FEAT
    cp target/aarch64-linux-android/release/libevr_loader.so target/quest/libevr_loader.so
    cargo ndk -t arm64-v8a --platform 29 build --release --locked -p evr-http-quest
    cmake -S runtime/quest -B target/quest/build-runtime -G Ninja -DCMAKE_BUILD_TYPE=Release -DEVR_QUEST_TESTS=OFF \
      -DCMAKE_TOOLCHAIN_FILE=\$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29
    cmake --build target/quest/build-runtime
    cp target/quest/build-runtime/evr-runtime.so target/quest/evr-runtime.so
    \$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip \
      -o target/quest/evr-runtime.stripped.so target/quest/evr-runtime.so
    file target/quest/libevr_loader.so target/quest/evr-runtime.so target/quest/evr-runtime.stripped.so
  "
md5sum "$REPO/target/quest/"*.so
