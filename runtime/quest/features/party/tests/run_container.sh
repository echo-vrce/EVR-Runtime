#!/bin/bash
# The SOCIAL and PARTY features' tests in an arm64 Linux container with NO network (party/README.md "Tests").
# /src = the repo (read-only), /b = a build volume, /seed (read-only) = a volume holding the pinned sources
# (deps/*.tar*, each sha256-checked below) and a cargo home (lane B4's evrq-b4-build), as friends/tests does.
set -u
uname -m; g++ --version | head -1
export CARGO_HOME=/b/cargo CARGO_TARGET_DIR=/b/target
D=/b/deps; mkdir -p $D/src /b/obj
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
cd /src || exit 1
cargo build --offline --locked --release -p evr-http-quest 2>&1 | tail -1
L=$CARGO_TARGET_DIR/release/libevr_http_quest.a
ls -l "$L" || exit 1
G=$D/src/googletest-1.15.2/googletest; J=$D/src/json-3.11.3/include; O=/b/obj
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
GT="$O/gtest-all.o $O/gtest_main.o"
Q="g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iruntime/quest -Iruntime/include -Iruntime/src -I$J -I$G/include -pthread"
S=runtime/quest/features/social; F=runtime/quest/features/party
LOGC="runtime/quest/log/log.cpp"
show() { grep -E "^\[  (PASSED|FAILED) |FAILED  \]|tests? ran|Failure|Expected|Which is|actual"; }

echo "=== PC test_party_rules (runtime/tests/party, unchanged)"
g++ -std=c++17 -O2 -Iruntime/include -Iruntime/src -I$G/include -pthread -o /b/test_party_rules \
  runtime/tests/party/test_party_rules.cpp $GT || echo "test_party_rules BUILD FAILED"
/b/test_party_rules 2>&1 | show; echo "test_party_rules exit=${PIPESTATUS[0]}"

echo "=== test_social_token (platform-free, fake clock + HTTP)"
$Q -o /b/test_social_token $S/tests/test_social_token.cpp $S/social_token.cpp $GT || echo "BUILD FAILED"
/b/test_social_token 2>&1 | show; echo "test_social_token exit=${PIPESTATUS[0]}"

echo "=== test_social_standin (stand-in token service on 127.0.0.1, real evr::Http, Install gates)"
P="runtime/quest/platform/http_quest.cpp runtime/quest/platform/files_quest.cpp"
$Q -o /b/test_social_standin $S/tests/test_social_standin.cpp $S/social_quest.cpp $S/social_token.cpp $P $LOGC \
  $GT "$L" -ldl -lm || echo "BUILD FAILED"
/b/test_social_standin 2>&1 | show; echo "test_social_standin exit=${PIPESTATUS[0]}"
echo "--- its [EVR] lines (must hold no token, password or address):"
/b/test_social_standin 2>&1 | grep -E "social" | grep -vE "^\[" | head -20
# Lane B14: the made-up password, discord id and host of the game-config tests never reach the output (any line).
/b/test_social_standin > /b/social-standin.log 2>&1
echo "B14 log grep: madeup=$(grep -c 'madeup' /b/social-standin.log) id=$(grep -c '777000111222' /b/social-standin.log) host=$(grep -c '127\.0\.0\.1' /b/social-standin.log) (each must be 0)"
# Lane B14 planted bug: drop the second spelling of the id (discord_id); exactly SocialGameConfig.SecondSpellingOfTheId fails.
mkdir -p /b/plant; sed '/QueryValue(l, "discord_id")/d' $S/social_token.cpp > /b/plant/social_token.cpp
cmp -s $S/social_token.cpp /b/plant/social_token.cpp && { echo "PLANT B14 DID NOT APPLY"; exit 1; }
$Q -o /b/test_social_plant $S/tests/test_social_standin.cpp $S/social_quest.cpp /b/plant/social_token.cpp $P $LOGC \
  $GT "$L" -ldl -lm || echo "BUILD FAILED"
/b/test_social_plant 2>&1 | grep -E "^\[  FAILED  \] [A-Za-z]" | sort -u; echo "planted B14 exit=${PIPESTATUS[0]} (must be 1)"

echo "=== test_party_object (stand-in of the game)"
$Q -o /b/test_party_object $F/tests/test_party_object.cpp $F/party_object.cpp $LOGC $GT || echo "BUILD FAILED"
/b/test_party_object 2>&1 | show; echo "test_party_object exit=${PIPESTATUS[0]}"

echo "=== planted bug (Host returns 0, a copy in /b/plant): exactly one test must fail"
mkdir -p /b/plant; sed 's/    return GameId(g_party.Owner());/    return 0;/' $F/party_object.cpp > /b/plant/party_object.cpp
cmp -s $F/party_object.cpp /b/plant/party_object.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant $F/tests/test_party_object.cpp /b/plant/party_object.cpp $LOGC $GT || echo "BUILD FAILED"
/b/test_plant 2>&1 | grep -E "FAILED  \]|PASSED"; echo "test_plant exit=${PIPESTATUS[0]} (expected non-zero)"

echo "=== planted bug 2 (lane B10: slot 30 LocalId returns 0 for every index): exactly one test must fail"
sed 's/return index == 0 ? 0u : 0xFFFFFFFFu;/return index * 0u;/' $F/party_object.cpp > /b/plant/party_object2.cpp
cmp -s $F/party_object.cpp /b/plant/party_object2.cpp && { echo "PLANT 2 DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant2 $F/tests/test_party_object.cpp /b/plant/party_object2.cpp $LOGC $GT || echo "BUILD FAILED"
/b/test_plant2 2>&1 | grep -E "FAILED  \]|PASSED"; echo "test_plant2 exit=${PIPESTATUS[0]} (expected non-zero)"

echo "=== planted bug 3 (lane B10: the accessor keeps every non-null stock object): exactly one test must fail"
sed 's/if (want == 0 || vptr != want) {/if (true) {/' $F/party_object.cpp > /b/plant/party_object3.cpp
cmp -s $F/party_object.cpp /b/plant/party_object3.cpp && { echo "PLANT 3 DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant3 $F/tests/test_party_object.cpp /b/plant/party_object3.cpp $LOGC $GT || echo "BUILD FAILED"
/b/test_plant3 2>&1 | grep -E "FAILED  \]|PASSED"; echo "test_plant3 exit=${PIPESTATUS[0]} (expected non-zero)"

echo "=== static libraries (arm64 Linux, -Wall -Wextra -Werror)"
mkdir -p /b/lib && cd /b/lib && rm -f *.o *.a
C="g++ -std=c++17 -O2 -Wall -Wextra -Werror -fPIC -I/src/runtime/quest -I/src/runtime/include -I/src/runtime/src -I$J"
for f in social_token social_quest; do $C -c /src/$S/$f.cpp -o $f.o || echo "$f BUILD FAILED"; done
for f in party_object party_quest; do $C -c /src/$F/$f.cpp -o $f.o || echo "$f BUILD FAILED"; done
ar rcs libevr_quest_social.a social_token.o social_quest.o && ar rcs libevr_quest_party.a party_object.o party_quest.o
ls -l *.a
