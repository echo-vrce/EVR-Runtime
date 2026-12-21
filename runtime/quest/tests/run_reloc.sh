#!/bin/bash
# Inside an arm64 Linux container with gcc + binutils, from runtime/quest: regenerate the vectors, build, run.
set -e
cd "$(dirname "$0")/.."
uname -m
gcc --version | head -1
as --version | head -1
bash tests/gen_vectors.sh tests/reloc_cases.txt tests/reloc_vectors.inc
g++ -std=c++17 -O2 -Wall -Wextra -I. -Itests -o /tmp/reloc_test tests/reloc_test.cpp hook/arm64_reloc.cpp
/tmp/reloc_test
