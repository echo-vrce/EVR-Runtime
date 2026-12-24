"""Does the Christmas lobby hold together? Measures the resources a pack would give the game: verify.py runs it on the packs;
alone it can show what the working add-on's own data does:

    python -I xmas_check.py --work <work>      (exit code 1: that data has the faults xmas_fix.py removes)

Everything here is measured in the data, off the headset.
"""
import argparse
import collections
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
import numpy as np  # noqa: E402
import xmas_fix as fix  # noqa: E402
from radstore import symbol  # noqa: E402

VISIBLE = (symbol("CGVisibilityResourceAndroid"), fix.HUB)
BINDINGS = (symbol("CGStaticInstanceResourceAndroid"), fix.HUB)
TABLES = {n: (symbol(n + "Android"), fix.HUB) for n in ("CFrustumCullCR", "COcclusionCullCR", "CLevelAABBCR")}
CLOSE = 0.005  # two surfaces facing the same way and this near each other fight for the same pixels
# What a stock surface may share with a Christmas one in all (m2): edges of the snow on the floor, bits of wall and
# grip, all on pieces that PC's corrected map draws too. 13 to 14 now; 183 in the add-on's data.
MOST_SHARED = 16.0


def area(t):
    return np.linalg.norm(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]), axis=1) / 2


def scatter(t, step):
    """(points on the triangles, about one per step x step and at least one each; the triangle of each)"""
    n = np.minimum(np.maximum(np.ceil(area(t) / step ** 2).astype(int), 1), 4000)
    i = np.repeat(np.arange(len(t)), n)
    u = np.random.default_rng(1).random((len(i), 2))
    over = u.sum(1) > 1
    u[over] = 1 - u[over]
    return t[i, 0] + u[:, :1] * (t[i, 1] - t[i, 0]) + u[:, 1:] * (t[i, 2] - t[i, 0]), i


class Near:
    """Whether a surface facing the same way lies close to a point."""
    CELL = 0.5

    def __init__(self, t, reach):
        t = t[area(t) > 1e-9]
        self.reach, self.t = reach, t
        self.n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        self.n /= np.linalg.norm(self.n, axis=1)[:, None]
        lo = np.floor((t.min(1) - reach) / self.CELL).astype(np.int64)
        size = np.floor((t.max(1) + reach) / self.CELL).astype(np.int64) - lo + 1
        many = size.prod(1)
        who = np.repeat(np.arange(len(t)), many)
        k = np.arange(len(who)) - np.repeat(np.cumsum(many) - many, many)
        sx, sy = size[who, 0], size[who, 1]
        c = lo[who] + np.stack([k % sx, k // sx % sy, k // (sx * sy)], 1)
        key = self.key(c)
        order = np.argsort(key, kind="stable")
        self.keys, self.who = key[order], who[order]

    @staticmethod
    def key(c):
        c = c + (1 << 20)
        return c[:, 0] << 42 | c[:, 1] << 21 | c[:, 2]

    def __call__(self, p, n):
        """For each point: how far such a surface is, along the point's normal n (+: in front of it); nan: none in reach"""
        key = self.key(np.floor(p / self.CELL).astype(np.int64))
        a, b = np.searchsorted(self.keys, key), np.searchsorted(self.keys, key, "right")
        best = np.full(len(p), np.nan)
        ends = np.cumsum(b - a)
        start = 0
        while start < len(p):  # a few million pairs at a time
            stop = max(start + 1, int(np.searchsorted(ends, (ends[start - 1] if start else 0) + 3_000_000)))
            m = (b - a)[start:stop]
            i = np.repeat(np.arange(start, stop), m)
            t = self.who[np.arange(len(i)) - np.repeat(np.cumsum(m) - m, m) + a[i]]
            start = stop
            ok = (self.n[t] * n[i]).sum(1) > 0.95
            i, t = i[ok], t[ok]
            d = ((self.t[t, 0] - p[i]) * self.n[t]).sum(1)
            ok = np.abs(d) <= self.reach
            i, t, d = i[ok], t[ok], d[ok]
            q = p[i] + d[:, None] * self.n[t]
            inside = np.ones(len(i), bool)
            for j in range(3):
                e = self.t[t, (j + 1) % 3] - self.t[t, j]
                inside &= (np.cross(e, q - self.t[t, j]) * self.n[t]).sum(1) >= -1e-3 * np.linalg.norm(e, axis=1)
            i, d = i[inside], d[inside]
            order = np.argsort(-np.abs(d), kind="stable")  # the nearest is written last
            best[i[order]] = d[order]
        return best


def normals(t):
    n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
    return n / np.maximum(np.linalg.norm(n, axis=1), 1e-12)[:, None]


def stock_part(read):
    """(all the triangles of the lobby's own mesh list, their mesh, which are drawn)"""
    raw, gpu = read(fix.MESH), read(fix.MESH_GPU)
    parts = [fix.triangles(gpu, m) for m in fix.meshes(raw)]
    t = np.concatenate(parts)
    return t, np.repeat(np.arange(len(parts)), [len(p) for p in parts]), area(t) > 1e-9


def visibility(raw):
    """(cells' rows, [the bits of each row], where the placed pieces' bits start, how many) of CGVisibilityResource"""
    w = np.frombuffer(raw, "<u4")
    at = [0]

    def take(n):
        at[0] += int(n)
        if at[0] > len(w):
            raise fix.FixError("the visibility data is cut short")
        return w[at[0] - int(n):at[0]]

    first = take(take(1)[0])
    cells = take(3 * int(take(1)[0])).reshape(-1, 3)
    for _ in range(2):
        take(10 * int(take(1)[0]))
    take(take(1)[0])
    take(2)
    groups = take(14).reshape(-1, 2)
    step = int(take(2)[0])
    if at[0] != len(w) or len(first) != step * int(cells.prod(1).sum()):
        raise fix.FixError("the visibility data is not the known kind")
    bits = np.unpackbits(np.frombuffer(first.tobytes(), np.uint8), bitorder="little").reshape(-1, 32 * step)
    return bits, int(groups[6][0]), int(groups[6][1])


def lobby(check, name, read, stock, combat=None):
    """Runs every check. check(ok, text); read, stock, combat: (type, name) -> bytes. combat is given
    when the lobby is the one for use without it."""
    place = fix.Lobby(read)
    seen = {e for e in place.placed if place.actors.get(e)[7] > 2 * fix.HIDDEN}
    pieces = {e: place.piece(e) for e in seen}

    # 1. A stock surface and a Christmas one in the same place.
    t, mesh, drawn = stock_part(read)
    t = t[drawn]
    near = Near(np.concatenate(list(pieces.values())), 0.15)
    p, i = scatter(t, 0.12)
    share = area(t) / np.bincount(i, minlength=len(t))
    d = near(p, normals(t)[i])
    shared = float(share[i][np.abs(d) <= CLOSE].sum())
    check(shared <= MOST_SHARED, f"{name}: stock pieces do not stand inside Christmas ones ({shared:.1f} m2 of stock surface "
          f"within {1000 * CLOSE:.0f} mm of one facing the same way, at most {MOST_SHARED:.0f})")

    # 2. A piece twice.
    spots = collections.Counter((place.placed[e], tuple(np.round(place.actors.get(e), 3))) for e in seen)
    twice = [f"{m:016x}" for (m, _), n in spots.items() if n > 1]
    check(not twice, f"{name}: none of the {len(seen)} placed pieces is there twice in one place {twice or ''}")

    # 3. The poster boards: the stock ones, which show the CDN's pictures, and nothing of Christmas' on them.
    gone = [f"{e:016x}" for e in fix.SPOTS if place.actors.get(e)[7] < 0.1]
    left = [f"{e:016x}" for e in fix.CHRISTMAS_BOARDS if place.actors.get(e)[7] > 2 * fix.HIDDEN]
    check(not gone and not left, f"{name}: the {len(fix.SPOTS)} poster spots have the stock board and no Christmas one "
          + (f"(boards hidden: {len(gone)}, Christmas ones on them: {len(left)})" if gone or left else ""))
    big = [f"{x:016x}" for x in fix.PLACEHOLDERS if len(read((fix.TEXTURE_GPU, x))) > 64]
    check(not big, f"{name}: the hand-drawn XMAS Lobby picture is nowhere {big or ''}")
    rows, table = fix.transform_rows(read(fix.TRANSFORMS)), read(fix.TRANSFORMS)
    apart = [e for e in rows if e in place.actors.at and struct.unpack_from("<10f", table, rows[e]) != place.actors.get(e)]
    check(not apart, f"{name}: both tables of places agree")

    # 4. Pieces that vanish.
    short = []
    for m, need in place.needs().items():
        end = place.model(m)[1][-1][3]
        if end < need - 0.01:
            short.append(f"{m:016x} ends at {end:.0f}, needs {need:.0f}")
    check(not short, f"{name}: no piece stops being drawn while it is still big in view {len(short) or ''} {sorted(short)[:3] or ''}")
    raw = read(BINDINGS)
    n = struct.unpack_from("<Q", raw, 0x68)[0]
    at = 0x178 + struct.unpack_from("<Q", raw, 0x08)[0]
    slot = {struct.unpack_from("<Q", raw, at + 24 * k)[0]: struct.unpack_from("<I", raw, at + 24 * k + 16)[0] for k in range(n)}
    bits, first, many = visibility(read(VISIBLE))
    ok = set(slot) == set(place.placed) and len(set(slot.values())) == n and max(slot.values()) < many
    dark = sorted(e for e in place.placed if e in slot and not bits[:, first + slot[e]].all())
    check(ok and not dark, f"{name}: every placed piece has its own visibility bit, set in all {len(bits)} cells {len(dark) or ''}")
    for c, k in TABLES.items():
        raw = read(k)
        count = struct.unpack_from("<Q", raw, 40)[0]
        step = (len(raw) - 56) // count
        have = [struct.unpack_from("<Q", raw, 56 + step * j + 8)[0] for j in range(count)]
        check(set(place.placed) <= set(have) and len(set(have)) == count, f"{name}: {c} knows every placed piece once")

    # 5. The wall combat opens.
    if combat:
        a, am, was = stock_part(stock)
        _, cm, opened = stock_part(combat)
        _, bm, now = stock_part(read)
        hole = 0.0
        for m in fix.WALL_MESHES:
            x = a[am == m]
            lost = x[was[am == m] & ~opened[cm == m][:len(x)] & ~now[bm == m][:len(x)]]
            if len(lost):
                q, i = scatter(lost, 0.12)
                hole += float((area(lost) / np.bincount(i, minlength=len(lost)))[i][np.isnan(near(q, normals(lost)[i]))].sum())
        check(hole < 1, f"{name}: without combat its wall is closed ({hole:.0f} m2 of it gone and nothing there instead)")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work", type=Path, required=True)
    a = ap.parse_args()
    from quest_sets import Sets
    s, bad = Sets(a.work), []

    def check(ok, text):
        print(("ok    " if ok else "FAIL  ") + text, flush=True)
        if not ok:
            bad.append(text)

    lobby(check, "the add-on's lobby", s.christmas, s.base.read, s.over_stock)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
