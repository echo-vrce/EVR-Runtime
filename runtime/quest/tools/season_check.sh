#!/bin/bash
# season_check.sh: does the Christmas (season) lobby survive our runtime? (lane B13, 2026-12-20)
#
# Run it ON THE BUILD MACHINE (the one with adb and the headset), after every runtime build is installed:
#   bash season_check.sh [seconds=45] [switch files, comma-separated, or none, or stageA] [recorder file]
# It makes ONE unworn launch of com.readyatdawn.afk with NO switch file in the EVR folder (or exactly the files you
# name, for a control), force-stops it after <seconds>, then COUNTS
# What "no switch file" measures changed on 2026-12-21 (game/switches.h): the runtime's DEFAULT, i.e. the nine
# features resources, createjoin, cosmetics, wording, updates, earlyquit, social, friends, regions at stage B (what a
# stranger installs). `stageA` as the second argument puts the nine evr-look- files there instead: every feature
# at stage A, as "no switch file" meant before. Clearing evr-on-* therefore no longer means stage A. the base app's lines that contain xmas / Xmas /
# XMAS for that game pid. Pass = more than 0 (exit 0); fail = 0 (exit 1); no launch = exit 2.
#
# Where it counts: the standing logcat recorder's file (default ~/evrq/out/logcat-afk-second.txt; third argument to
# override) when present, AND an in-memory stream count of its own (adb logcat from launch time, through awk, numbers
# only) so it works without the recorder. The verdict uses the recorder's count when the file exists, else the stream.
# It also counts Ducky's season verdict lines ("SEASON: refused", "SEASON: ... added") for the diagnosis.
#
# Safety (the headset log and the app's config carry the owner's password): it prints NO log line, only counts; it
# never reads config.json. It removes every evr-on-*/evr-nohook-*/evr-disable file before the launch and after the
# force-stop, so put back any standing file you need. Every launch logs the owner's account in: keep it short.
#
# Why it exists: an inline hook on CResourceManager::AddPackage (libr15+0x2543238) made Ducky's season mount refuse
# (it checks that function's first code word), and the lobby silently lost its season (features/resources/README.md,
# "Why our AddPackage hook turned the Christmas lobby off").
set -u
SECS="${1:-45}"; FILES="${2:-none}"; REC="${3:-$HOME/evrq/out/logcat-afk-second.txt}"
P=com.readyatdawn.afk
E=/sdcard/Android/media/$P/files/EVR
CLEAN="rm -f $E/evr-disable $E/evr-nohook-* $E/evr-on-* $E/evr-off-* $E/evr-look-* $E/evr-observe-* $E/evr-test-*"
TMP=$(mktemp -d)
adb devices < /dev/null | grep -qE "[[:space:]]device$" || { echo "season_check: no headset in 'device' state"; exit 2; }
adb shell am force-stop $P < /dev/null
echo "season_check: runtime md5 on headset $(adb shell md5sum $E/evr-runtime.so < /dev/null | cut -c1-32)"
adb shell "$CLEAN" < /dev/null
# Since 2026-12-21 (game/switches.h) an empty folder means the NINE default features at stage B, not stage A. The word
# `stageA` stands for the nine evr-look- files: every feature at stage A, as "no switch file" meant before
# (`stageA,evr-on-packages` combines). The list is game/switches.h's default-B rows.
case ",$FILES," in *,stageA,*)
  N9=evr-look-resources,evr-look-createjoin,evr-look-cosmetics,evr-look-wording,evr-look-updates
  N9=$N9,evr-look-earlyquit,evr-look-social,evr-look-friends,evr-look-regions
  FILES=$(echo ",$FILES," | sed "s/,stageA,/,$N9,/; s/^,//; s/,\$//");;
esac
if [ "$FILES" != none ]; then
  for f in $(echo "$FILES" | tr ',' ' '); do adb shell touch "$E/$f" < /dev/null; done
fi
echo "season_check: files in EVR folder: $(adb shell ls $E < /dev/null | tr '\n' ' ')"
# Stream counts per pid (numbers only; the lines themselves never leave awk).
adb logcat -v brief -T 1 < /dev/null 2>/dev/null > >(awk '
  { if (match($0, /\( *[0-9]+\)/)) { p = substr($0, RSTART+1, RLENGTH-2); gsub(/ /, "", p) } else next
    if ($0 ~ /[Xx]mas|XMAS/) x[p]++
    if ($0 ~ /SEASON: refused/) r[p]++
    if ($0 ~ /SEASON: .* added/) a[p]++
    if (match($0, /\[EVR\] hooks [0-9]+\/[0-9]+ installed/)) h[p] = substr($0, RSTART + 6, RLENGTH - 6)
    if ($0 ~ /\[EVR\] hook AddPackage ok/) k[p] = "installed"
    if ($0 ~ /\[EVR\] hook AddPackage (not installed|skipped)/) k[p] = "not installed" }
  END { for (p in x) print "x", p, x[p]; for (p in r) print "r", p, r[p]; for (p in a) print "a", p, a[p]
        for (p in h) print "h", p, h[p]; for (p in k) print "k", p, k[p] }' > "$TMP/cnt") &
KPID=$!
adb shell input keyevent KEYCODE_WAKEUP < /dev/null
adb shell am broadcast -a com.oculus.vrpowermanager.prox_close < /dev/null > /dev/null
adb shell wm dismiss-keyguard < /dev/null
sleep 2
adb shell am start -n $P/com.oculus.gles3jni.MainActivity < /dev/null > /dev/null
sleep "$SECS"
PID=$(adb shell pidof $P < /dev/null | tr -d '\r')
adb shell am force-stop $P < /dev/null
sleep 3
kill $KPID 2>/dev/null
adb shell "$CLEAN" < /dev/null
adb shell am broadcast -a com.oculus.vrpowermanager.automation_disable < /dev/null > /dev/null
sleep 1
echo "season_check: game pid after ${SECS} s '$PID'; after force-stop '$(adb shell pidof $P < /dev/null | tr -d '\r')'"
[ -n "$PID" ] || { echo "season_check: the game was not running at ${SECS} s: no verdict"; rm -rf "$TMP"; exit 2; }
sx=$(awk -v p="$PID" '$1 == "x" && $2 == p { print $3 }' "$TMP/cnt"); sx=${sx:-0}
sr=$(awk -v p="$PID" '$1 == "r" && $2 == p { print $3 }' "$TMP/cnt"); sr=${sr:-0}
sa=$(awk -v p="$PID" '$1 == "a" && $2 == p { print $3 }' "$TMP/cnt"); sa=${sa:-0}
echo "season_check: stream counts for pid $PID: xmas $sx, 'SEASON: refused' $sr, 'SEASON: ... added' $sa"
echo "season_check: our tag: $(awk -v p="$PID" '$1 == "h" && $2 == p { $1 = ""; $2 = ""; print }' "$TMP/cnt" | sed 's/^ *//'); hook AddPackage $(awk -v p="$PID" '$1 == "k" && $2 == p { $1 = ""; $2 = ""; print }' "$TMP/cnt" | sed 's/^ *//')"
N=$sx; SRC=stream
if [ -f "$REC" ]; then
  rx=$(grep -E "\( *$PID\)" "$REC" | grep -cE "[Xx]mas|XMAS")
  rr=$(grep -E "\( *$PID\)" "$REC" | grep -cE "SEASON: refused")
  ra=$(grep -E "\( *$PID\)" "$REC" | grep -cE "SEASON: .* added")
  echo "season_check: recorder counts for pid $PID: xmas $rx, 'SEASON: refused' $rr, 'SEASON: ... added' $ra"
  N=$rx; SRC=recorder
else
  echo "season_check: no recorder file at $REC: verdict from the stream count"
fi
rm -rf "$TMP"
if [ "$N" -gt 0 ]; then echo "season_check: PASS ($SRC xmas count $N > 0)"; exit 0; fi
echo "season_check: FAIL ($SRC xmas count 0: the season lobby did not come up)"; exit 1
