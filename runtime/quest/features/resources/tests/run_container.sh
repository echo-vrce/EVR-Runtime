#!/bin/bash
# The resources feature in an arm64 Linux container (README.md has the docker command and the pinned image).
# /src = the repo (read-only is fine), /b = a build volume. No downloads: the tests use no framework.
#   1. builds the feature as a static library with -Wall -Wextra and counts warnings; links a probe .so calling
#      Install with --no-undefined;
#   2. builds the stand-ins (libstandin_r15.so: the callback, Ducky-shaped stub and slot; libassetpatch.so) and
#      test_resources, and runs it;
#   3. positive control: the same test over a copy of resources_core.cpp whose larger-buffer allocation is plain
#      malloc must FAIL, in exactly one case (the allocator case);
#   4. the same test under ThreadSanitizer (reported, informational).
set -u
uname -m; gcc --version | head -1
cd /src || exit 1
Q=runtime/quest; F=$Q/features/resources; T=$F/tests
O=/b/r1; rm -rf $O; mkdir -p $O/lib $O/ap $O/mut
CXX="g++ -std=c++17 -O2 -Wall -Wextra -fPIC -I$Q -Iruntime/include"

echo "=== 1. static library"
: > $O/warn.txt
for s in resources_core resources_quest packages_quest; do
  $CXX -c $F/$s.cpp -o $O/lib/$s.o 2>> $O/warn.txt || { cat $O/warn.txt; exit 1; }
done
$CXX -c $Q/log/log.cpp -o $O/lib/log.o || exit 1
echo "feature warnings: $(grep -c 'warning:' $O/warn.txt)"; cat $O/warn.txt
ar rcs $O/libevr_quest_resources.a $O/lib/resources_core.o $O/lib/resources_quest.o $O/lib/packages_quest.o
ar rcs $O/libevr_quest_core_log.a $O/lib/log.o
ls -l $O/libevr_quest_resources.a
printf '%s\n' '#include "features/resources/resources_quest.h"' \
  'extern "C" int probe(void* h, unsigned long long b) { return evr::quest::resources::Install(h, b, "/nonexistent", "x"); }' \
  > $O/probe.cpp
$CXX -shared -o $O/probe.so $O/probe.cpp -L$O -levr_quest_resources -levr_quest_core_log -Wl,--no-undefined -pthread -ldl \
  && echo "probe.so links with --no-undefined: yes" || { echo "probe.so link FAILED"; exit 1; }

echo "=== 2. stand-ins and test"
g++ -std=c++17 -O2 -fPIC -shared -Wl,-soname,libstandin_r15.so -o $O/libstandin_r15.so $T/standin_r15.S $T/standin_r15.cpp -ldl \
  || exit 1
g++ -std=c++17 -O2 -fPIC -shared -o $O/ap/libassetpatch.so $T/standin_assetpatch.cpp -L$O -lstandin_r15 || exit 1
objdump -d $O/libstandin_r15.so | grep -A5 '<standin_stub>:' | head -6
TB="g++ -std=c++17 -O2 -Wall -Wextra -I$Q -Iruntime/include -pthread"
$TB -o $O/test_resources $T/test_resources.cpp $F/resources_core.cpp $F/packages_quest.cpp $F/resources_quest.cpp $Q/log/log.cpp \
  -L$O -lstandin_r15 -Wl,-rpath,$O -ldl 2> $O/test_warn.txt || { cat $O/test_warn.txt; exit 1; }
echo "test build warnings: $(grep -c 'warning:' $O/test_warn.txt)"
LD_LIBRARY_PATH=$O/ap:$O $O/test_resources $O/ap > $O/test.out 2> $O/test.err; r=$?
cat $O/test.out; echo "test_resources exit=$r (stderr lines: $(wc -l < $O/test.err))"

echo "=== 3. positive control (planted bug: plain malloc for the larger buffer)"
sed 's|^\(.*\)void\* fresh = reinterpret_cast<AllocAlignedFn>(fn)(a, align, n);  // PLANT-SITE.*$|\1void* fresh = ::malloc(n); (void)fn;  // PLANTED|' \
  $F/resources_core.cpp | sed 's|^#include <atomic>$|#include <atomic>\n#include <cstdlib>|' > $O/mut/resources_core.cpp
echo "planted lines: $(grep -c 'PLANTED' $O/mut/resources_core.cpp)"
$TB -I$F -o $O/test_mut $T/test_resources.cpp $O/mut/resources_core.cpp $F/packages_quest.cpp $F/resources_quest.cpp $Q/log/log.cpp \
  -L$O -lstandin_r15 -Wl,-rpath,$O -ldl 2> /dev/null || { echo "mutant build FAILED"; exit 1; }
LD_LIBRARY_PATH=$O/ap:$O $O/test_mut $O/ap > $O/mut.out 2> $O/mut.err; m=$?
echo "mutant exit=$m, failed cases: $(grep -c '^FAIL' $O/mut.out)"; grep '^FAIL' $O/mut.out; grep -m1 'FreeAligned' $O/mut.err

echo "=== 4. ThreadSanitizer (informational)"
g++ -std=c++17 -O1 -g -fsanitize=thread -I$Q -Iruntime/include -pthread -o $O/test_tsan $T/test_resources.cpp \
  $F/resources_core.cpp $F/packages_quest.cpp $F/resources_quest.cpp $Q/log/log.cpp -L$O -lstandin_r15 -Wl,-rpath,$O -ldl 2> $O/tsan_build.txt \
  && { LD_LIBRARY_PATH=$O/ap:$O $O/test_tsan $O/ap > $O/tsan.out 2> $O/tsan.err; echo "tsan exit=$?"; tail -2 $O/tsan.out;
       echo "tsan warnings: $(grep -c 'WARNING: ThreadSanitizer' $O/tsan.err)"; head -c 600 $O/tsan.err; } \
  || { echo "tsan build failed"; head -5 $O/tsan_build.txt; }

[ $r -eq 0 ] && [ $m -ne 0 ] && [ "$(grep -c '^FAIL' $O/mut.out)" = 1 ] && echo "ALL OK"
