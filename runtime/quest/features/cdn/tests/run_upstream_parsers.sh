#!/bin/bash
# EVR-Runtime 0.10.7's pure parsers on arm64 (lane U5): upstream's own tests, UNCHANGED, against the PC headers
# runtime/src/cdn/cdn_manifest.h, cdn_pack.h, zip_read.h, cdn_index.h, runtime/src/combat/manifest_merge.h and
# runtime/src/maps/lobby_ask_rules.h; then one planted bug per header, each of which must fail exactly one test.
# Nothing here opens a socket or reads a file outside /b and the test's temp dir. Run with --network none:
#   docker run --rm --network none --platform linux/arm64 -v <repo>:/src:ro -v <vol>:/b <gcc image> \
#     bash /src/runtime/quest/features/cdn/tests/run_upstream_parsers.sh
# /b/deps must hold googletest-1.15.2.tar.gz and json-3.11.3.tar.xz (the platform layer's sha256 pins); zlib is the
# image's (zlib1g-dev). Ends with UPSTREAM_PARSERS_DONE; the summary line is "upstream parsers: ... FAILS=<n>".
set -u
D=/b/deps; O=/b/obj-u5; mkdir -p $D/src $O
check() { # file sha256
  echo "$2  $D/$1" | sha256sum -c --quiet || { echo "HASH MISMATCH $1"; exit 1; }
  n=${1%%.tar*}; [ -d "$D/src/$n" ] || { mkdir -p "$D/src/$n" && tar -xf "$D/$1" -C "$D/src/$n" --strip-components=1; }
}
check googletest-1.15.2.tar.gz 7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926
check json-3.11.3.tar.xz d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
G=$D/src/googletest-1.15.2/googletest; J=$D/src/json-3.11.3/include
uname -m; gcc --version | head -1; grep -m1 "define ZLIB_VERSION" /usr/include/zlib.h
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
GT="$O/gtest-all.o $O/gtest_main.o -pthread -lz"
FAILS=0
build() { # root out test.cpp -> compile with -Wall -Wextra, warnings appended to /b/u5-warn.txt
  g++ -std=c++17 -O2 -Wall -Wextra -I$1/runtime/include -I$1/runtime/src -I$J -I$G/include -o $2 $3 $GT 2>> /b/u5-warn.txt
}
: > /b/u5-warn.txt
cd /src || exit 1
TESTS="cdn/test_cdn_manifest combat/test_manifest_merge maps/test_lobby_ask cdn/test_cdn_index"
for t in $TESTS; do
  n=$(basename $t)
  echo "=== $n (runtime/tests/$t.cpp, unchanged)"
  build /src /b/$n runtime/tests/$t.cpp || { echo "$n BUILD FAILED"; FAILS=$((FAILS+1)); continue; }
  /b/$n 2>&1 | grep -E '^\[  (PASSED|FAILED) |^\[==========\]'
  r=${PIPESTATUS[0]}; echo "$n exit=$r"; [ $r = 0 ] || FAILS=$((FAILS+1))
done
echo "=== warnings building the four tests (-Wall -Wextra): $(grep -c 'warning:' /b/u5-warn.txt)"
grep 'warning:' /b/u5-warn.txt | head -5

# Planted bugs: a copy of runtime/src + runtime/include with one edit, the one test that covers that header.
plant() { # name file test sed-expression
  local m=/tmp/m-$1
  rm -rf $m; mkdir -p $m/runtime; cp -r /src/runtime/src /src/runtime/include $m/runtime/
  sed -i "$4" $m/runtime/src/$2
  if cmp -s /src/runtime/src/$2 $m/runtime/src/$2; then echo "plant $1: the edit did not apply"; FAILS=$((FAILS+1)); return; fi
  build $m /b/plant-$1 /src/runtime/tests/$3.cpp || { echo "plant $1: BUILD FAILED"; FAILS=$((FAILS+1)); return; }
  local failed
  failed=$(/b/plant-$1 2>&1 | grep -E '^\[  FAILED  \] [A-Za-z]+\.[A-Za-z]+ \(' | sed -E 's/^\[  FAILED  \] ([^ ]+).*/\1/')
  local k; k=$(printf '%s' "$failed" | grep -c .)
  echo "planted $1 ($2): failed $k test(s): $(echo $failed)"
  [ "$k" = 1 ] || { echo "plant $1: expected exactly one failing test"; FAILS=$((FAILS+1)); }
}
plant manifest-kind cdn/cdn_manifest.h cdn/test_cdn_manifest 's/return p.size() > e.size() \&\& p.compare/return p.size() >= e.size() \&\& p.compare/'
plant zip-levelhash cdn/zip_read.h cdn/test_cdn_manifest 's/ || !j.contains("level_hash")) return {};/) return {};/'
plant index-stockfix cdn/cdn_index.h cdn/test_cdn_index 's/x.kind != "stock_fix")/x.kind != "stock_fix_")/'
plant merge-nopackage combat/manifest_merge.h combat/test_manifest_merge 's/if (p.packages <= stock_packages)/if (p.packages < stock_packages)/'
plant ask-pingsize maps/lobby_ask_rules.h maps/test_lobby_ask 's/  if (size != 16) return false;//'
echo "upstream parsers: 4 test binaries + 5 planted bugs, FAILS=$FAILS"
echo UPSTREAM_PARSERS_DONE
