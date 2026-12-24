#!/usr/bin/env bash
# Runs cdn_test on one Android device or emulator (arm64, or x86_64 that runs arm64 code) against the stand-in CDN.
#   run_device.sh <build folder of runtime/quest> <adb serial> <empty work folder> [<real files>]
# Everything on the device goes to /data/local/tmp/evr_cdn_test and is removed again. With adb root a 2.5 MB file system
# is mounted there for the full-disk test. No game and no app is touched.
set -euo pipefail
here=$(cd "$(dirname "$0")" && { pwd -W 2>/dev/null || pwd; })  # Git Bash: a path python can open too
build=$1 serial=$2 work=$3 real=${4:-}
port=${EVR_CDN_PORT:-18473} at=/data/local/tmp/evr_cdn_test
export MSYS_NO_PATHCONV=1
adb() { command "${ADB:-adb}" -s "$serial" "$@"; }
adb shell "umount $at/small 2>/dev/null; rm -rf $at; mkdir -p $at/libs $at/work/media $at/real $at/small"
adb push "$build/features/cdn/tests/cdn_test" $at/ >/dev/null
adb push "$build/features/cdn/tests/libs/libr15.so" "$build/features/cdn/tests/libs/libvrapi.so" $at/libs/ >/dev/null
adb shell chmod 755 $at/cdn_test
# shellcheck disable=SC2046
python -I "$here/standin_cdn.py" "$work" "$port" $(adb shell $at/cdn_test --symbols) > "$work.log" 2>&1 &
server=$!
trap 'kill $server 2>/dev/null; adb reverse --remove tcp:$port >/dev/null 2>&1; adb shell "umount $at/small 2>/dev/null; rm -rf $at"' EXIT
for _ in $(seq 100); do grep -q ready "$work.log" && break; sleep 0.1; done
grep -q ready "$work.log" || { cat "$work.log"; exit 1; }
adb reverse tcp:$port tcp:$port >/dev/null
adb push "$work/installed/files" $at/work/media/ >/dev/null
args=""
if [ -n "$real" ]; then
    for f in base_48037dc70b0ecab2 addon_48037dc70b0ecab2 quest_items.bin; do adb push "$real/$f" $at/real/ >/dev/null; done
    args="$at/real"
    adb shell "mount -t tmpfs -o size=2560k tmpfs $at/small" 2>/dev/null && args="$args $at/small" || echo "no root: the full-disk test is only half run"
fi
adb shell "cd $at && EVR_LOG_STDERR=1 ./cdn_test http://127.0.0.1:$port $at/work $at/libs $args 2>$at/log; echo exit=\$?" | tee "$work.out"
adb pull $at/log "$work.device.log" >/dev/null
grep -q '^exit=0' "$work.out"
