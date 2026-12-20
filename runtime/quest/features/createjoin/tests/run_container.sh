#!/bin/bash
# The create/join feature in an arm64 Linux container (README.md has the docker command). Same conventions as
# features/updates/tests/run_container.sh (run that first in the same /b volume: it fetches googletest):
#   1. compiles createjoin_quest.cpp with -Wall -Wextra; links a probe .so against the real resources registry,
#      --no-undefined;
#   2. builds and runs test_createjoin_quest (stand-in registry, the real Quest tables in $EVR_U1_LEVELS);
#   3. positive control: createjoin_quest.cpp registering for the PC level name must FAIL.
# (The PC has no platform-free test for create/join: runtime/tests/menu holds test_wording.cpp only.)
set -u
G=/b/deps/src/googletest-1.15.2/googletest
O=/b/obj; mkdir -p $O/c
[ -f $O/gtest_main.o ] || { echo "run features/updates/tests/run_container.sh first (googletest)"; exit 1; }
cd /src || exit 1
Q=runtime/quest; F=$Q/features/createjoin; R=$Q/features/resources
CXX="g++ -std=c++17 -O2 -Wall -Wextra -fPIC -I$Q -Iruntime/include -Iruntime/src"
echo "=== 1. compile + link"
$CXX -c $Q/log/log.cpp -o $O/c/log.o || exit 1
for s in resources_core resources_quest packages_quest; do $CXX -c $R/$s.cpp -o $O/c/$s.o 2>/dev/null || exit 1; done
$CXX -c $F/createjoin_quest.cpp -o $O/c/createjoin_quest.o 2> /b/c_warn.txt || { cat /b/c_warn.txt; exit 1; }
echo "createjoin_quest.cpp warnings: $(grep -c 'warning:' /b/c_warn.txt)"; cat /b/c_warn.txt
printf '%s\n' '#include "features/createjoin/createjoin_quest.h"' \
  'extern "C" int probe() { return evr::quest::createjoin::Install("/nonexistent"); }' > /b/cprobe.cpp
$CXX -shared -o /b/cprobe.so /b/cprobe.cpp $O/c/*.o -Wl,--no-undefined -pthread -ldl \
  && echo "cprobe.so links with --no-undefined: yes" || { echo "cprobe.so link FAILED"; exit 1; }
T="g++ -std=c++17 -O2 -Wall -Wextra -Iruntime/src -Iruntime/include -I$Q -I$G/include -pthread"
echo "=== 2. Quest test"
$T -o /b/test_cj $F/tests/test_createjoin_quest.cpp $F/createjoin_quest.cpp $Q/log/log.cpp \
  $O/gtest-all.o $O/gtest_main.o 2> /b/ct_warn.txt || { cat /b/ct_warn.txt; exit 1; }
/b/test_cj > /b/cj.out 2>&1; r=$?
grep -E '^\[  (PASSED|FAILED) ' /b/cj.out; echo "test_createjoin_quest exit=$r"
echo "=== 3. positive control (planted bug: registered for the PC level mnu_master)"
M=/b/cmut; mkdir -p $M
sed 's/kPageType, kQuestLevel,/kPageType, 0xAC360E41E4EDE056ULL,/' $F/createjoin_quest.cpp > $M/createjoin_quest.cpp
echo "planted lines: $(grep -c 'kPageType, 0xAC360E41E4EDE056ULL' $M/createjoin_quest.cpp)"
$T -I$F -o /b/test_cmut $F/tests/test_createjoin_quest.cpp $M/createjoin_quest.cpp $Q/log/log.cpp $O/gtest-all.o $O/gtest_main.o 2>/dev/null || exit 1
/b/test_cmut > /b/cmut.out 2>&1; m=$?
echo "mutated test exit=$m, failed tests: $(grep '^\[  FAILED  \] CreateJoin' /b/cmut.out | sort -u | wc -l)"
grep '^\[  FAILED  \] CreateJoin' /b/cmut.out | sort -u
[ $r -eq 0 ] && [ $m -ne 0 ] && echo "CREATEJOIN ALL OK"
