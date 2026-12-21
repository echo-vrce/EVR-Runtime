#!/bin/bash
# The cosmetics feature in an arm64 Linux container (README.md has the docker command and the pinned image).
# /src = the repo (read-only is fine), /b = a build volume. Fetches googletest, nlohmann json and zstd pinned by
# sha256 (the same pins as runtime/quest/platform/tests/run_container.sh; the PC cosmetics test needs json + zstd
# through cdn_catalog.h), then:
#   1. builds the feature as a static library (libevr_quest_cosmetics.a over evr_quest_core) and links a shared object
#      that calls Install with --no-undefined (every symbol it needs is present);
#   2. builds and runs the PC test runtime/tests/cosmetics/test_cosmetics_items.cpp UNCHANGED;
#   3. builds and runs test_cosmetics_quest;
#   4. positive control: the same test against cosmetics_logic.h with one planted bug (mid-table stride 0x60 -> 0x58)
#      must FAIL.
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
fetch json-3.11.3.tar.xz https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz \
  d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d || exit 1
fetch zstd-1.5.6.tar.gz https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz \
  8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1 || exit 1
G=$D/src/googletest-1.15.2/googletest; J=$D/src/json-3.11.3/include; Z=$D/src/zstd-1.5.6/lib
O=/b/obj; mkdir -p $O/z $O/cos
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
  for f in $Z/common/*.c $Z/compress/*.c $Z/decompress/*.c; do
    gcc -O2 -I$Z -I$Z/common -c "$f" -o "$O/z/$(basename "$f" .c).o" || exit 1
  done
fi
cd /src || exit 1
Q=runtime/quest; F=$Q/features/cosmetics
echo "=== 1. static library"
CXX="g++ -std=c++17 -O2 -Wall -Wextra -fPIC -I$Q -Iruntime/include"
for s in hook/arm64_reloc hook/hook hook/import_hook module/module log/log; do
  $CXX -c $Q/$s.cpp -o $O/cos/$(basename $s).o || exit 1
done
$CXX -c $F/cosmetics_quest.cpp -o $O/cos/cosmetics_quest.o 2> /b/cos_warn.txt || { cat /b/cos_warn.txt; exit 1; }
echo "cosmetics_quest.cpp warnings: $(grep -c 'warning:' /b/cos_warn.txt)"; cat /b/cos_warn.txt
rm -f $O/libevr_quest_core.a $O/libevr_quest_cosmetics.a
ar rcs $O/libevr_quest_core.a $O/cos/arm64_reloc.o $O/cos/hook.o $O/cos/import_hook.o $O/cos/module.o $O/cos/log.o
ar rcs $O/libevr_quest_cosmetics.a $O/cos/cosmetics_quest.o
ls -l $O/libevr_quest_cosmetics.a
# DEnable calls regions::FilterEnable (the GUILD row's callback, lane U3), which pulls in the whole regions feature
# (platform HTTP, the resource registry). The probe checks cosmetics' OWN closure, so it gets a pass-through stand-in
# for that one function; regions' own suite tests the real one.
echo '#include <cstdint>
namespace evr::quest::regions { std::uint64_t FilterEnable(std::uint64_t, std::uint64_t, std::uint64_t on) { return on; } }' \
  > /b/probe_regions_standin.cpp
echo '#include "features/cosmetics/cosmetics_quest.h"
extern "C" int probe(void* h, unsigned long long b) { return evr::quest::cosmetics::Install(h, b, "/nonexistent"); }' \
  > /b/probe.cpp
$CXX -shared -o /b/probe.so /b/probe.cpp /b/probe_regions_standin.cpp -L$O -levr_quest_cosmetics -levr_quest_core -Wl,--no-undefined -pthread -ldl \
  && echo "probe.so links with --no-undefined: yes" || { echo "probe.so link FAILED"; exit 1; }
echo "=== 2. PC test, unchanged"
T="g++ -std=c++17 -O2 -Iruntime/include -Iruntime/src -I$Z -I$J -I$G/include -pthread"
$T -o /b/test_cosmetics_items runtime/tests/cosmetics/test_cosmetics_items.cpp $O/gtest-all.o $O/gtest_main.o \
  $O/z/*.o || exit 1
/b/test_cosmetics_items 2>&1 | tail -3; r1=${PIPESTATUS[0]}; echo "test_cosmetics_items exit=$r1"
echo "=== 3. Quest logic test"
TQ="$T -Wall -Wextra -I$Q"
$TQ -o /b/test_cosmetics_quest $F/tests/test_cosmetics_quest.cpp $O/gtest-all.o $O/gtest_main.o $O/z/*.o || exit 1
/b/test_cosmetics_quest 2>&1 | tail -3; r2=${PIPESTATUS[0]}; echo "test_cosmetics_quest exit=$r2"
echo "=== 4. positive control (planted bug: kMidStride 0x60 -> 0x58)"
M=/b/mut/features/cosmetics; mkdir -p $M
sed 's/kMidStride = 0x60;/kMidStride = 0x58;/' $F/cosmetics_logic.h > $M/cosmetics_logic.h
cp $F/cosmetics_pins.h $M/
echo "planted lines: $(grep -c 'kMidStride = 0x58;' $M/cosmetics_logic.h)"
$T -Wall -Wextra -I/b/mut -I$Q -o /b/test_mut $F/tests/test_cosmetics_quest.cpp $O/gtest-all.o $O/gtest_main.o \
  $O/z/*.o || exit 1
/b/test_mut > /b/mut.out 2>&1; m=$?
echo "mutated test exit=$m, failed tests: $(grep -c '^\[  FAILED  \] CosmeticsQuest' /b/mut.out)"
grep '^\[  FAILED  \] CosmeticsQuest' /b/mut.out | sort -u
[ $r1 -eq 0 ] && [ $r2 -eq 0 ] && [ $m -ne 0 ] && echo "ALL OK"
