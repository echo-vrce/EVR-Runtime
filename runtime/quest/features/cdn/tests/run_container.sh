#!/bin/bash
# The Quest CDN client's tests in an arm64 Linux container (README.md has the two docker commands).
#   build: fetch the C/C++ sources pinned by sha256 (the pins of runtime/quest/platform), build the Rust HTTP library,
#          the platform layer, the test (and the same test with the planted bug), and compile-check the observers.
#   run:   run both test binaries. Meant for a container started with --network none: no request can leave it.
# /src = the repo, /b = a build volume.
set -u
mode=${1:-build}
export CARGO_HOME=${CARGO_HOME:-/b/cargo} CARGO_TARGET_DIR=/b/target
D=/b/deps; O=/b/obj-q1; mkdir -p $D/src $O
M=$D/src/monocypher-4.0.2/src; G=$D/src/googletest-1.15.2/googletest; J=$D/src/json-3.11.3/include
Z=$D/src/zstd-1.5.6/lib
if [ "$mode" = run ]; then
  echo "=== network inside: $(ls /sys/class/net | tr '\n' ' ')"
  rm -rf /b/scratch-q1; mkdir -p /b/scratch-q1
  echo "=== cdn_quest_test"
  EVR_CDN_SCRATCH=/b/scratch-q1/good /b/cdn_quest_test; echo "cdn_quest_test exit=$?"
  echo "=== cdn_quest_test_planted (EVR_CDN_PLANT_BUG_SKIP_HASH: must FAIL)"
  EVR_CDN_SCRATCH=/b/scratch-q1/planted /b/cdn_quest_test_planted 2>&1 | grep -E '^\[  (FAILED|PASSED) |^\[==========\]|Failure|^MEASURE'
  echo "cdn_quest_test_planted exit=${PIPESTATUS[0]}"
  echo "=== cdn_handover_test (lane Q2)"
  EVR_CDN_SCRATCH=/b/scratch-q1/handover /b/cdn_handover_test --gtest_filter='Handover*' 2>&1 \
    | grep -E '^\[ *(FAILED|PASSED|OK|RUN) |^\[==========\]|Failure|^MEASURE|Expected|Which is|actual'
  echo "cdn_handover_test exit=${PIPESTATUS[0]}"
  echo "=== cdn_handover_test_planted (EVR_CDN_PLANT_BUG_HANDOVER_EARLY: must FAIL, in exactly one case)"
  EVR_CDN_SCRATCH=/b/scratch-q1/handover-planted /b/cdn_handover_test_planted --gtest_filter='Handover*' 2>&1 \
    | grep -E '^\[  (FAILED|PASSED) |^\[==========\]|Failure'
  echo "cdn_handover_test_planted exit=${PIPESTATUS[0]}"
  exit 0
fi
uname -m; gcc --version | head -1; rustc --version
fetch() { # file url sha256
  [ -s "$D/$1" ] || curl -fsSL -o "$D/$1" "$2" || { echo "FETCH FAILED $2"; return 1; }
  echo "$3  $D/$1" | sha256sum -c --quiet || { echo "HASH MISMATCH $1"; rm -f "$D/$1"; return 1; }
  n=${1%%.tar*}; [ -d "$D/src/$n" ] || { mkdir -p "$D/src/$n" && tar -xf "$D/$1" -C "$D/src/$n" --strip-components=1; }
}
fetch monocypher-4.0.2.tar.gz https://monocypher.org/download/monocypher-4.0.2.tar.gz \
  38d07179738c0c90677dba3ceb7a7b8496bcfea758ba1a53e803fed30ae0879c || exit 1
fetch googletest-1.15.2.tar.gz https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz \
  7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926 || exit 1
fetch json-3.11.3.tar.xz https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz \
  d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d || exit 1
fetch zstd-1.5.6.tar.gz https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-1.5.6.tar.gz \
  8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1 || exit 1
cd /src || exit 1
cargo build --locked --release -p evr-http-quest 2>&1 | tail -2
L=$CARGO_TARGET_DIR/release/libevr_http_quest.a
ls -l "$L" || exit 1
[ -f $O/mono.o ] || gcc -O2 -c -I$M -I$M/optional $M/monocypher.c -o $O/mono.o || exit 1
[ -f $O/mono-ed.o ] || gcc -O2 -c -I$M -I$M/optional $M/optional/monocypher-ed25519.c -o $O/mono-ed.o || exit 1
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
# keys/cdn_pinned.txt as the PC CMakeLists writes it (runtime/CMakeLists.txt:83-88), for the compile check
mkdir -p /b/gen-q1
{ printf '#pragma once\ninline constexpr const char* kCdnPinnedText = R"KEYS('; cat keys/cdn_pinned.txt; printf ')KEYS";\n'; } \
  > /b/gen-q1/cdn_pinned_keys.h
CXX="g++ -std=c++17 -O2 -Wall -Wextra -Iruntime/quest -Iruntime/include -Iruntime/src -I$M -I$M/optional -I$J -I$Z -I$G/include -I/b/gen-q1"
P="runtime/quest/platform/http_quest.cpp runtime/quest/platform/files_quest.cpp runtime/quest/platform/crypto_quest.cpp"
F=runtime/quest/features/cdn
# lane Q2: cdn_quest.cpp hands files to the resources registry, so the registry (and its log) links in.
R="runtime/quest/features/resources/resources_core.cpp runtime/quest/log/log.cpp"
RQ="runtime/quest/features/resources/resources_quest.cpp runtime/quest/features/resources/packages_quest.cpp"
T="$F/tests/cdn_quest_test.cpp $F/cdn_quest.cpp $R $P $O/mono.o $O/mono-ed.o $O/gtest-all.o $O/gtest_main.o $L -pthread -ldl -lm"
: > /b/q2-warn.txt
$CXX -o /b/cdn_quest_test $T 2>> /b/q2-warn.txt || { cat /b/q2-warn.txt; exit 1; }
$CXX -DEVR_CDN_PLANT_BUG_SKIP_HASH -o /b/cdn_quest_test_planted $T || exit 1
H="$F/tests/cdn_handover_test.cpp $F/cdn_quest.cpp $F/cdn_install.cpp $R $RQ $P $O/mono.o $O/mono-ed.o $O/gtest-all.o $O/gtest_main.o $L -pthread -ldl -lm"
$CXX -I$F/tests -o /b/cdn_handover_test $H 2>> /b/q2-warn.txt || { cat /b/q2-warn.txt; exit 1; }
$CXX -I$F/tests -DEVR_CDN_PLANT_BUG_HANDOVER_EARLY -o /b/cdn_handover_test_planted $H || exit 1
echo "=== warnings building the tests (feature + test sources, -Wall -Wextra): $(grep -c 'warning:' /b/q2-warn.txt)"
grep 'warning:' /b/q2-warn.txt | head -5
echo "=== compile check: cdn_install.cpp cdn_observers.cpp"
$CXX -c $F/cdn_install.cpp -o $O/cdn_install.o && $CXX -c $F/cdn_observers.cpp -o $O/cdn_observers.o && echo "compile ok"
ls -l /b/cdn_quest_test /b/cdn_quest_test_planted
echo "build done"
