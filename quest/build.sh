#!/bin/bash
# Builds every library of the Quest kit (arm64-v8a) into OUT (default target/quest/lib), without Docker:
#   libevr_loader.so libevr_runtime.so libvrapi.so libevr_vrapi.so libopenxr_loader.so libovrplatformloader.so
# and OUT/../symbols/evr-runtime.so (with symbols, for reading crash frames). Needs Rust with aarch64-linux-android and
# cargo-ndk, CMake, Ninja, Python 3, git. Works on Linux and in Git Bash.
#   ANDROID_NDK_HOME=<ndk> quest/build.sh
#   EVR_RELEASE_BUILD=1      release loader: no DEV key, no unsigned runtime drop
#   EVR_CHANNEL=beta         the channel until a server says otherwise; default stable
#   EVR_QUEST_HTTP_KEY=...   the community server's HTTP key (never in git); optional: without it no website sign-in code
#   OPENXR_SDK=<folder>      an OpenXR-SDK checkout; default: OPENXR_TAG from GitHub, once
#   NINJA=<ninja>            when it is not on the PATH
#   CARGO_TARGET_DIR, BUILD  where the compilers work (default target/, target/quest/build)
set -eu
cd "$(dirname "$0")/.."
: "${ANDROID_NDK_HOME:?set it to the Android NDK folder}"
if [ "${EVR_RELEASE_BUILD:-}" = 1 ] && [ -z "${EVR_QUEST_HTTP_KEY:-}" ]; then
    echo "EVR_QUEST_HTTP_KEY is not set: this build offers no website sign-in code, only the server's own (Discord /link)" >&2
fi
OPENXR_TAG=release-1.1.63
OUT=${OUT:-target/quest/lib}
BUILD=${BUILD:-target/quest/build}
CARGO=${CARGO_TARGET_DIR:-target}/aarch64-linux-android/release
NINJA=${NINJA:-ninja}
mkdir -p "$OUT" "$OUT/../symbols" "$BUILD"
BIN=$(ls -d "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin | head -1)
abs() { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }
TOOLCHAIN=("-DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a
           -DANDROID_PLATFORM=android-29 -DCMAKE_BUILD_TYPE=Release -G Ninja "-DCMAKE_MAKE_PROGRAM=$NINJA")
CC=("$BIN/clang" --target=aarch64-linux-android29 -O2 -fPIC -Wall -Wextra -fvisibility=hidden)
LINK=(-shared -Wl,--no-undefined -Wl,-z,relro,-z,now -Wl,-z,max-page-size=16384 -Wl,--build-id)
strip() { "$BIN/llvm-strip" --strip-unneeded -o "$2" "$1"; }

# Our loader and the runtime's HTTP library (Rust), then the runtime.
cargo ndk -t arm64-v8a --platform 29 build --release --locked -p evr-loader-quest -p evr-http-quest
strip "$CARGO/libevr_loader.so" "$OUT/libevr_loader.so"
cmake -S runtime/quest -B "$BUILD/runtime" "${TOOLCHAIN[@]}" -DEVR_QUEST_TESTS=OFF \
    "-DEVR_HTTP_QUEST_LIB=$(abs "$CARGO")/libevr_http_quest.a" "-DEVR_QUEST_HTTP_KEY=${EVR_QUEST_HTTP_KEY:-}"
cmake --build "$BUILD/runtime"
cp "$BUILD/runtime/evr-runtime.so" "$OUT/../symbols/evr-runtime.so"
strip "$BUILD/runtime/evr-runtime.so" "$OUT/libevr_runtime.so"

# Khronos' OpenXR loader (Apache-2.0).
if [ -z "${OPENXR_SDK:-}" ]; then
    OPENXR_SDK=$BUILD/OpenXR-SDK
    [ -d "$OPENXR_SDK/include" ] || git clone -q --depth 1 -b "$OPENXR_TAG" https://github.com/KhronosGroup/OpenXR-SDK "$OPENXR_SDK"
fi
cmake -S "$OPENXR_SDK" -B "$BUILD/openxr" "${TOOLCHAIN[@]}" -DANDROID_STL=c++_static -DDYNAMIC_LOADER=ON -DBUILD_TESTS=OFF \
    -DBUILD_API_LAYERS=OFF -DBUILD_CONFORMANCE_TESTS=OFF "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384"
cmake --build "$BUILD/openxr" --target openxr_loader
strip "$BUILD/openxr/src/loader/libopenxr_loader.so" "$OUT/libopenxr_loader.so"

# VrApi on OpenXR (vrapi/shim, MIT) and the fixed libvrapi.so in front of it (vrapi/stage.c).
G=$BUILD/vrapi
mkdir -p "$G"
python3 quest/vrapi/gen_stage.py quest/vrapi/exports.txt "$G"
python3 quest/vrapi/gen_missing.py quest/vrapi/exports.txt quest/vrapi/shim/vrapi_openxr.cpp "$G/missing.c"
"${CC[@]}" -c "$G/missing.c" -o "$G/missing.o"
"${CC[@]}" -x c++ -std=c++17 -Wno-unused-parameter -Wno-missing-field-initializers "-I$OPENXR_SDK/include" \
    -c quest/vrapi/shim/vrapi_openxr.cpp -o "$G/shim.o"
"$BIN/clang++" --target=aarch64-linux-android29 "${LINK[@]}" -static-libstdc++ -Wl,-soname,libevr_vrapi.so -Wl,--exclude-libs,ALL -s \
    "$G/shim.o" "$G/missing.o" "$OUT/libopenxr_loader.so" -lvulkan -llog -o "$OUT/libevr_vrapi.so"
"${CC[@]}" "${LINK[@]}" -Wl,-soname,libvrapi.so -s quest/vrapi/stage.c "$G/stage_jumps.S" "$G/stage_names.c" \
    "$OUT/libevr_loader.so" -llog -ldl -o "$OUT/libvrapi.so"

# Our stand-in for Meta's platform library.
NDK=$ANDROID_NDK_HOME OUT="$(abs "$G")/ovr" bash runtime/quest/ovrplatform/build.sh
cp "$G/ovr/libovrplatformloader.so" "$OUT/"

for l in "$OUT"/*.so; do python3 quest/checkelf.py "$l"; done
for l in libvrapi.so libevr_vrapi.so; do
    "$BIN/llvm-nm" -D --defined-only "$OUT/$l" | tr -d '\r' | awk '{print $3}' | LC_ALL=C sort > "$G/$l.exports"
    [ -z "$(tr -d '\r' < quest/vrapi/exports.txt | LC_ALL=C sort | comm -23 - "$G/$l.exports")" ] || { echo "$l lacks VrApi functions"; exit 1; }
done
echo "built: $(ls "$OUT" | tr '\n' ' ')"
