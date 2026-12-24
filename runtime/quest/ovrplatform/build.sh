#!/bin/bash
# Builds libovrplatformloader.so (arm64-v8a, Android 10) with the NDK's clang and checks its exports.
#   NDK=<ndk folder> OUT=<folder> runtime/quest/ovrplatform/build.sh
set -eu
cd "$(dirname "$0")"
: "${NDK:?set NDK to the Android NDK folder}" "${OUT:?set OUT to the output folder}"
BIN=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)
mkdir -p "$OUT"
LIB="$OUT/libovrplatformloader.so"
"$BIN/clang" --target=aarch64-linux-android29 -std=c11 -O2 -g0 -Wall -fPIC -shared -fvisibility=hidden \
  -Wl,-soname,libovrplatformloader.so -Wl,--no-undefined -Wl,-z,relro,-z,now -Wl,-z,max-page-size=16384 -Wl,--build-id \
  -s -o "$LIB" ovrplatform_quest.c identity.c -laaudio -llog -lm
"$BIN/llvm-nm" -D --defined-only "$LIB" | tr -d '\r' | awk '{print $3}' | grep '^ovr' | LC_ALL=C sort > "$OUT/exports.txt"
missing=$(tr -d '\r' < required_exports.txt | LC_ALL=C sort | comm -23 - "$OUT/exports.txt")
[ -z "$missing" ] || { echo "missing exports:"; echo "$missing"; exit 1; }
echo "libovrplatformloader.so: $(wc -c < "$LIB") bytes, all $(grep -c . required_exports.txt) required functions exported"
