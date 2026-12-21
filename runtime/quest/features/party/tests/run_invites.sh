#!/bin/bash
# The 0.10.4 invite fixes (party_invites.h) in the arm64 container, run in the same /b volume right after
# run_container.sh (its googletest objects). A file of its own so the party runner's other edits do not collide.
set -u
G=/b/deps/src/googletest-1.15.2/googletest; O=/b/obj
[ -f $O/gtest_main.o ] || { echo "run party/tests/run_container.sh first in this /b"; exit 1; }
GT="$O/gtest-all.o $O/gtest_main.o"
cd /src || exit 1
F=runtime/quest/features/party
Q="g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iruntime/quest -I$G/include -pthread"
echo "=== test_party_invites (stand-in party model)"
$Q -o /b/test_party_invites $F/tests/test_party_invites.cpp $GT || echo "BUILD FAILED"
/b/test_party_invites 2>&1 | grep -E "^\[  (PASSED|FAILED) |FAILED  \]|Failure"; r=${PIPESTATUS[0]}; echo "test_party_invites exit=$r"
echo "=== planted bug (an unnamed sender's invite shown at once, a copy in /b/plant_pi): tests must fail"
mkdir -p /b/plant_pi/features/party
sed 's/return nowMs - seen >= kNameWaitMs;/return seen == seen;/' $F/party_invites.h > /b/plant_pi/features/party/party_invites.h
cmp -s $F/party_invites.h /b/plant_pi/features/party/party_invites.h && { echo "PLANT DID NOT APPLY"; exit 1; }
g++ -std=c++17 -O2 -I/b/plant_pi -I$G/include -pthread -o /b/test_plant_pi $F/tests/test_party_invites.cpp $GT || exit 1
/b/test_plant_pi 2>&1 | grep -E "FAILED  \]|PASSED"; m=${PIPESTATUS[0]}; echo "test_plant_pi exit=$m (expected non-zero)"
[ "$r" -eq 0 ] && [ "$m" -ne 0 ] && echo "PARTY INVITES ALL OK"
