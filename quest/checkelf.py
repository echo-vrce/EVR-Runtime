"""Check an ELF64 shared object's PT_LOAD segments are valid for the Android linker: ascending, non-overlapping,
p_offset % p_align == p_vaddr % p_align, and the program header table inside a loaded segment. Exit 1 on a problem.
Usage: checkelf.py <lib.so>"""
import struct, sys

b = open(sys.argv[1], 'rb').read()
assert b[:4] == b'\x7fELF' and b[4] == 2, 'not ELF64'
phoff, = struct.unpack_from('<Q', b, 0x20)
phentsize, phnum = struct.unpack_from('<HH', b, 0x36)
bad, loads = [], []
for k in range(phnum):
    t, fl, off, va, pa, fs, ms, al = struct.unpack_from('<IIQQQQQQ', b, phoff + k * phentsize)
    if t == 1:
        loads.append((off, va, fs, ms, al))
        if al and off % al != va % al:
            bad.append('LOAD %d: offset 0x%x vaddr 0x%x not congruent mod align 0x%x' % (k, off, va, al))
for a, c in zip(loads, loads[1:]):
    if c[1] < a[1] + a[3]:
        bad.append('LOAD at 0x%x overlaps or precedes the one at 0x%x' % (c[1], a[1]))
if not any(o <= phoff and phoff + phnum * phentsize <= o + fs for o, va, fs, ms, al in loads):
    bad.append('program headers (offset 0x%x) are not inside any PT_LOAD' % phoff)
print('%s: %d PT_LOAD, align %s: %s' % (sys.argv[1], len(loads), sorted({hex(l[4]) for l in loads}), 'OK' if not bad else 'BAD'))
for x in bad:
    print('  ' + x)
sys.exit(1 if bad else 0)
