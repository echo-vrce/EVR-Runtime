#!/bin/bash
# The EARLY-QUIT feature's tests in an arm64 Linux container with NO network (README.md, "Tests", has the command).
# /src = the repo (read-only), /b = a build volume, /seed (read-only) = a volume holding the pinned sources
# (deps/*.tar*, each checked by sha256 here) as runtime/quest/features/friends/tests/run_container.sh uses it.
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
F=runtime/quest/features/earlyquit
Q="g++ -std=c++17 -O2 -Wall -Wextra -Werror -Iruntime/quest -Iruntime/include -Iruntime/src -I$G/include -pthread"
echo "=== the PC's test (runtime/tests/earlyquit/test_lockout_rules.cpp, unchanged)"
$Q -o /b/test_lockout_rules runtime/tests/earlyquit/test_lockout_rules.cpp $GT || exit 1
/b/test_lockout_rules 2>&1 | grep -E "^\[  (PASSED|FAILED) |FAILED  \]|tests? ran"; echo "test_lockout_rules exit=${PIPESTATUS[0]}"
echo "=== test_earlyquit_core (fake CR15NetGame, mmap'd code page)"
$Q -o /b/test_earlyquit_core $F/tests/test_earlyquit_core.cpp $F/earlyquit_core.cpp $GT || exit 1
/b/test_earlyquit_core 2>&1 | grep -E "^\[  (PASSED|FAILED) |FAILED  \]|tests? ran"; echo "test_earlyquit_core exit=${PIPESTATUS[0]}"
echo "=== test_earlyquit_standin (real hook engine, stand-in game functions)"
H="runtime/quest/hook/hook.cpp runtime/quest/hook/arm64_reloc.cpp runtime/quest/log/log.cpp"
$Q -o /b/test_earlyquit_standin $F/tests/test_earlyquit_standin.cpp $F/tests/standin_flags.S $F/earlyquit_core.cpp \
  $F/earlyquit_quest.cpp $H $GT -ldl || exit 1
/b/test_earlyquit_standin 2>&1 | grep -vE "^\[ +(RUN|OK) "; echo "test_earlyquit_standin exit=${PIPESTATUS[0]}"
echo "=== planted bug (a new early quit no longer sets bit 46, a copy in /b/plant): tests must fail"
mkdir -p /b/plant; sed 's/if (o.newQuit) \*flags |= kWarningBit;/if (false) *flags |= kWarningBit;/' \
  $F/earlyquit_core.cpp > /b/plant/earlyquit_core.cpp
cmp -s $F/earlyquit_core.cpp /b/plant/earlyquit_core.cpp && { echo "PLANT DID NOT APPLY"; exit 1; }
$Q -o /b/test_plant_eq $F/tests/test_earlyquit_core.cpp /b/plant/earlyquit_core.cpp $GT || exit 1
/b/test_plant_eq 2>&1 | grep -E "FAILED  \]|PASSED"; echo "test_plant_eq exit=${PIPESTATUS[0]} (expected non-zero)"
echo "=== static library (arm64 Linux)"
mkdir -p /b/lib_eq && cd /b/lib_eq && rm -f *.o
for f in earlyquit_core earlyquit_quest; do
  g++ -std=c++17 -O2 -Wall -Wextra -Werror -fPIC -I/src/runtime/quest -I/src/runtime/include -I/src/runtime/src \
    -c /src/$F/$f.cpp -o $f.o || exit 1
done
ar rcs libevr_earlyquit_quest.a earlyquit_core.o earlyquit_quest.o && ls -l libevr_earlyquit_quest.a
