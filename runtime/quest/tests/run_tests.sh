#!/bin/bash
# Inside an arm64 Linux container with gcc + binutils (see README.md for the pinned image), from anywhere:
# regenerates the relocator vectors, builds and runs reloc_test and e2e_test, then a positive control: the same
# tests built against a deliberately broken relocator must FAIL.
set -u
cd "$(dirname "$0")/.."
B=${BUILD:-/tmp/evrq-tests}
mkdir -p "$B"
uname -m
gcc --version | head -1
bash tests/gen_vectors.sh tests/reloc_cases.txt tests/reloc_vectors.inc || exit 1
CXX="g++ -std=c++17 -O2 -Wall -Wextra -I. -Itests"
$CXX -o "$B/reloc_test" tests/reloc_test.cpp hook/arm64_reloc.cpp || exit 1
$CXX -pthread -o "$B/e2e_test" tests/e2e_test.cpp tests/e2e_funcs.S hook/hook.cpp hook/arm64_reloc.cpp || exit 1
$CXX -shared -fPIC -fno-builtin -Wl,-z,relro,-z,now,--build-id -o "$B/libevrt.so" tests/libevrt.cpp || exit 1
$CXX -fno-builtin -fPIE -pie -o "$B/module_test" tests/module_test.cpp module/module.cpp hook/import_hook.cpp hook/hook.cpp \
    hook/arm64_reloc.cpp log/log.cpp -L"$B" -levrt -Wl,-rpath,"$B" || exit 1
"$B/reloc_test"; r1=$?
"$B/e2e_test"; r2=$?
md5=$(md5sum "$B/libevrt.so" | cut -d' ' -f1)
bid=$(readelf -n "$B/libevrt.so" | sed -n 's/.*Build ID: *//p')
"$B/module_test" "$md5" "$bid"; r3=$?
$CXX -mbranch-protection=standard -o "$B/bti_test" tests/bti_test.cpp tests/bti_funcs.S hook/hook.cpp \
    hook/arm64_reloc.cpp || exit 1
"$B/bti_test"; r4=$?
echo "bti_test rc=$r4"
# evr-runtime.so itself is no longer built here (lane B6, 2026-12-20): since c211f6a it links the platform layer, whose
# HTTP half is the Rust library crates/evr-http-quest, and the features; this container has neither cargo nor the
# repo's runtime/include. It is built by quest/build.sh in the evrq-ndk image, where `llvm-readelf --dyn-syms` shows
# the one export EvrRuntimeStart; runtime_start_test runs against that build on the headset (README "Headset").
$CXX -o "$B/runtime_start_test" tests/runtime_start_test.cpp -ldl || exit 1
echo "runtime_start_test built (run it against the NDK build of evr-runtime.so)"
grep -m1 -o ' paca\| pacg' /proc/cpuinfo | head -1 | sed 's/^/cpu pointer auth flag:/' || true
grep -m1 -o ' bti' /proc/cpuinfo | sed 's/^/cpu bti flag:/' || echo "cpu bti flag: absent"
echo "reloc_test rc=$r1 e2e_test rc=$r2 module_test rc=$r3"
[ $r3 -eq 0 ] || exit 1
# Positive control: the conditional far form skips 16 bytes instead of 20 (lands on the literal's high word).
sed 's/Imm19(20)/Imm19(16)/' hook/arm64_reloc.cpp > "$B/reloc_mut.cpp"
grep -c 'Imm19(16)' "$B/reloc_mut.cpp"
$CXX -o "$B/reloc_mut" tests/reloc_test.cpp "$B/reloc_mut.cpp" && "$B/reloc_mut" > "$B/mut1.out" 2>&1
m1=$?
$CXX -pthread -o "$B/e2e_mut" tests/e2e_test.cpp tests/e2e_funcs.S hook/hook.cpp "$B/reloc_mut.cpp" && "$B/e2e_mut" > "$B/mut2.out" 2>&1
m2=$?
echo "control: mutated reloc_test rc=$m1 ($(grep -c '^FAIL' "$B/mut1.out") FAIL lines), mutated e2e_test rc=$m2 (last: $(tail -1 "$B/mut2.out"))"
# The default table (game/switches.h, lane R1b 2026-12-21): every check, then a planted bug (off no longer beats on)
# that must fail exactly one check (Decide_OffBeatsOn), then every table name must be asked for by its feature.
$CXX -o "$B/switches_test" tests/switches_test.cpp || exit 1
"$B/switches_test"; r5=$?
mkdir -p "$B/swmut/game"
sed 's/if (f.offFile \&\& exists(f.offFile)) return/if (f.offFile \&\& exists(f.offFile) \&\& !exists(f.onFile)) return/' \
    game/switches.h > "$B/swmut/game/switches.h"
echo "planted bug lines: $(grep -c '!exists(f.onFile)' "$B/swmut/game/switches.h")"
g++ -std=c++17 -O2 -Wall -Wextra -I"$B/swmut" -I. -o "$B/switches_mut" tests/switches_test.cpp && "$B/switches_mut" > "$B/swmut.out" 2>&1
m3=$?
echo "control: planted switches_test rc=$m3, FAIL lines: $(grep '^FAIL' "$B/swmut.out" | cut -d: -f1 | tr '\n' ' ')"
users=0; missing=""
for n in $(sed -n 's/^    {"\([a-z]*\)", \(true\|false\),.*/\1/p' game/switches.h); do
    if grep -rqF "Decide(root, \"$n\")" features game; then users=$((users + 1)); else missing="$missing $n"; fi
done
echo "switch table users: $users/20${missing:+ (missing:$missing)}"
echo "switches_test rc=$r5"
[ $r1 -eq 0 ] && [ $r2 -eq 0 ] && [ $r3 -eq 0 ] && [ $r4 -eq 0 ] && [ $m1 -ne 0 ] && [ $m2 -ne 0 ] && [ $r5 -eq 0 ] &&
    [ $m3 -eq 1 ] && [ $users -eq 20 ]
