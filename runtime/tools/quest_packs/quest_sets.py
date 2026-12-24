"""What the add-on holds and which pack each part belongs to. The rules are here once: assign.py lists them,
build_content.py builds from them, verify.py checks the result without them where it can.
"""
import collections
import hashlib
import os
import re
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
import numpy as np  # noqa: E402
import xmas_fix  # noqa: E402
from radstore import ANDROID, MAIN, XMAS, Store, symbol  # noqa: E402

HUB = symbol("mpl_lobby_b2_lowspec")  # the ordinary Quest lobby
WING = {symbol("mpl_lobby_b_combat"), symbol("mpl_lobby_b_combat_lowspec")}  # levels that exist only with combat
PHYSICS = (symbol("CPhysicsResourceAndroid"), HUB)
ARCHIVE = symbol("CArchiveResourceAndroid")
SCRIPT = symbol("CScriptResourceAndroid")
# The season's poster records name one hand-drawn placeholder picture. The stock records are better: they show the
# game's own posters, and posters-xmas.zip puts the frosted ones there.
POSTERS = symbol("CR15NetDynamicPosterCRAndroid")
# Rebuilt copies of stock scripts that do what the stock ones do on this data: not shipped, stock ones stay.
REGENERATED = {int(h, 16) for h in ("37f88adb", "3c11128c", "80461e04", "81207546", "954c89b6", "a5c64faa", "ac4cd8e0")}
LIB = re.compile(r"lib([0-9a-f]{16})\.so")
LIBDIR = "lib/arm64-v8a"


def libs(folder):
    """{script hash: file} of an APK or a pack."""
    d = Path(folder) / LIBDIR
    return {int(m[1], 16): d / f for f in (sorted(os.listdir(d)) if d.is_dir() else ()) if (m := LIB.fullmatch(f))}


def digest(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


class Sets:
    def __init__(self, work):
        self.work = work = Path(work)
        self.base = Store.open(work / "base" / ANDROID)
        self.addon = Store.open(work / "addon" / ANDROID, only=[1])
        self.xmas = Store.open(work / "addon" / ANDROID, XMAS)
        self.B = set(self.base.rows)
        self.C = {k for k in self.addon.rows if self.addon.package(k) == 1}
        self.X = set(self.xmas.rows)
        self.orig, self.working = libs(work / "apk_orig"), libs(work / "apk_work")
        self.new = set(self.working) - set(self.orig)
        self.changed = {h for h in self.working if h in self.orig and digest(self.working[h]) != digest(self.orig[h])}
        self.regenerated = {h for h in self.changed if h >> 32 in REGENERATED}
        self.dropped = {k for k in self.X if k[0] == POSTERS}
        self.wing = {k for k in self.X if k[1] in WING} - self.dropped
        self._refs = None

    def over_stock(self, k):
        """A resource as it is with combat"""
        return (self.addon if k in self.C else self.base).read(k)

    def christmas(self, k):
        """A resource as it is in the add-on's Christmas lobby"""
        return self.xmas.read(k) if k in self.X else self.over_stock(k)

    def corrected(self):
        """xmas_fix.py on the add-on's lobby: ({row: bytes}, the lobby's triangles for use with combat)"""
        rows, with_combat = xmas_fix.fixed(self.base.read, self.over_stock, self.christmas)
        if not set(rows) <= self.X:
            raise ValueError("a corrected resource is not one of the Christmas package")
        return rows, with_combat

    def names(self):
        return {k[1] for k in self.B | self.C | self.X} | set(self.orig) | set(self.working)

    def refs(self):
        """{'combat' or 'xmas': {row: the resource and script names its bytes hold}}"""
        if self._refs is None:
            w = self.work / "addon" / ANDROID
            self._refs = scan({"combat": (w, MAIN, (1,), sorted(self.C)), "xmas": (w, XMAS, None, sorted(self.X))},
                              self.names())
        return self._refs

    def need(self):
        """Combat's rows the Christmas lobby uses when combat is not there: everything its rows name, and what those
        name in turn. {row: the row that asked for it}. A stock row combat only changed is not in it."""
        by = collections.defaultdict(list)
        for k in sorted(self.C - self.B - self.X):
            by[k[1]].append(k)
        r, why = self.refs(), {}
        todo = [("xmas", k) for k in sorted(self.X - self.wing - self.dropped)]
        while todo:
            s, k = todo.pop()
            for n in sorted(r[s][k] | ({k[1]} if s == "xmas" else set())):
                for q in by.get(n, ()):
                    if q not in why:
                        why[q] = k
                        todo.append(("combat", q))
        return why

    def scripts(self):
        """({hash: why} combat's scripts, {hash: why} the Christmas lobby's, {hash: why} the ones left out)"""
        r, users = self.refs(), {"combat": collections.defaultdict(list), "xmas": collections.defaultdict(list)}
        for s in users:
            for k in r[s]:
                for n in r[s][k] | ({k[1]} if k[0] == SCRIPT else set()):
                    if n in self.working:
                        users[s][n].append(k)
        need = self.need()
        alone = {n for n in users["xmas"] if any(k not in self.dropped | self.wing for k in users["xmas"][n])}
        alone |= {n for k in need for n in r["combat"][k] if n in self.working}
        combat, xmas, out = {}, {}, {}
        for h in sorted(self.new | self.changed):
            c, x = users["combat"].get(h), h in alone
            if h in self.regenerated:
                out[h] = "a rebuilt copy of a stock script; the stock one does the same on this data"
            elif h in self.changed:
                combat[h] = "a stock script changed for combat"
            elif not c and not x:
                out[h] = "no level names it"
            else:
                if c:
                    combat[h] = f"named by {len(c)} combat rows, first {c[0][0]:016x} {c[0][1]:016x}"
                if x:
                    xmas[h] = f"named by {len(users['xmas'].get(h, ()))} Christmas rows"
        return combat, xmas, out

    def walled_physics(self):
        """The Christmas lobby's collision with the combat wing's three openings closed, as in the stock lobby.

        Combat moved corners of RAD's wall body 1000 units away. The Christmas collision has the same body further on in
        the file: put the stock bytes back wherever combat changed them, and only there."""
        stock, combat, x = (np.frombuffer(s.read(PHYSICS), np.uint8) for s in (self.base, self.addon, self.xmas))
        if len(stock) != len(combat):
            raise ValueError("the lobby collision changed size")
        diff = np.flatnonzero(stock != combat)
        lo, hi = int(diff[0]) & ~15, (int(diff[-1]) | 15) + 1
        body, raw = combat[lo:hi].tobytes(), x.tobytes()
        at = raw.find(body)
        if at < 0 or raw.find(body, at + 1) >= 0:
            raise ValueError("the wall body is not in the Christmas collision exactly once")
        out = bytearray(raw)
        out[at:at + len(body)] = stock[lo:hi].tobytes()
        return bytes(out), len(diff)


def _scan(job):
    root, name, only, keys, known = job
    st, n = Store.open(root, name, only), np.array(known, dtype=np.uint64)
    top = np.zeros(1 << 20, bool)
    top[(n >> np.uint64(44)).astype(np.uint32)] = True
    out = {}
    for k, b in st.read_many(keys):
        got = set()
        for o in range(min(8, max(0, len(b) - 7))):  # a name can stand at any byte
            v = np.frombuffer(b, dtype="<u8", offset=o, count=(len(b) - o) // 8)
            v = v[top[(v >> np.uint64(44)).astype(np.uint32)]]
            if len(v):
                v = np.unique(v)
                i = np.minimum(np.searchsorted(n, v), len(n) - 1)
                got.update(int(q) for q in v[n[i] == v])
        got.discard(k[1])
        out[k] = got
    return out


def scan(sets, names):
    """{set: {row: known names in its bytes}} for sets of (root, manifest, packages, rows), on all processors."""
    known, jobs, owner = sorted(names - {0}), [], []
    for s, (root, name, only, keys) in sets.items():
        st = Store.open(root, name, only)
        keys = sorted(keys, key=lambda k: (st.rows[k].frame, st.rows[k].offset))
        cur, size = [], 0
        for i, k in enumerate(keys):
            cur.append(k)
            size += st.rows[k].size
            if size > 80 << 20 or i == len(keys) - 1:
                jobs.append((root, name, only, cur, known))
                owner.append(s)
                cur, size = [], 0
    out = {s: {} for s in sets}
    with ProcessPoolExecutor(max(1, min(8, (os.cpu_count() or 4) - 2))) as e:
        for s, r in zip(owner, e.map(_scan, jobs)):
            out[s].update(r)
    return out
