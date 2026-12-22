#!/bin/bash
# Runs test_stage.c on an arm64 device or emulator: NDK=<ndk> LIBS=<quest/build.sh's output> OUT=<folder> SERIAL=<adb serial>
set -eu
cd "$(dirname "$0")"
export MSYS_NO_PATHCONV=1
BIN=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)
CC=("$BIN/clang" --target=aarch64-linux-android29 -O1 -Wall -fPIC)
D=/data/local/tmp/evr_stage
mkdir -p "$OUT"
python3 - exports.txt "$OUT/outside.c" <<'PY'
import sys
names = open(sys.argv[1]).read().split()
with open(sys.argv[2], "w") as f:
    for n in names:
        if n == "vrapi_GetSystemStatusInt":
            f.write("long long %s(long long a,long long b,long long c,long long d,long long e,long long g,long long h,long long i,long long j)"
                    "{return ((((((((a*10+b)*10+c)*10+d)*10+e)*10+g)*10+h)*10+i)*10)+j;}\n" % n)
        else:
            f.write("long long %s(void){return 0;}\n" % n)
    f.write("char re33_ec_page[16] = \"page\";\n")
PY
"${CC[@]}" -shared -DFAKE_LOADER -Wl,-soname,libevr_loader.so test_stage.c -o "$OUT/libevr_loader.so"
"${CC[@]}" -shared -Wl,-soname,libvrapi.so "$OUT/outside.c" -o "$OUT/outside.so"
sed '/vrapi_WaitFrame/d' "$OUT/outside.c" > "$OUT/short.c"
"${CC[@]}" -shared -Wl,-soname,libvrapi.so "$OUT/short.c" -o "$OUT/short.so"
"${CC[@]}" test_stage.c -ldl -o "$OUT/test_stage"
ADB="${ADB:-adb} -s $SERIAL"
$ADB shell "rm -rf $D; mkdir -p $D/out"
$ADB push "$OUT/libevr_loader.so" "$OUT/test_stage" "$LIBS/libvrapi.so" "$LIBS/libevr_vrapi.so" "$LIBS/libopenxr_loader.so" $D/ > /dev/null
$ADB push "$OUT/outside.so" $D/out/libvrapi.so > /dev/null
$ADB push "$OUT/short.so" $D/out/short.so > /dev/null
$ADB shell "cd $D && chmod 755 test_stage; ./test_stage baseline $D
  OUTSIDE=$D/out/libvrapi.so ./test_stage outside $D; OUTSIDE=$D/out/short.so ./test_stage lacking $D; OUTSIDE=$D/out/none.so ./test_stage gone $D
  cd /; rm -rf $D"
