#!/bin/bash
# The STATION feature's tests (stages A and B) in an arm64 Linux container with NO network (README.md, "Tests").
# /src = the repo (read-only), /b = a build volume holding deps/googletest-1.15.2.tar.gz (sha256-checked here).
set -u
uname -m; gcc --version | head -1
D=/b/deps; mkdir -p $D/src /b/obj
[ -d /seed ] && cp -n /seed/deps/*.tar* $D/ 2>/dev/null
unpack() { # file sha256
  echo "$2  $D/$1" | sha256sum -c --quiet || { echo "HASH MISMATCH $1"; return 1; }
  n=${1%%.tar*}; [ -d "$D/src/$n" ] || { mkdir -p "$D/src/$n" && tar -xf "$D/$1" -C "$D/src/$n" --strip-components=1; }
}
unpack googletest-1.15.2.tar.gz 7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926 || exit 1
cd /src || exit 1
G=$D/src/googletest-1.15.2/googletest; O=/b/obj
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
GT="$O/gtest-all.o $O/gtest_main.o"
F=runtime/quest/features/station
Q="g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iruntime/quest -Iruntime/include -Iruntime/src -I$G/include -pthread"
RC=0
echo "=== test_station_core (ours from his, mirror, range, pins, lines, budget)"
$Q -o /b/test_station_core $F/tests/test_station_core.cpp $F/station_core.cpp $GT || exit 1
/b/test_station_core 2>&1 | grep -E "^\[  (PASSED|FAILED) |FAILED  \]|tests? ran"; e=${PIPESTATUS[0]}
echo "test_station_core exit=$e"; [ $e -eq 0 ] || RC=1
echo "=== test_station_standin (fake station lib image + fake re33_ec_page, real guard; stage A and stage B)"
$Q -o /b/test_station_standin $F/tests/test_station_standin.cpp $F/station_core.cpp $F/station_quest.cpp \
  runtime/quest/log/log.cpp $GT -ldl || exit 1
/b/test_station_standin 2>&1 | grep -vE "^\[ +(RUN|OK) "; e=${PIPESTATUS[0]}
echo "test_station_standin exit=$e"; [ $e -eq 0 ] || RC=1
# Planted bugs: each a copy in /b/plant/<name>, built into the stand-in suite (which holds every stage B rule's test);
# each must fail exactly ONE test, the named one.
plant() { # name file sed-expr expected-test
  P=/b/plant/$1; mkdir -p $P; cp $F/station_core.cpp $F/station_quest.cpp $P/
  sed -i "$3" $P/$2
  cmp -s $F/$2 $P/$2 && { echo "PLANT $1 DID NOT APPLY"; RC=1; return; }
  $Q -o $P/t $F/tests/test_station_standin.cpp $P/station_core.cpp $P/station_quest.cpp runtime/quest/log/log.cpp \
    $GT -ldl || { RC=1; return; }
  $P/t > $P/out 2>&1; e=$?
  names=$(grep -E "^\[  FAILED  \] StationStandin\.[A-Za-z]+ \(" $P/out | sed 's/^\[  FAILED  \] //; s/ (.*//' | sort -u)
  nf=$(printf '%s\n' "$names" | grep -c .)
  echo "plant $1: exit=$e failed=$nf [$names] (expected 1 [StationStandin.$4])"
  [ $e -ne 0 ] && [ "$nf" = 1 ] && [ "$names" = "StationStandin.$4" ] || RC=1
}
echo "=== planted bugs"
plant floor station_core.cpp 's/return n > 0 ? static_cast<uint8_t>(n - 1) : 0;/return n > 1 ? static_cast<uint8_t>(n - 1) : n;/' CountsAreHisMinusOneFloorZero
plant mirrorbytes station_quest.cpp 's/for (size_t i = 0; i < kPageSize; ++i) {/for (size_t i = 0; i < P::kCellsInPage + 3; ++i) {/' EveryOtherByteIsHis
plant recheck station_quest.cpp 's/if (slow \&\& !PinsOkNow()) {/if (false \&\& !PinsOkNow()) {/' StandDownOnPinMismatchRestores
plant range station_quest.cpp 's/if (!SaneCounts(n)) {/if (false \&\& !SaneCounts(n)) {/' InsaneNNotArmed
plant follow station_quest.cpp 's/        if (__atomic_load_n(/        if (!g_armed \&\& __atomic_load_n(/' MirrorFollowsHisChangeWithinOnePass
# lane ST2: the redraw poke and the lib moving
plant freeze station_quest.cpp 's/            cells\[g_pokeK\] = g_pokeOrig;  \/\/ frozen/            (void)0;  \/\/ frozen/' PokeFreezesTheMirror
plant timeout station_quest.cpp 's/if (NowNs() - g_pokeAt >= kPokeTimeoutMs \* 1000000ull) {/if (false) {/' UnansweredPokeIsPutBack
plant downputback station_quest.cpp 's/^    PutBackPoke("standing down");$/    (void)0;/' StandDownPutsBackAPendingPoke
plant cap station_quest.cpp 's/if (g_pokes >= kMaxPokes) {/if (false) {/' PokesAreBounded
plant freshcopy station_quest.cpp 's/if ((cur == g_page || cur == 0) \&\& GuardedStore64/if ((cur == g_page) \&\& GuardedStore64/' FreshCopyAtTheSameAddressIsRepointed
plant pinsagain station_quest.cpp 's/^    if (g_pins == 1) g_pins = 0;$/    (void)0;/' LibLoadedElsewhereChecksPinsAgain
plant stalebase station_quest.cpp 's/^    g_base = now;$/    g_base = now ? now : g_base;/' LibUnloadedDisarmsWithoutWriting
echo "=== static library (arm64 Linux)"
mkdir -p /b/lib_st && cd /b/lib_st && rm -f *.o
for f in station_core station_quest; do
  g++ -std=c++17 -O2 -Wall -Wextra -Werror -fPIC -I/src/runtime/quest -I/src/runtime/include -I/src/runtime/src \
    -c /src/$F/$f.cpp -o $f.o || exit 1
done
ar rcs libevr_station_quest.a station_core.o station_quest.o && ls -l libevr_station_quest.a
[ $RC -eq 0 ] && echo "STATION ALL OK" || echo "STATION FAILED"
