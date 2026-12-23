#!/bin/bash
# The arm64 tests of features/combat, features/maps and VeilNet stage B: static programs built with the NDK, run with
# RUN (a command that runs an arm64 program: qemu-aarch64, or a wrapper that uses `adb shell`), all at once.
#   NDK=<ndk>/toolchains/llvm/prebuilt/<host>/bin  JSON=<nlohmann json include folder>  OUT=<folder>  RUN=<command>
# With RUN_SH (a command that runs a bash script given on stdin where RUN works, e.g. `wsl -e bash`) all runs share one
# shell there: starting WSL twelve times costs more than the tests.
# RUN gets: <OUT>/<program> <arguments>, with OUT as RUN sees it in RUN_OUT (default: OUT).
set -u
cd "$(dirname "$0")/../../../../.." || exit 1
mkdir -p "$OUT/on" "$OUT/none"
: > "$OUT/on/evr-on-combat"; : > "$OUT/on/evr-on-maps"
: > "$OUT/none/evr-off-combat"; : > "$OUT/none/evr-off-maps"
CC=clang++; [ -f "$NDK/clang++.exe" ] && CC=clang++.exe
Q=runtime/quest; F=$Q/features
build() { "$NDK/$CC" --target=aarch64-linux-android29 -std=c++17 -O1 -static -Wall -Wextra -Werror -I$Q -Iruntime/src -Iruntime/include \
    -I"$JSON" -o "$OUT/$@" > "$OUT/$1.build" 2>&1 || { cat "$OUT/$1.build"; echo "FAIL build $1"; }; }
H="$Q/hook/hook.cpp $Q/hook/arm64_reloc.cpp"
build test_seam $F/combat/tests/test_seam.cpp $F/combat/combat_quest.cpp $Q/log/log.cpp &
build test_bridge $F/veilnet/tests/test_veilnet_bridge.cpp $F/veilnet/tests/standin_bcast.S $F/veilnet/veilnet_core.cpp $F/veilnet/veilnet_quest.cpp $H $Q/log/log.cpp &
build test_lobby $F/maps/tests/test_lobby_seam.cpp $F/maps/maps_quest.cpp $F/maps/manifest_mem.cpp $H $Q/log/log.cpp &
wait
R=${RUN_OUT:-$OUT}
i=0
all=""
while read -r t; do
    i=$((i + 1))
    if [ -n "${RUN_SH:-}" ]; then
        all+="( $RUN $R/$t < /dev/null > $R/run$i.log 2>&1; echo rc=\$? >> $R/run$i.log ) &"$'\n'
    else
        ( $RUN $R/${t// / } < /dev/null > "$OUT/run$i.log" 2>&1; echo "rc=$?" >> "$OUT/run$i.log" ) &
    fi
done <<EOF
test_seam $R/on
test_seam $R/on twice
test_seam $R/on nocontent
test_seam $R/on snow
test_seam $R/none off
test_bridge
test_lobby $R/on yes
test_lobby $R/on no
test_lobby $R/on silent
test_lobby $R/on season
test_lobby $R/on config
test_lobby $R/on deaths
test_lobby $R/on lobbygone
test_lobby $R/on join
EOF
[ -n "$all" ] && printf '%swait\n' "$all" | $RUN_SH
wait
bad=0
for k in $(seq 1 $i); do
    grep -q '^rc=0$' "$OUT/run$k.log" && ! grep -q '^FAIL' "$OUT/run$k.log" || { bad=1; echo "--- run $k"; cat "$OUT/run$k.log"; }
done
echo "$(cat "$OUT"/run*.log | grep -c '^PASS') checks passed in $i runs, $(cat "$OUT"/run*.log | grep -c '^FAIL') failed"
exit $bad
