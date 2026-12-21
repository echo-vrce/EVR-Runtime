#!/bin/bash
# The VEILNET (stage A) feature's tests in an arm64 Linux container with NO network (README.md, "Tests", has the
# command). /src = the repo (read-only), /b = a build volume, /seed (read-only) = a volume holding the pinned sources
# (deps/*.tar*, each checked by sha256 here), the same way features/earlyquit/tests/run_container.sh uses it.
set -u
uname -m; gcc --version | head -1
D=/b/deps; mkdir -p $D/src /b/obj
[ -d /seed ] && cp -n /seed/deps/*.tar* $D/ 2>/dev/null
unpack() { # file sha256
  echo "$2  $D/$1" | sha256sum -c --quiet || { echo "HASH MISMATCH $1"; return 1; }
  n=${1%%.tar*}; [ -d "$D/src/$n" ] || { mkdir -p "$D/src/$n" && tar -xf "$D/$1" -C "$D/src/$n" --strip-components=1; }
}
unpack googletest-1.15.2.tar.gz 7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926 || exit 1
cd /src || exit 1
G=$D/src/googletest-1.15.2/googletest; O=/b/obj
if [ ! -f $O/gtest_main.o ]; then
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest-all.cc -o $O/gtest-all.o || exit 1
  g++ -std=c++17 -O2 -I$G/include -I$G -c $G/src/gtest_main.cc -o $O/gtest_main.o || exit 1
fi
GT="$O/gtest-all.o $O/gtest_main.o"
F=runtime/quest/features/veilnet
Q="g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iruntime/quest -Iruntime/include -Iruntime/src -I$G/include -pthread"
RC=0
echo "=== test_veilnet_core (gates, dest class, line fields, bounded tables)"
$Q -o /b/test_veilnet_core $F/tests/test_veilnet_core.cpp $F/veilnet_core.cpp $GT || exit 1
/b/test_veilnet_core 2>&1 | grep -E "^\[  (PASSED|FAILED) |FAILED  \]|tests? ran"; e=${PIPESTATUS[0]}
echo "test_veilnet_core exit=$e"; [ $e -eq 0 ] || RC=1
echo "=== test_veilnet_standin (real hook engine, stand-ins with the game's first 16 bytes, fake netgame layout)"
H="runtime/quest/hook/hook.cpp runtime/quest/hook/arm64_reloc.cpp runtime/quest/log/log.cpp"
$Q -o /b/test_veilnet_standin $F/tests/test_veilnet_standin.cpp $F/tests/standin_bcast.S $F/veilnet_core.cpp \
  $F/veilnet_quest.cpp $H $GT -ldl || exit 1
/b/test_veilnet_standin 2>&1 | grep -vE "^\[ +(RUN|OK) "; e=${PIPESTATUS[0]}
echo "test_veilnet_standin exit=$e"; [ $e -eq 0 ] || RC=1
echo "=== planted bug (DestClass calls kSelf 'all' instead of kAllPeers, a copy in /b/plant): exactly one test must fail"
mkdir -p /b/plant; sed 's/if (dest == kPeerAllPeers) return "all";/if (dest == kPeerSelf) return "all";/' \
  $F/veilnet_core.cpp > /b/plant/veilnet_core.cpp
cmp -s $F/veilnet_core.cpp /b/plant/veilnet_core.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant_vn $F/tests/test_veilnet_core.cpp /b/plant/veilnet_core.cpp $GT || exit 1
/b/test_plant_vn > /b/plant.out 2>&1; e=$?
grep -E "FAILED  \]|PASSED" /b/plant.out; nf=$(grep -E "^\[  FAILED  \] VeilNet" /b/plant.out | sed 's/ (.*//' | sort -u | wc -l)
echo "test_plant_vn exit=$e failed_tests=$nf (expected non-zero and 1)"; [ $e -ne 0 ] && [ "$nf" = 1 ] || RC=1
echo "=== static library (arm64 Linux)"
mkdir -p /b/lib_vn && cd /b/lib_vn && rm -f *.o
for f in veilnet_core veilnet_quest; do
  g++ -std=c++17 -O2 -Wall -Wextra -Werror -fPIC -I/src/runtime/quest -I/src/runtime/include -I/src/runtime/src \
    -c /src/$F/$f.cpp -o $f.o || exit 1
done
ar rcs libevr_veilnet_quest.a veilnet_core.o veilnet_quest.o && ls -l libevr_veilnet_quest.a
[ $RC -eq 0 ] && echo "VEILNET ALL OK" || echo "VEILNET FAILED"
