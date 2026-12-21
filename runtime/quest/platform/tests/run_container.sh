#!/bin/bash
# The platform layer's tests in an arm64 Linux container (README.md has the docker command and the pinned image).
# /src = the repo, /b = a build volume. Fetches the four C/C++ sources pinned by sha256 (the same pins as
# ../CMakeLists.txt), builds the Rust library with cargo and the rest with gcc, then runs platform_test and the two
# platform-free CDN tests (runtime/tests/cdn).
set -u
uname -m; gcc --version | head -1; rustc --version
export CARGO_HOME=${CARGO_HOME:-/b/cargo} CARGO_TARGET_DIR=/b/target
D=/b/deps; mkdir -p $D/src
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
cargo build --locked --release -p evr-http-quest 2>&1 | tail -3
cargo test --locked --release -p evr-http-quest 2>&1 | grep -E "^test result" | head -3
L=$CARGO_TARGET_DIR/release/libevr_http_quest.a
ls -l "$L" || exit 1
M=$D/src/monocypher-4.0.2/src; G=$D/src/googletest-1.15.2/googletest; J=$D/src/json-3.11.3/include
Z=$D/src/zstd-1.5.6/lib; O=/b/obj; mkdir -p $O/z
gcc -O2 -c -I$M -I$M/optional $M/monocypher.c -o $O/mono.o || exit 1
gcc -O2 -c -I$M -I$M/optional $M/optional/monocypher-ed25519.c -o $O/mono-ed.o || exit 1
CXX="g++ -std=c++17 -O2 -Wall -Wextra -Iruntime/quest -Iruntime/include -I$M -I$M/optional -I$J"
P="runtime/quest/platform/http_quest.cpp runtime/quest/platform/files_quest.cpp runtime/quest/platform/crypto_quest.cpp"
$CXX -pthread -o /b/platform_test runtime/quest/platform/tests/platform_test.cpp $P $O/mono.o $O/mono-ed.o "$L" \
  -ldl -lm || exit 1
echo "=== platform_test"
rm -rf /b/scratch; /b/platform_test /b/scratch; echo "platform_test exit=$?"
echo "=== CDN tests"
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  for f in $Z/common/*.c $Z/compress/*.c $Z/decompress/*.c; do
    gcc -O2 -I$Z -I$Z/common -c "$f" -o "$O/z/$(basename "$f" .c).o" || exit 1
  done
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
T="g++ -std=c++17 -O2 -Iruntime/include -Iruntime/src -I$Z -I$J -I$G/include -pthread"
$T -o /b/test_cdn_index runtime/tests/cdn/test_cdn_index.cpp $O/gtest-all.o $O/gtest_main.o || exit 1
$T -o /b/test_cdn_catalog runtime/tests/cdn/test_cdn_catalog.cpp $O/gtest-all.o $O/gtest_main.o $O/z/*.o || exit 1
/b/test_cdn_index 2>&1 | tail -2; echo "test_cdn_index exit=${PIPESTATUS[0]}"
/b/test_cdn_catalog 2>&1 | tail -2; echo "test_cdn_catalog exit=${PIPESTATUS[0]}"
