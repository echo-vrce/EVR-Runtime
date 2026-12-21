#!/bin/bash
# The INVITE feature's tests in an arm64 Linux container with NO network (README.md, "Tests", has the command).
# /src = the repo (read-only), /b = a build volume, /seed (read-only) = a volume holding the pinned sources and a cargo
# home (as runtime/quest/features/friends/tests/run_container.sh uses it; each tarball checked by sha256 here).
set -u
uname -m; gcc --version | head -1; rustc --version
export CARGO_HOME=/b/cargo CARGO_TARGET_DIR=/b/target
D=/b/deps; mkdir -p $D/src /b/obj
if [ -d /seed ]; then
  [ -d /b/cargo ] || cp -a /seed/cargo /b/cargo
  cp -n /seed/deps/*.tar* $D/ 2>/dev/null
fi
# A second read-only seed whose cargo home already holds the crates of Cargo.lock (each checked by cargo against the
# lock file's checksums), e.g. lane P2's build volume: merged without overwriting.
[ -d /seed2/cargo ] && cp -an /seed2/cargo/. /b/cargo/
unpack() { # file sha256
  echo "$2  $D/$1" | sha256sum -c --quiet || { echo "HASH MISMATCH $1"; return 1; }
  n=${1%%.tar*}; [ -d "$D/src/$n" ] || { mkdir -p "$D/src/$n" && tar -xf "$D/$1" -C "$D/src/$n" --strip-components=1; }
}
unpack googletest-1.15.2.tar.gz 7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926 || exit 1
unpack json-3.11.3.tar.xz d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d || exit 1
cd /src || exit 1
cargo build --offline --locked --release -p evr-http-quest 2>&1 | tail -2
L=$CARGO_TARGET_DIR/release/libevr_http_quest.a
ls -l "$L" || exit 1
G=$D/src/googletest-1.15.2/googletest; J=$D/src/json-3.11.3/include; O=/b/obj
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
GT="$O/gtest-all.o $O/gtest_main.o"
echo "=== PC tests for the invite wizard under runtime/tests (none expected): $(ls runtime/tests/*/*invite* 2>/dev/null | wc -l)"
F=runtime/quest/features/invite
Q="g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iruntime/quest -Iruntime/include -Iruntime/src -I$J -I$G/include -pthread"
echo "=== test_invite_logic (platform-free, fake transport)"
$Q -o /b/test_invite_logic $F/tests/test_invite_logic.cpp $F/invite_logic.cpp $GT || exit 1
/b/test_invite_logic 2>&1 | grep -E "^\[  (PASSED|FAILED) |FAILED  \]|tests? ran"; echo "test_invite_logic exit=${PIPESTATUS[0]}"
echo "=== test_invite_standin (stand-in Atlas on loopback, real evr::Http, stand-in join)"
P="runtime/quest/platform/http_quest.cpp runtime/quest/platform/files_quest.cpp runtime/quest/log/log.cpp"
$Q -o /b/test_invite_standin $F/tests/test_invite_standin.cpp $F/invite_logic.cpp $F/invite_quest.cpp $P \
  $GT "$L" -ldl -lm || exit 1
/b/test_invite_standin 2>&1 | grep -vE "^\[ +(RUN|OK) "; echo "test_invite_standin exit=${PIPESTATUS[0]}"
echo "=== planted bug (StageLobby ignores a pending lobby-group id, a copy in /b/plant): tests must fail"
mkdir -p /b/plant; sed 's/if (std::memcmp(game + route::kGroupId, nil, 16) != 0) return Stage::kGroupPending;//' \
  $F/invite_logic.cpp > /b/plant/invite_logic.cpp
cmp -s $F/invite_logic.cpp /b/plant/invite_logic.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant_iv $F/tests/test_invite_logic.cpp /b/plant/invite_logic.cpp $GT || exit 1
/b/test_plant_iv 2>&1 | grep -E "FAILED  \]|PASSED"; echo "test_plant_iv exit=${PIPESTATUS[0]} (expected non-zero)"
echo "=== static library (arm64 Linux)"
mkdir -p /b/lib_iv && cd /b/lib_iv && rm -f *.o
for f in invite_logic invite_quest; do
  g++ -std=c++17 -O2 -Wall -Wextra -Werror -fPIC -I/src/runtime/quest -I/src/runtime/include -I/src/runtime/src -I$J \
    -c /src/$F/$f.cpp -o $f.o || exit 1
done
ar rcs libevr_invite_quest.a invite_logic.o invite_quest.o && ls -l libevr_invite_quest.a
