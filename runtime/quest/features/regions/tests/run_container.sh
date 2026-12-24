#!/bin/bash
# The REGIONS feature's tests in an arm64 Linux container with NO network (README.md, "Tests"). Run it in the same
# /b volume right after features/invite/tests/run_container.sh: it reuses that script's googletest objects and the
# sha256-checked nlohmann/json sources under /b/deps.
#   1. the PC's tests runtime/tests/menu/test_region_labels.cpp + test_guild_row.cpp, UNCHANGED;
#   2. test_regions + test_guild_row_quest (reply reading, the REAL Quest table through the transform, gates, the
#      GUILD row against a stand-in of the canvas calls, requests against a stand-in Atlas transport);
#   3. planted bugs: (a) lane U2's (Atlas's regions sorted worst ping first): tests must fail; (b) lane U3's (the
#      right arrow steps left): EXACTLY ONE test must fail;
#   4. the sources as a static library, -Wall -Wextra -Werror -fPIC.
set -u
G=/b/deps/src/googletest-1.15.2/googletest; J=/b/deps/src/json-3.11.3/include; O=/b/obj
[ -f $O/gtest_main.o ] && [ -d $J ] || { echo "run features/invite/tests/run_container.sh first in this /b"; exit 1; }
GT="$O/gtest-all.o $O/gtest_main.o"
cd /src || exit 1
F=runtime/quest/features/regions
Q="g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iruntime/quest -Iruntime/include -Iruntime/src -I$J -I$G/include -pthread"
show() { grep -E "^\[  (PASSED|FAILED) |FAILED  \]|Failure|Expected|Which is"; }
echo "=== 1. PC tests runtime/tests/menu/test_region_labels.cpp + test_guild_row.cpp (unchanged)"
g++ -std=c++17 -O2 -Iruntime/src -Iruntime/include -I$J -I$G/include -pthread -o /b/test_menu_pc \
  runtime/tests/menu/test_region_labels.cpp runtime/tests/menu/test_guild_row.cpp $GT || echo "PC menu tests BUILD FAILED"
/b/test_menu_pc 2>&1 | show; echo "test_region_labels+test_guild_row exit=${PIPESTATUS[0]}"
echo "=== 2. test_regions + test_guild_row_quest"
TESTS="$F/tests/test_regions.cpp $F/tests/test_guild_row_quest.cpp"
REST="$F/regions_quest.cpp $F/guild_hint.cpp runtime/quest/features/invite/invite_logic.cpp runtime/quest/log/log.cpp"
$Q -o /b/test_regions $TESTS $F/regions_logic.cpp $F/guild_row_logic.cpp $REST $GT || echo "test_regions BUILD FAILED"
/b/test_regions 2>&1 | show; r=${PIPESTATUS[0]}; echo "test_regions exit=$r"
/b/test_regions 2>&1 | grep -E "^\[==========\] .* ran" | tail -1
echo "--- its log lines (counts, sizes, hashes only):"
/b/test_regions 2>&1 | grep -E "regions:" | sed -E 's/canvas=0x[0-9a-f]+/canvas=P/' | sort -u | head -24
echo "=== 3a. planted bug, lane U2's (worst ping first, a copy in /b/plant_rg)"
mkdir -p /b/plant_rg; sed 's/return a.ping < b.ping;/return a.ping > b.ping;/' $F/regions_logic.cpp > /b/plant_rg/regions_logic.cpp
cmp -s $F/regions_logic.cpp /b/plant_rg/regions_logic.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant_rg $TESTS /b/plant_rg/regions_logic.cpp $F/guild_row_logic.cpp $REST $GT || exit 1
/b/test_plant_rg > /b/plant_rg.out 2>&1; m=$?
echo "test_plant_rg exit=$m (expected non-zero), failed tests: $(grep -c '^\[  FAILED  \] [A-Za-z]*\.[A-Za-z]*$' /b/plant_rg.out)"
echo "=== 3b. planted bug, lane U3's (the right arrow steps LEFT, a copy in /b/plant_gr)"
mkdir -p /b/plant_gr; sed 's/side == 1 ? 1 : -1/side == 1 ? -1 : 1/' $F/guild_row_logic.cpp > /b/plant_gr/guild_row_logic.cpp
cmp -s $F/guild_row_logic.cpp /b/plant_gr/guild_row_logic.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant_gr $TESTS $F/regions_logic.cpp /b/plant_gr/guild_row_logic.cpp $REST $GT || exit 1
/b/test_plant_gr > /b/plant_gr.out 2>&1; m2=$?
n2=$(grep -c '^\[  FAILED  \] [A-Za-z]*\.[A-Za-z]*$' /b/plant_gr.out)
echo "test_plant_gr exit=$m2 (expected non-zero), failed tests: $n2 (expected 1)"
grep '^\[  FAILED  \] [A-Za-z]*\.[A-Za-z]*$' /b/plant_gr.out
echo "=== 3c. planted bug, lane B13's (the canvas test reads CanvasName's +0x70 again, a copy in /b/plant_cn)"
mkdir -p /b/plant_cn; sed 's/res + kResourceNameOffset/res + 0x70/' $F/guild_row_logic.cpp > /b/plant_cn/guild_row_logic.cpp
cmp -s $F/guild_row_logic.cpp /b/plant_cn/guild_row_logic.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant_cn $TESTS $F/regions_logic.cpp /b/plant_cn/guild_row_logic.cpp $REST $GT || exit 1
/b/test_plant_cn > /b/plant_cn.out 2>&1; m3=$?
n3=$(grep -c '^\[  FAILED  \] [A-Za-z]*\.[A-Za-z]*$' /b/plant_cn.out)
echo "test_plant_cn exit=$m3 (expected non-zero), failed tests: $n3 (expected 1)"
grep '^\[  FAILED  \] [A-Za-z]*\.[A-Za-z]*$' /b/plant_cn.out
echo "=== 3d. planted bug, lane U4's (0.10.6: the after-create rewrite lasts 300 ms, not 3 s, a copy in /b/plant_cr)"
mkdir -p /b/plant_cr; sed 's/kRewriteForMs = 3000;/kRewriteForMs = 300;/' $F/guild_row_logic.cpp > /b/plant_cr/guild_row_logic.cpp
cmp -s $F/guild_row_logic.cpp /b/plant_cr/guild_row_logic.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant_cr $TESTS $F/regions_logic.cpp /b/plant_cr/guild_row_logic.cpp $REST $GT || exit 1
/b/test_plant_cr > /b/plant_cr.out 2>&1; m4=$?
n4=$(grep -c '^\[  FAILED  \] [A-Za-z]*\.[A-Za-z]*$' /b/plant_cr.out)
echo "test_plant_cr exit=$m4 (expected non-zero), failed tests: $n4 (expected 1)"
grep '^\[  FAILED  \] [A-Za-z]*\.[A-Za-z]*$' /b/plant_cr.out
echo "=== 4. static library (arm64 Linux)"
mkdir -p /b/lib_rg && cd /b/lib_rg && rm -f *.o *.a
for f in regions_logic regions_quest guild_hint guild_row_logic guild_row_hooks; do
  g++ -std=c++17 -O2 -Wall -Wextra -Werror -fPIC -I/src/runtime/quest -I/src/runtime/include -I/src/runtime/src -I$J \
    -c /src/$F/$f.cpp -o $f.o || echo "$f BUILD FAILED"
done
ar rcs libevr_quest_regions.a *.o && ls -l libevr_quest_regions.a && echo "objects: $(ls *.o | wc -l)"
[ "$r" -eq 0 ] && [ "$m" -ne 0 ] && [ "$m2" -ne 0 ] && [ "$n2" -eq 1 ] && [ "$m3" -ne 0 ] && [ "$n3" -eq 1 ] && [ "$m4" -ne 0 ] && [ "$n4" -eq 1 ] &&
  echo "REGIONS ALL OK"
