#!/bin/bash
# The wording feature in an arm64 Linux container (README.md has the docker command and the pinned image).
# /src = the repo (read-only is fine), /b = a build volume. Fetches googletest pinned by sha256 (the same pin as
# features/cosmetics/tests/run_container.sh), then:
#   1. compiles wording_quest.cpp with -Wall -Wextra and links a shared object that calls Install with --no-undefined;
#   2. builds and runs the PC test runtime/tests/menu/test_wording.cpp UNCHANGED (the table is shared);
#   3. builds and runs test_wording_quest (what SetText is handed, stage B on and off);
#   4. positive control: the Quest test against a wording_logic.h whose stage B never replaces must FAIL.
set -u
uname -m; gcc --version | head -1
D=/b/deps; mkdir -p $D/src
fetch() { # file url sha256
  [ -s "$D/$1" ] || curl -fsSL -o "$D/$1" "$2" || { echo "FETCH FAILED $2"; return 1; }
  echo "$3  $D/$1" | sha256sum -c --quiet || { echo "HASH MISMATCH $1"; rm -f "$D/$1"; return 1; }
  n=${1%%.tar*}; [ -d "$D/src/$n" ] || { mkdir -p "$D/src/$n" && tar -xf "$D/$1" -C "$D/src/$n" --strip-components=1; }
}
fetch googletest-1.15.2.tar.gz https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz \
  7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926 || exit 1
G=$D/src/googletest-1.15.2/googletest
O=/b/obj; mkdir -p $O/w
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
cd /src || exit 1
Q=runtime/quest; F=$Q/features/wording
CXX="g++ -std=c++17 -O2 -Wall -Wextra -fPIC -I$Q -Iruntime/src -Iruntime/include"
echo "=== 1. compile + link"
# Lane B8: SetText hands every text to features/updates first (FilterText), so the probe links updates and the
# resources registry it registers with.
for s in hook/arm64_reloc hook/hook hook/import_hook module/module log/log features/updates/updates_quest \
         features/resources/resources_core features/resources/resources_quest features/resources/packages_quest \
         features/regions/guild_hint; do
  $CXX -c $Q/$s.cpp -o $O/w/$(basename $s).o || exit 1
done
$CXX -c $F/wording_quest.cpp -o $O/w/wording_quest.o 2> /b/w_warn.txt || { cat /b/w_warn.txt; exit 1; }
echo "wording_quest.cpp warnings: $(grep -c 'warning:' /b/w_warn.txt)"; cat /b/w_warn.txt
echo '#include "features/wording/wording_quest.h"
extern "C" int probe(void* h, unsigned long long b) { return evr::quest::wording::Install(h, b, "/nonexistent"); }' \
  > /b/wprobe.cpp
$CXX -shared -o /b/wprobe.so /b/wprobe.cpp $O/w/*.o -Wl,--no-undefined -pthread -ldl \
  && echo "wprobe.so links with --no-undefined: yes" || { echo "wprobe.so link FAILED"; exit 1; }
T="g++ -std=c++17 -O2 -Wall -Wextra -Iruntime/src -I$Q -I$G/include -pthread"
echo "=== 2. PC test, unchanged"
$T -o /b/test_wording runtime/tests/menu/test_wording.cpp $O/gtest-all.o $O/gtest_main.o || exit 1
/b/test_wording 2>&1 | tail -3; r1=${PIPESTATUS[0]}; echo "test_wording exit=$r1"
echo "=== 3. Quest test"
$T -o /b/test_wording_quest $F/tests/test_wording_quest.cpp $O/gtest-all.o $O/gtest_main.o || exit 1
/b/test_wording_quest 2>&1 | tail -3; r2=${PIPESTATUS[0]}; echo "test_wording_quest exit=$r2"
echo "=== 4. positive control (planted bug: stage B never replaces)"
M=/b/wmut/features/wording; mkdir -p $M
sed 's/return (stageB \&\& r != nullptr) ? r : text;/return text;/' $F/wording_logic.h > $M/wording_logic.h
echo "planted lines: $(grep -c '^    return text;' $M/wording_logic.h)"
g++ -std=c++17 -O2 -I/b/wmut -Iruntime/src -I$Q -I$G/include -pthread -o /b/test_wmut $F/tests/test_wording_quest.cpp $O/gtest-all.o $O/gtest_main.o 2>/dev/null || exit 1
/b/test_wmut > /b/wmut.out 2>&1; m=$?
echo "mutated test exit=$m, failed tests: $(grep -c '^\[  FAILED  \] WordingQuest' /b/wmut.out)"
grep '^\[  FAILED  \] WordingQuest' /b/wmut.out | sort -u
[ $r1 -eq 0 ] && [ $r2 -eq 0 ] && [ $m -ne 0 ] && echo "ALL OK"
