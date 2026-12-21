#!/bin/bash
# The UPDATES feature in an arm64 Linux container (README.md has the docker command and the pinned image).
# /src = the repo (read-only), /b = a build volume, $EVR_U1_LEVELS = the four real Quest mnu_master_lowspec tables.
# Fetches googletest pinned by sha256 (the pin of features/wording/tests/run_container.sh), then:
#   1. compiles updates_quest.cpp with -Wall -Wextra; links a shared object calling Install against the real
#      resources registry (features/resources) with --no-undefined;
#   2. builds and runs the PC test runtime/tests/updates/test_updates.cpp UNCHANGED;
#   3. builds and runs test_updates_quest (stand-in registry and loader, real Quest tables);
#   4. positive control: updates_quest.cpp with stage A serving its level edits must FAIL the Quest test.
set -u
uname -m; gcc --version | head -1
D=/b/deps; mkdir -p $D/src
fetch() { # file url sha256
  [ -s "$D/$1" ] || curl -fsSL -o "$D/$1" "$2" || { echo "FETCH FAILED $2"; return 1; }
  echo "$3  $D/$1" | sha256sum -c --quiet || { echo "HASH MISMATCH $1"; return 1; }
  n=${1%%.tar*}; [ -d "$D/src/$n" ] || { mkdir -p "$D/src/$n" && tar -xf "$D/$1" -C "$D/src/$n" --strip-components=1; }
}
fetch googletest-1.15.2.tar.gz https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz \
  7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926 || exit 1
G=$D/src/googletest-1.15.2/googletest
O=/b/obj; mkdir -p $O/u
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
cd /src || exit 1
Q=runtime/quest; F=$Q/features/updates; R=$Q/features/resources
CXX="g++ -std=c++17 -O2 -Wall -Wextra -fPIC -I$Q -Iruntime/include -Iruntime/src"
echo "=== 1. compile + link"
for s in log/log; do $CXX -c $Q/$s.cpp -o $O/u/$(basename $s).o || exit 1; done
for s in resources_core resources_quest packages_quest; do $CXX -c $R/$s.cpp -o $O/u/$s.o 2>/dev/null || exit 1; done
$CXX -c $F/updates_quest.cpp -o $O/u/updates_quest.o 2> /b/u_warn.txt || { cat /b/u_warn.txt; exit 1; }
echo "updates_quest.cpp warnings: $(grep -c 'warning:' /b/u_warn.txt)"; cat /b/u_warn.txt
printf '%s\n' '#include "features/updates/updates_quest.h"' \
  'extern "C" int probe() { evr::quest::updates::OnFrame(); return evr::quest::updates::Install("/nonexistent"); }' > /b/uprobe.cpp
$CXX -shared -o /b/uprobe.so /b/uprobe.cpp $O/u/*.o -Wl,--no-undefined -pthread -ldl \
  && echo "uprobe.so links with --no-undefined: yes" || { echo "uprobe.so link FAILED"; exit 1; }
T="g++ -std=c++17 -O2 -Wall -Wextra -Iruntime/src -Iruntime/include -I$Q -I$G/include -pthread"
echo "=== 2. PC test, unchanged"
$T -o /b/test_updates runtime/tests/updates/test_updates.cpp $O/gtest-all.o $O/gtest_main.o || exit 1
/b/test_updates 2>&1 | tail -3; r1=${PIPESTATUS[0]}; echo "test_updates exit=$r1"
echo "=== 3. Quest test (levels in $EVR_U1_LEVELS: $(ls $EVR_U1_LEVELS | wc -l) files)"
$T -o /b/test_updates_quest $F/tests/test_updates_quest.cpp $F/updates_quest.cpp $Q/log/log.cpp \
  $O/gtest-all.o $O/gtest_main.o -ldl 2> /b/ut_warn.txt || { cat /b/ut_warn.txt; exit 1; }
/b/test_updates_quest > /b/uq.out 2>&1; r2=$?
grep -E '^\[  (PASSED|FAILED) ' /b/uq.out; grep -c '^\[ *OK \]' /b/uq.out | sed 's/^/OK lines: /'
echo "test_updates_quest exit=$r2"
echo "=== 4. positive control (planted bug: stage A serves the level edits)"
M=/b/umut; mkdir -p $M
sed 's/if (g_stage.load() < 2) {/if (g_stage.load() < 1) {/' $F/updates_quest.cpp > $M/updates_quest.cpp
echo "planted lines: $(grep -c 'g_stage.load() < 1' $M/updates_quest.cpp)"
$T -o /b/test_umut $F/tests/test_updates_quest.cpp $M/updates_quest.cpp $Q/log/log.cpp $O/gtest-all.o $O/gtest_main.o -ldl 2>/dev/null || exit 1
/b/test_umut > /b/umut.out 2>&1; m=$?
echo "mutated test exit=$m, failed tests: $(grep '^\[  FAILED  \] Updates' /b/umut.out | sort -u | wc -l)"
grep '^\[  FAILED  \] Updates' /b/umut.out | sort -u
[ $r1 -eq 0 ] && [ $r2 -eq 0 ] && [ $m -ne 0 ] && echo "UPDATES ALL OK"
