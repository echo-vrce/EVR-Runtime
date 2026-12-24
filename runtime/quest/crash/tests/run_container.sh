#!/bin/bash
# crash/ (lane CS1) in an arm64 Linux container, the image of tests/run_tests.sh (README "Tests"):
#   docker run --rm --network none --platform linux/arm64 -v "$PWD/runtime/quest":/q:ro \
#     gcc@sha256:88d9a01a358648badc61610626de8e576d67aaa619f013159442fdb304cac595 bash /q/crash/tests/run_container.sh
# 1. builds crash_test (crash.cpp, guard.cpp, the hook engine, log.cpp) with -Wall -Wextra and counts warnings;
# 2. runs it (every C1/C2/C3/C5/C6 test, then the ns-per-guarded-read bench);
# 3. five planted bugs, each must fail ONLY the tests of its own rule (and at least one of them):
#    C1 the module lookup names nothing; C2 the chain to the previous handler is skipped; C3 a site never stops;
#    C5 evr-off-crashlog is ignored; C1 (overflow) the handler is not on the alternate stack.
set -u
uname -m; gcc --version | head -1
Q=${Q:-/q}
B=/tmp/cs1; mkdir -p $B/m
cd "$Q" || exit 1
CXX="g++ -std=c++17 -O2 -Wall -Wextra -I. -pthread"
SRC="log/log.cpp hook/hook.cpp hook/arm64_reloc.cpp"
build() { # out crash.cpp guard.cpp
  $CXX -o "$1" crash/tests/crash_test.cpp "$2" "$3" $SRC -ldl
}
echo "=== 1. build"
$CXX -c crash/crash.cpp -o $B/crash.o 2> $B/w1.txt; $CXX -c crash/guard.cpp -o $B/guard.o 2> $B/w2.txt
echo "crash.cpp+guard.cpp warnings: $(cat $B/w1.txt $B/w2.txt | grep -c 'warning:')"; cat $B/w1.txt $B/w2.txt
build $B/crash_test crash/crash.cpp crash/guard.cpp 2> $B/w3.txt || { cat $B/w3.txt; echo BUILD FAILED; exit 1; }
echo "crash_test.cpp warnings: $(grep -c 'warning:' $B/w3.txt)"; grep -A3 'warning:' $B/w3.txt | head -20
echo "=== 2. run"
$B/crash_test $B/run > $B/run.out 2>&1; r=$?
cat $B/run.out
echo "crash_test exit=$r"
echo "=== 3. planted bugs"
plant() { # name prefix file sed-expr
  local f=crash/crash.cpp g=crash/guard.cpp inc=""
  rm -rf $B/m; mkdir -p $B/m/crash
  if [ "$3" = guard ]; then  # guard.h is header-only: the planted copy comes first on the include path
    sed "$4" crash/guard.h > $B/m/crash/guard.h; inc="-I$B/m"
    cmp -s $B/m/crash/guard.h crash/guard.h && { echo "plant $1 did not change the file"; return 1; }
  else sed "$4" crash/crash.cpp > $B/m/crash.cpp; f=$B/m/crash.cpp; cmp -s $f crash/crash.cpp && { echo "plant $1 did not change the file"; return 1; }; fi
  g++ -std=c++17 -O2 -Wall -Wextra $inc -I. -pthread -o $B/mut_$1 crash/tests/crash_test.cpp $f $g $SRC -ldl 2>/dev/null || { echo "plant $1 BUILD FAILED"; return 1; }
  $B/mut_$1 $B/mut_$1.d > $B/mut_$1.out 2>&1; local m=$?
  local fails other
  fails=$(grep '^FAIL ' $B/mut_$1.out | cut -d' ' -f2 | tr -d ':' | tr '\n' ' ')
  other=$(grep '^FAIL ' $B/mut_$1.out | cut -d' ' -f2 | tr -d ':' | grep -v "^$2" | tr '\n' ' ')
  echo "planted $1: exit=$m failed: ${fails:-none}"
  [ $m -ne 0 ] && [ -n "$fails" ] && [ -z "$other" ] && echo "planted $1 fails only $2*: yes" && return 0
  echo "planted $1 fails only $2*: NO (other: ${other:-none})"; return 1
}
ok=0
plant C1-lookup C1_ crash 's/if (a >= m.start \&\& a < m.end) {/if (false) {/' || ok=1
plant C2-chain C2_ crash 's/^void Chain(int sig, siginfo_t\* si, void\* uc, const struct sigaction\* table) {$/&\n    return;/' || ok=1
plant C3-stop C3_ guard 's/if (k >= n \&\& !s.stopped.exchange(true))/if (false \&\& !s.stopped.exchange(true))/' || ok=1
plant C5-off C5_ crash 's/const bool offCrash = access/const bool offCrash = false \&\& access/' || ok=1
plant C1-altstack C1_stack crash 's/SA_SIGINFO | SA_ONSTACK | SA_RESTART/SA_SIGINFO | SA_RESTART/' || ok=1
[ $r -eq 0 ] && [ $ok -eq 0 ] && echo "CRASH ALL OK"
