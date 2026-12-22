"""Which of the game's functions use the game thread's time: reads the profiler's samples (features/profiler/sampler.h).

    python quest_samples.py <profiler folder> --lib <libr15.so> [--from s --to s | --slow ms] [--under text] [--top n]

--slow 12: only seconds in which a frame took the game thread 12 ms or more on average (frames.log). --under: only samples
with that function somewhere above. "own" is time in the function itself, "all" includes what it calls. Calls are followed
with the library's own unwind table, from the addresses that lay on the stack.
"""
import argparse
import bisect
import collections
import re
import struct
import subprocess
from pathlib import Path

HEAD, MAGIC = struct.Struct("<4I2Q"), 0x31535645


def samples(raw):
    """[(ms, pc, lr, {offset on the stack: address})]"""
    o, out = 0, []
    while o + HEAD.size <= len(raw):
        magic, ms, count, own, pc, lr = HEAD.unpack_from(raw, o)
        if magic != MAGIC:
            raise ValueError(f"not a sample at {o}")
        o += HEAD.size
        if o + 8 * count > len(raw):
            break  # the game ended while writing
        words = struct.unpack_from(f"<{count}Q", raw, o)
        o += 8 * count
        out.append((ms, pc, lr, {(w >> 48) * 8: w & (1 << 48) - 1 for w in words} if own else {}))
    return out


class Library:
    """Symbols and unwind rows of an arm64 library."""

    def __init__(self, path):
        from elftools.elf.elffile import ELFFile
        self.elf = ELFFile(open(path, "rb"))
        t = [(s["st_value"], s["st_size"], s.name) for name in (".symtab", ".dynsym") if (sec := self.elf.get_section_by_name(name))
             for s in sec.iter_symbols() if s["st_info"]["type"] == "STT_FUNC" and s["st_value"]]
        t.sort()
        self.starts, self.table = [x[0] for x in t], t
        self.fdes, self.rows = [], {}
        text = self.elf.get_section_by_name(".text")
        self.text, self.text_at = text.data(), text["sh_addr"]
        eh, hdr = (self.elf.get_section_by_name(n) for n in (".eh_frame", ".eh_frame_hdr"))
        if eh is not None and hdr is not None:  # the sorted list in the header: (function, its entry), both relative to it
            h, at = hdr.data(), hdr["sh_addr"]
            n = struct.unpack_from("<I", h, 8)[0]
            self.fdes = [(at + a, at + b) for a, b in struct.iter_unpack("<2i", h[12:12 + 8 * n])]
            self.eh, self.eh_at = eh.data(), eh["sh_addr"]

    def name(self, rva):
        i = bisect.bisect_right(self.starts, rva) - 1
        if i >= 0 and rva < self.table[i][0] + max(self.table[i][1], 4):
            return self.table[i][2]
        return None

    def called(self, rva):
        """Does this return address follow a call?"""
        i = rva - 4 - self.text_at
        if not 0 <= i <= len(self.text) - 4 or rva % 4:
            return False
        w = struct.unpack_from("<I", self.text, i)[0]
        return w >> 26 == 0x25 or w & 0xFFFFFC1F == 0xD63F0000

    def frame(self, rva):
        """(size of the frame here, where the return address lies from sp or None: still in lr) or None: not known"""
        i = bisect.bisect_right(self.fdes, (rva, 1 << 62)) - 1
        if i < 0:
            return None
        if i not in self.rows:
            self.rows[i] = self._rows(*self.fdes[i])
        end, rows = self.rows[i]
        if rva >= end:
            return None
        row = None
        for at, r in rows:
            if at > rva:
                break
            row = r
        if row is None or row[0] != 31:
            return None  # measured from another register than sp
        _, size, saved = row
        return size, None if saved is None else size + saved

    def _rows(self, start, fde):
        d, o = self.eh, fde - self.eh_at
        length, back = struct.unpack_from("<2I", d, o)
        cie, end = o + 4 - back, o + 4 + length
        c = cie + 9
        z = d.index(b"\0", c)
        aug, p = d[c:z], z + 1
        code, p = uleb(d, p)
        data, p = sleb(d, p)
        _, p = uleb(d, p)
        if aug[:1] == b"z":
            n, p = uleb(d, p)
            p += n
        cie_end = cie + 4 + struct.unpack_from("<I", d, cie)[0]
        size = struct.unpack_from("<i", d, o + 12)[0]  # pc relative, 4 bytes: the only form lld writes
        q = o + 16
        if aug[:1] == b"z":
            n, q = uleb(d, q)
            q += n
        first = self._run(d, p, cie_end, code, data, 0, None, [])
        rows = []
        self._run(d, q, end, code, data, start, first, rows)
        return start + size, rows

    @staticmethod
    def _run(d, p, end, code, data, at, first, rows):
        reg, off, ra = first or (31, 0, None)
        kept = []
        while p < end:
            op = d[p]
            p += 1
            hi, lo = op & 0xC0, op & 0x3F
            if hi == 0x40 or op in (2, 3, 4):
                rows.append((at, (reg, off, ra)))
                if hi == 0x40:
                    step = lo
                else:
                    n = {2: 1, 3: 2, 4: 4}[op]
                    step, p = int.from_bytes(d[p:p + n], "little"), p + n
                at += step * code
            elif hi == 0x80:
                v, p = uleb(d, p)
                if lo == 30:
                    ra = v * data
            elif hi == 0xC0:
                if lo == 30:
                    ra = first[2] if first else None
            elif op == 0x0C:
                reg, p = uleb(d, p)
                off, p = uleb(d, p)
            elif op == 0x0D:
                reg, p = uleb(d, p)
            elif op == 0x0E:
                off, p = uleb(d, p)
            elif op == 0x0A:
                kept.append((reg, off, ra))
            elif op == 0x0B:
                reg, off, ra = kept.pop()
            elif op == 0x2E:
                _, p = uleb(d, p)
            elif op in (0, 0x2D):
                pass
            else:
                return reg, off, ra  # an expression: what follows is not known
        rows.append((at, (reg, off, ra)))
        return reg, off, ra


def uleb(d, p):
    r = s = 0
    while True:
        b = d[p]
        p += 1
        r |= (b & 0x7F) << s
        s += 7
        if b < 0x80:
            return r, p


def sleb(d, p):
    r = s = 0
    while True:
        b = d[p]
        p += 1
        r |= (b & 0x7F) << s
        s += 7
        if b < 0x80:
            return (r - (1 << s) if b & 0x40 else r), p


def calls(lib, bias, pc, lr, words, size):
    """The addresses inside the library from the innermost out."""
    out, sp, at = [], 0, pc - bias
    if not 0 <= at < size:  # in the system or the driver: the first return address into the game
        lr -= bias
        if 0 <= lr < size and lib.called(lr):
            at = lr - 4
        else:
            hit = next((o for o in sorted(words) if lib.called(words[o] - bias)), None)
            if hit is None:
                return out
            at, sp = words[hit] - bias - 4, hit + 8
        lr = None
    while len(out) < 64:
        out.append(at)
        f = lib.frame(at)
        if f is not None and f[1] is not None and sp + f[1] in words:
            nxt, sp = words[sp + f[1]] - bias, sp + f[0]
        elif f is not None and f[1] is None and lr is not None and lib.called(lr - bias):
            nxt, sp = lr - bias, sp + f[0]
        else:  # not measured from sp: the next address that follows a call, right but for a leftover now and then
            hit = next((o for o in sorted(words) if o >= sp and lib.called(words[o] - bias)), None)
            if hit is None:
                break
            nxt, sp = words[hit] - bias, hit + 8
        lr = None
        if not lib.called(nxt):
            break
        at = nxt - 4
    return out


def demangle(names):
    try:
        r = subprocess.run(["c++filt"], input="\n".join(names), capture_output=True, text=True, check=True).stdout.split("\n")
        return dict(zip(names, r))
    except (OSError, subprocess.CalledProcessError):
        return {n: n for n in names}


def short(n):
    n = n.replace("NRadEngine::", "").replace("NRadGame::", "")
    return n if len(n) <= 100 else n[:97] + "..."


def seconds_slower(folder, ms):
    """[(from, to)] in ms of the seconds whose frames took the game thread that long"""
    out, last = [], None
    for f in sorted(folder.glob("frames*.log"), key=lambda p: -int((re.findall(r"\d+", p.name) or [0])[0])):
        for line in f.read_text("utf8", "replace").splitlines():
            if line.startswith("H format"):
                out, last = [], None
            if m := re.match(r"S t=([\d.]+) .* cpu=(\d+)", line):
                t = float(m[1]) * 1000
                if int(m[2]) >= ms * 1000:
                    out.append((last if last is not None else t - 1000, t))
                last = t
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("folder", type=Path)
    ap.add_argument("--lib", type=Path, required=True)
    ap.add_argument("--from", dest="lo", type=float, default=0)
    ap.add_argument("--to", dest="hi", type=float, default=1e9)
    ap.add_argument("--slow", type=float)
    ap.add_argument("--under")
    ap.add_argument("--top", type=int, default=40)
    a = ap.parse_args()
    maps = (a.folder / "maps.txt").read_text().splitlines()
    bias = int(maps[0].split()[1], 16)
    libs = sorted((int(x[0], 16), int(x[1], 16), " ".join(x[3:]) or "?") for x in map(str.split, maps[1:]))
    lib = Library(a.lib)
    size = max(s["p_vaddr"] + s["p_memsz"] for s in lib.elf.iter_segments() if s["p_type"] == "PT_LOAD")
    got, last = [], -1
    for f in sorted(a.folder.glob("samples*.log"), key=lambda p: int((re.findall(r"\d+", p.name) or [0])[0])):
        s = samples(f.read_bytes())
        if s and last >= 0 and s[-1][0] > last:
            break  # an earlier run
        got, last = s + got, s[0][0] if s else last
    spans = seconds_slower(a.folder, a.slow) if a.slow else [(a.lo * 1000, a.hi * 1000)]
    got = [x for x in got if any(lo <= x[0] < hi for lo, hi in spans)]
    own, both, known = collections.Counter(), collections.Counter(), 0
    chains = collections.Counter()
    for _, pc, lr, words in got:
        c = [lib.name(x) or f"sub_{x:x}" for x in calls(lib, bias, pc, lr, words, size)]
        if not bias <= pc < bias + size:
            i = bisect.bisect_right(libs, (pc, 1 << 62)) - 1
            c = [f"[{libs[i][2] if i >= 0 and pc < libs[i][1] else '?'}]"] + c
        known += len(c) > 2
        own[c[0]] += 1
        both.update(set(c))
        chains[tuple(c[:6])] += 1
    names = demangle(sorted(both))
    if a.under:
        raise SystemExit("\n".join(f"{n / max(1, len(got)):6.1%}  " + " < ".join(short(names[x]) for x in c)
                                   for c, n in chains.most_common(a.top * 5) if any(a.under in names[x] for x in c)))
    total = max(1, len(got))
    print(f"{len(got)} samples, callers known for {known / total:.0%}\n\n   all    own")
    for n, k in both.most_common(a.top):
        print(f"{k / total:6.1%} {own[n] / total:6.1%}  {short(names[n])}")
    print("\n   own   (time in the function itself)")
    for n, k in own.most_common(a.top):
        print(f"{k / total:6.1%}  {short(names[n])}")


if __name__ == "__main__":
    main()
