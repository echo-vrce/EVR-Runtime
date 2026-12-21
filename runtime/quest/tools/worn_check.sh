#!/bin/bash
# worn_check.sh: is a WORN round's audio verdict clean? (lane B15, 2026-12-20). Runs ON the build machine, after a worn
# round, over the standing recorder's file. COUNTS ONLY: never prints a log line's text.
#   bash worn_check.sh <game pid> [recorder file]
# For that pid's time span it reports: headset removals (DonController "doff" lines, system-wide), the longest gap
# between the app's VrApi lines (the app out of VR focus), audio-stream open lines in total and in the busiest 20 s,
# the base app's "Loading level" count, Ducky's TACFX_NFAB (smoke volume) lines, and our hook-count line.
# Verdict: CONFOUNDED when the headset came off inside the round or the app left VR focus for more than 20 s, or the
# audio-stream opens exceed 60 in any 20 s (MEASURED: round m1 2026-12-20, pid 3639, had a doff at 17:53:58 and a don
# at 17:56:27 local, a 188 s VrApi gap and 380 opens per 20 s; rounds m2 and r1-r4 had none and peaked at 10):
# then a "no sound" report from that round does not point at our runtime.
P="$1"; F="${2:-$HOME/evrq/out/logcat-afk-second.txt}"
[ -n "$P" ] || { echo "usage: worn_check.sh <game pid> [recorder file]"; exit 2; }
grep -E "\( *$P\)" "$F" > /tmp/wcheck.$$
[ -s /tmp/wcheck.$$ ] || { echo "wcheck: no line for pid $P"; rm -f /tmp/wcheck.$$; exit 2; }
D=$(head -1 /tmp/wcheck.$$ | awk '{print $1}'); A=$(head -1 /tmp/wcheck.$$ | awk '{print $2}'); B=$(tail -1 /tmp/wcheck.$$ | awk '{print $2}')
doff=$(awk -v d="$D" -v a="$A" -v b="$B" '$1 == d && $2 >= a && $2 <= b' "$F" | grep -F DonController | grep -ciF doff)
don=$(awk -v d="$D" -v a="$A" -v b="$B" '$1 == d && $2 >= a && $2 <= b' "$F" | grep -F DonController | grep -viF doff | grep -ciF don)
gap=$(grep -E ' [VDIWEF]/VrApi *\(' /tmp/wcheck.$$ | awk '{ split($2, t, ":"); s = t[1] * 3600 + t[2] * 60 + t[3]; if (p && s - p > g) g = s - p; p = s } END { printf "%d", g }')
asb=$(grep -c 'AudioStreamBuilder' /tmp/wcheck.$$)
peak=$(grep 'AudioStreamBuilder' /tmp/wcheck.$$ | awk '{ t = substr($2, 1, 6) int(substr($2, 7, 2) / 20); c[t]++ } END { m = 0; for (t in c) if (c[t] > m) m = c[t]; print m }')
lvl=$(grep -c 'Loading level' /tmp/wcheck.$$)
nfab=$(grep -cE 'EchoQuestCombat *\( *[0-9]+\): TACFX_NFAB' /tmp/wcheck.$$)
hooks=$(grep -oE '\[EVR\] hooks [0-9]+/[0-9]+ installed|\[EVR\] runtime disabled[a-z ]*|disabled by [a-z-]+' /tmp/wcheck.$$ | head -2 | tr '\n' ';')
rm -f /tmp/wcheck.$$
echo "wcheck pid $P $D $A..$B: doff $doff don $don; longest VrApi gap ${gap}s; audio-stream opens $asb (peak $peak per 20 s); Loading level $lvl; TACFX_NFAB $nfab; ours: ${hooks:-none}"
if [ "$doff" -gt 0 ] || [ "$gap" -gt 20 ] || [ "$peak" -gt 60 ]; then echo "wcheck: CONFOUNDED (headset off or out of VR focus inside the round)"; exit 1; fi
echo "wcheck: CLEAN (no removal, no focus gap, no audio-stream churn)"; exit 0
