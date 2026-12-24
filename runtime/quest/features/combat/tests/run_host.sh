#!/bin/bash
# The pure logic of features/combat and features/maps on this machine (any g++; no NDK, no game).
#   DEPS=<folder with googletest-src and nlohmann_json-src> OUT=<build folder> run_host.sh
set -eu
cd "$(dirname "$0")/../../../../.."
G=$DEPS/googletest-src/googletest
F="-std=c++17 -O1 -Wall -Wextra -Iruntime/quest -Iruntime/src -Iruntime/include -I$G/include -I$DEPS/nlohmann_json-src/include -static"
mkdir -p "$OUT"
[ -f "$OUT/gtest.o" ] || g++ -std=c++17 -O1 -I"$G/include" -I"$G" -c "$G/src/gtest-all.cc" -o "$OUT/gtest.o"
[ -f "$OUT/main.o" ] || g++ -std=c++17 -O1 -I"$G/include" -I"$G" -c "$G/src/gtest_main.cc" -o "$OUT/main.o"
g++ $F runtime/quest/features/combat/tests/test_link.cpp "$OUT/gtest.o" "$OUT/main.o" -o "$OUT/test_link" &
A=$!
g++ $F runtime/quest/features/maps/tests/test_maps.cpp "$OUT/gtest.o" "$OUT/main.o" -o "$OUT/test_maps" &
wait $A && wait $!
"$OUT/test_link" --gtest_brief=1
"$OUT/test_maps" --gtest_brief=1
