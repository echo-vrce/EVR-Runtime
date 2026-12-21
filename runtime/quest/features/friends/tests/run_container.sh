#!/bin/bash
# The FRIENDS feature's tests in an arm64 Linux container with NO network (README.md, "Tests", has the docker command).
# /src = the repo (read-only), /b = a build volume, /seed (optional, read-only) = a volume that already holds the pinned
# sources (deps/*.tar*) and a cargo home, e.g. lane B4's (run_container.sh of runtime/quest/platform fetched them,
# each checked by sha256 there; checked again here).
set -u
uname -m; gcc --version | head -1; rustc --version
export CARGO_HOME=/b/cargo CARGO_TARGET_DIR=/b/target
D=/b/deps; mkdir -p $D/src /b/obj/z
if [ -d /seed ]; then
  [ -d /b/cargo ] || cp -a /seed/cargo /b/cargo
  cp -n /seed/deps/*.tar* $D/ 2>/dev/null
fi
unpack() { # file sha256
  echo "$2  $D/$1" | sha256sum -c --quiet || { echo "HASH MISMATCH $1"; return 1; }
  n=${1%%.tar*}; [ -d "$D/src/$n" ] || { mkdir -p "$D/src/$n" && tar -xf "$D/$1" -C "$D/src/$n" --strip-components=1; }
}
unpack googletest-1.15.2.tar.gz 7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926 || exit 1
unpack json-3.11.3.tar.xz d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d || exit 1
unpack zstd-1.5.6.tar.gz 8c29e06cf42aacc1eafc4077ae2ec6c6fcb96a626157e0593d5e82a34fd403c1 || exit 1
cd /src || exit 1
cargo build --offline --locked --release -p evr-http-quest 2>&1 | tail -2
L=$CARGO_TARGET_DIR/release/libevr_http_quest.a
ls -l "$L" || exit 1
G=$D/src/googletest-1.15.2/googletest; J=$D/src/json-3.11.3/include; Z=$D/src/zstd-1.5.6/lib; O=/b/obj
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
  for f in $Z/common/*.c $Z/compress/*.c $Z/decompress/*.c; do
    gcc -O2 -I$Z -I$Z/common -c "$f" -o "$O/z/$(basename "$f" .c).o" || exit 1
  done
fi
GT="$O/gtest-all.o $O/gtest_main.o"
echo "=== the four existing friends tests (runtime/tests/friends, unchanged)"
T="g++ -std=c++17 -O2 -Iruntime/include -Iruntime/src -I$Z -I$J -I$G/include -pthread"
for t in test_ui_canvas test_friends_canvas test_friends_level test_friends_package; do
  $T -o /b/$t runtime/tests/friends/$t.cpp $GT $O/z/*.o || { echo "$t BUILD FAILED"; continue; }
  /b/$t 2>&1 | grep -E "^\[  (PASSED|SKIPPED|FAILED) +\]|tests? ran|stock|Skipped"; echo "$t exit=${PIPESTATUS[0]}"
done
F=runtime/quest/features/friends
Q="g++ -std=c++17 -O2 -Wall -Wextra -Iruntime/quest -Iruntime/include -Iruntime/src -I$J -I$G/include -pthread"
echo "=== test_friends_roster (platform-free, fake HTTP)"
$Q -o /b/test_friends_roster $F/tests/test_friends_roster.cpp $F/friends_roster.cpp $GT || exit 1
/b/test_friends_roster 2>&1 | grep -E "^\[  (PASSED|FAILED) |FAILED  \]|tests ran"; echo "test_friends_roster exit=${PIPESTATUS[0]}"
echo "=== test_friends_standin (stand-in server, real evr::Http, Install gate)"
P="runtime/quest/platform/http_quest.cpp runtime/quest/platform/files_quest.cpp"
H="runtime/quest/hook/hook.cpp runtime/quest/hook/arm64_reloc.cpp runtime/quest/log/log.cpp"
$Q -o /b/test_friends_standin $F/tests/test_friends_standin.cpp $F/friends_roster.cpp $F/friends_quest.cpp $P $H \
  $GT "$L" -ldl -lm || exit 1
/b/test_friends_standin 2>&1 | grep -vE "^\[ +(RUN|OK) " ; echo "test_friends_standin exit=${PIPESTATUS[0]}"
echo "=== planted bug (online-first sort reversed, a copy in /b/plant): one test must fail"
mkdir -p /b/plant; sed 's/if (a.online != b.online) return a.online;/if (a.online != b.online) return b.online;/' \
  $F/friends_roster.cpp > /b/plant/friends_roster.cpp
cmp -s $F/friends_roster.cpp /b/plant/friends_roster.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -I$F -o /b/test_plant $F/tests/test_friends_roster.cpp /b/plant/friends_roster.cpp $GT || exit 1
/b/test_plant 2>&1 | grep -E "FAILED  \]|PASSED"; echo "test_plant exit=${PIPESTATUS[0]} (expected non-zero)"
echo "=== static library (arm64 Linux)"
mkdir -p /b/lib && cd /b/lib && rm -f *.o
for f in friends_roster friends_quest; do
  g++ -std=c++17 -O2 -Wall -Wextra -fPIC -I/src/runtime/quest -I/src/runtime/include -I/src/runtime/src -I$J \
    -c /src/$F/$f.cpp -o $f.o || exit 1
done
ar rcs libevr_friends_quest.a friends_roster.o friends_quest.o && ls -l libevr_friends_quest.a && nm -C --defined-only libevr_friends_quest.a | grep -cE " T "
