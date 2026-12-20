#!/bin/bash
# Builds reloc_vectors.inc from reloc_cases.txt with GNU as + ld (run on an AArch64 host or in an arm64 container).
# Usage: gen_vectors.sh <reloc_cases.txt> <out.inc>
set -u
cases=$1
out=$2
tmp=$(mktemp -d)
words() {  # $1 = asm text with ';' separators, $2 = link address, $3 = T
    printf '%s\n' "$1" | tr ';' '\n' > "$tmp/x.s"
    as -o "$tmp/x.o" "$tmp/x.s" || return 1
    ld -Ttext="$2" --defsym T="$3" -e 0 -o "$tmp/x.elf" "$tmp/x.o" 2> "$tmp/ld.err" || { cat "$tmp/ld.err" >&2; return 1; }
    objcopy -O binary -j .text "$tmp/x.elf" "$tmp/x.bin" || return 1
    od -An -tx4 -v "$tmp/x.bin" | tr -s ' \n' ' ' | sed 's/^ //; s/ $//'
}
: > "$out"
n=0
fail=0
while IFS='|' read -r name a t o in exp; do
    case "$name" in ''|'#'*) continue ;; esac
    iw=$(words "$in" "$a" "$t") || { echo "FAIL assemble input: $name" >&2; fail=1; continue; }
    ew=$(words "$exp" "$o" "$t") || { echo "FAIL assemble expected: $name" >&2; fail=1; continue; }
    set -- $iw
    if [ $# -ne 1 ]; then echo "FAIL input is not one word: $name" >&2; fail=1; continue; fi
    list=""
    for w in $ew; do list="${list}0x$w, "; done
    printf '{"%s", %s, %s, %s, 0x%s, {%s}},\n' "$name" "$a" "$t" "$o" "$iw" "${list%, }" >> "$out"
    n=$((n + 1))
done < "$cases"
echo "gen_vectors: $n cases written to $out"
# Show what the disassembler calls the hand-written refusal encodings used in reloc_test.cpp.
printf '.inst 0x54000010\n.inst 0x54000011\n.inst 0x74000000\n.inst 0x00000000\n.inst 0x04a00000\n.inst 0xdeadbeef\n' > "$tmp/r.s"
as -march=armv9.4-a -o "$tmp/r.o" "$tmp/r.s" && objdump -d "$tmp/r.o" | grep -E '^ +[0-9a-f]+:'
rm -rf "$tmp"
exit $fail
