"""Takes triangles nobody can see out of models: flat faces cut into hundreds of pieces, round parts finer than a pixel. The look
stays: slim.cpp drops a vertex only where place, picture, shading and colour stay the same within `tolerance`, and its audit
measures the result anew. Only index lists get shorter; vertices, draws, materials and levels of detail stay as they are.

Used by build_content.py. The program is slim.cpp, built with any C++20 compiler (-O2).
"""
import struct
import subprocess
import tempfile
from pathlib import Path

import numpy as np

import xmas_fix as F
from radstore import symbol

LIST, LIST_GPU = symbol("CGMeshListResourceAndroid"), symbol("CGMeshListResourceAndroidGPU")
# What a vertex holds in every model of the game's Quest data seen so far: (use, format, parts, number, bytes, stream): where it
# goes in slim.cpp's row and how to read it. Texture places 1..3 repeat 0; use 11 (last frame's place) repeats the place.
PLACE, PLACE_BEFORE = (0, 8, 3, 0, 12, 1), (11, 8, 3, 0, 12, 1)
USED = {PLACE: (0, "<f4", 3, 1.0), (2, 5, 4, 0, 8, 1): (3, "<i2", 3, 1 / 32767), (3, 5, 4, 0, 8, 1): (6, "<i2", 4, 1 / 32767),
        (1, 1, 4, 0, 4, 0): (10, "u1", 4, 1.0), (1, 1, 4, 1, 4, 0): (14, "u1", 4, 1.0), (4, 3, 2, 4, 4, 0): (18, "<u2", 2, 1 / 65535),
        (4, 8, 2, 0, 8, 0): (20, "<f4", 2, 1.0)}
SAME = {(4, 8, 2, i, 8, 0): (4, 8, 2, 0, 8, 0) for i in (1, 2, 3)} | {PLACE_BEFORE: PLACE}
WIDE = 22
SMALLEST_DRAW = 48  # triangles; below that a draw costs more than its triangles


class Unknown(ValueError):
    pass


class Draws:
    """The draws of a mesh list or of a placed model: raw is the first resource, gpu the one with vertices and indices."""

    def __init__(self, raw, gpu, model):
        self.raw, self.gpu = raw, gpu
        u32 = lambda o: struct.unpack_from("<I", raw, o)[0]  # noqa: E731
        if model:
            t = F._tables(raw)
            (self.mesh, n, a), (self.draw, d, b), (self.vb, k, _), (self.ib, m, _) = t[0], t[1], t[2], t[5]
            if a != 152 * n or b != 112 * d or not n == k == m:
                raise Unknown("a model's tables are not the known ones")
        else:
            F.meshes(raw)  # raises when the list is another
            n = u32(0)
            self.mesh, self.draw = 4, 8 + 152 * n
            self.vb = self.draw + 112 * u32(self.draw - 4) + 4
            self.ib = self.vb + 336 * n + 12
        self.meshes = n
        # [(mesh, record, first vertex, vertices, first index, indices)]
        self.rows, self.width, self.start = [], {}, {}
        for i in range(n):
            first, many = u32(self.mesh + 152 * i + 52), u32(self.mesh + 152 * i + 56)
            self.start[i], count, self.width[i], _ = struct.unpack_from("<4I", raw, self.ib + 16 * i)
            for d in range(first, first + many):
                at = self.draw + 112 * d
                kind, v, vs, x, xs = struct.unpack_from("<5I", raw, at + 64)
                if kind != 4 or xs % 3 or x + xs > count:
                    raise Unknown("a draw is not a list of triangles")
                self.rows.append((i, at, v, vs, x, xs))

    def vertices(self, mesh):
        """(vertices, 22) in slim.cpp's order"""
        at = self.vb + 336 * mesh
        found = [tuple(self.raw[at + 8 * i:at + 8 * i + 8]) for i in range(struct.unpack_from("<Q", self.raw, at + 288)[0])]
        start, count = struct.unpack_from("<Q", self.raw, at + 296)[0], struct.unpack_from("<I", self.raw, at + 316)[0]
        step = [max([e[1] + e[5] for e in found if e[6] == s] or [0]) for s in (0, 1)]
        have = {(e[0], e[2], e[3], e[4], e[5], e[6]): e[1] for e in found}

        def read(k, dtype, parts):
            where = start + (count * step[0] if k[5] else 0) + have[k]
            return np.ndarray((count, parts), dtype, self.gpu, where, (step[k[5]], np.dtype(dtype).itemsize)).astype("<f4")

        if set(have) - set(USED) - set(SAME) or PLACE not in have:
            raise Unknown(f"vertices of another kind: {sorted(set(have) - set(USED) - set(SAME))}")
        out = np.zeros((count, WIDE), "<f4")
        for k, (to, dtype, parts, by) in USED.items():
            if k in have:
                out[:, to:to + parts] = read(k, dtype, parts) * by
        for k, same in SAME.items():
            if k in have and (same not in have or (read(k, "<f4", k[2]) != read(same, "<f4", k[2])).any()):
                raise Unknown("vertices with a second place or picture of their own")
        if not np.isfinite(out).all():
            raise Unknown("a vertex without a place")
        return out

    def triangles(self, row):
        """The draw's triangles, vertices counted from the mesh's first"""
        i, _, v, vs, x, xs = row
        w = self.width[i]
        t = np.frombuffer(self.gpu, {2: "<u2", 4: "<u4"}[w], xs, self.start[i] + x * w).reshape(-1, 3).astype(np.int64)
        return t, (0 if len(t) == 0 or t.min() >= v and t.max() < v + vs else v)

    def jobs(self, tolerance):
        """[(row, bytes for slim.cpp, vertices the job starts at)] of the draws worth it. tolerance: {mesh: metres}"""
        out, last = [], None
        for row in self.rows:
            i, _, v, vs, _, xs = row
            if xs < 3 * SMALLEST_DRAW or tolerance.get(i, 0) <= 0:
                continue
            if last != i:
                verts, last = self.vertices(i), i
                owner = np.full(len(verts), -1)
                for r in self.rows:
                    if r[0] == i:
                        t, plus = self.triangles(r)
                        owner[(t + plus).reshape(-1)] = r[1]
                used = np.flatnonzero(owner >= 0)
                _, place = np.unique(verts[used, :3], axis=0, return_inverse=True)
                place = place.reshape(-1)
                lo, hi = np.full(place.max() + 1, 1 << 60), np.full(place.max() + 1, -1)
                np.minimum.at(lo, place, owner[used]), np.maximum.at(hi, place, owner[used])
                shared = np.zeros(len(verts), "u1")
                shared[used] = lo[place] != hi[place]
            t, plus = self.triangles(row)
            t = t + plus
            if t.min() < v or t.max() >= v + vs:
                raise Unknown("a draw reaches past its vertices")
            out.append((row, struct.pack("<2If", vs, len(t), tolerance[i]) + verts[v:v + vs].tobytes()
                        + (t - v).astype("<u4").tobytes() + shared[v:v + vs].tobytes(), v - plus))
        return out

    def apply(self, results):
        """(first resource, GPU resource) with the shorter lists. results: [(row, start of its vertices, triangles)]"""
        raw, gpu = bytearray(self.raw), bytearray(self.gpu)
        for (i, at, _, _, x, xs), start, t in results:
            if len(t) == 0 or 3 * len(t) > xs:
                raise Unknown("a result that is no result")
            w = self.width[i]
            b = (t.astype(np.int64) + start).astype({2: "<u2", 4: "<u4"}[w]).tobytes()
            o = self.start[i] + x * w
            gpu[o:o + xs * w] = b + bytes(xs * w - len(b))
            struct.pack_into("<I", raw, at + 80, 3 * len(t))
        return bytes(raw), bytes(gpu)


def run(exe, blobs, threads=6):
    """Per job its triangles as (n, 3), or None: nothing gained, or the audit found a difference. And how many it refused."""
    with tempfile.TemporaryDirectory() as tmp:
        jobs, out = Path(tmp) / "jobs", Path(tmp) / "out"
        jobs.write_bytes(struct.pack("<I", len(blobs)) + b"".join(blobs))
        subprocess.run([exe, "run", jobs, out, str(threads)], check=True)
        lines = subprocess.run([exe, "audit", jobs, out, str(threads)], capture_output=True, text=True).stdout.splitlines()[1:]
        if len(lines) != len(blobs):
            raise Unknown("the audit did not finish")
        b, at, found, refused = out.read_bytes(), 4, [], 0
        for line in lines:
            n, = struct.unpack_from("<I", b, at)
            _, before, after, lost, stray, far, back = line.split()
            same = float(lost) <= 0.002 and float(stray) <= 0.0005 and float(far) < 4 and float(back) < 4
            refused += not same
            t = np.frombuffer(b, "<u4", 3 * n, at + 4).reshape(-1, 3)
            found.append(t if same and 0 < int(after) < 0.97 * int(before) else None)
            at += 4 + 12 * n
        return found, refused


def only_slimmer(raw, gpu, new_raw, new_gpu, model):
    """Whether the new pair is the old one with nothing but shorter or reordered lists of triangles, made of each draw's own vertices"""
    if len(raw) != len(new_raw) or len(gpu) != len(new_gpu):
        return False
    d, plain_raw, plain_gpu = Draws(raw, gpu, model), bytearray(new_raw), bytearray(new_gpu)
    now = Draws(new_raw, new_gpu, model)
    if len(d.rows) != len(now.rows):
        return False
    for a, b in zip(d.rows, now.rows):
        if a[:5] != b[:5] or not 0 <= b[5] <= a[5] or (a[5] and not b[5]):
            return False
        w = d.width[a[0]]
        o = d.start[a[0]] + a[4] * w
        if b[5] != a[5] or gpu[o:o + a[5] * w] != new_gpu[o:o + a[5] * w]:
            was, is_ = d.triangles(a)[0], now.triangles(b)[0]
            if not (np.isin(is_, was).all() if b[5] != a[5] else  # the same triangles in another order (blocks.py), or fewer
                    np.array_equal(was[np.lexsort(was.T)], is_[np.lexsort(is_.T)])):
                return False
            plain_gpu[o:o + a[5] * w] = gpu[o:o + a[5] * w]
            plain_raw[a[1] + 80:a[1] + 84] = raw[a[1] + 80:a[1] + 84]
    return plain_raw == raw and plain_gpu == gpu


PIXEL = 0.0005  # of the distance, m per m: about two thirds of a Quest 3 pixel
LARGE, SMALL = 0.0007, 0.0003  # m: for what is looked at from close by; SMALL for things that can be held
FARTHEST = 0.01
WORTH = 1500  # triangles; smaller models stay


def tolerances(d, raw, model, least):
    """{mesh: metres}: by how far off a level of detail is first drawn"""
    out = {}
    size = 0
    box = {}
    for m in range(d.meshes):
        p = d.vertices(m)[:, :3]
        box[m] = p.min(0), p.max(0)
        size = max(size, float(np.linalg.norm(box[m][1] - box[m][0])))
    near = least or (LARGE if size > 3 else SMALL)
    for m in range(d.meshes):
        out[m] = near
    if model:
        for first, count, start, _ in F.detail(raw)[1]:
            for m in range(first, first + count):
                out[m] = min(FARTHEST, max(near, PIXEL * (start - size / 2)))
    return out


# Hung 3.4 m up and higher: looked at from more than 2 m
LEAST = {0x7F0E0BEE8F7FBB1D: 0.0012, 0x9F04C19C6DD1CAE7: 0.0012}


def slimmed(read, names, exe, least=LEAST):
    """{row: new bytes} for the models and mesh lists of `names`, [(name, triangles before, after)]. `least`: {name: metres}"""
    draws, blobs, whose = {}, [], []
    for model, name in names:
        rows = ((F.MODEL if model else LIST), name), ((F.MODEL_GPU if model else LIST_GPU), name)
        raw = read(rows[0])
        try:
            d = Draws(raw, read(rows[1]), model)
            if sum(r[5] for r in d.rows) < 3 * WORTH:
                continue
            jobs = d.jobs(tolerances(d, raw, model, least.get(name)))
        except (Unknown, F.FixError):
            continue  # a kind this does not read: it stays
        draws[name] = rows, d, []
        for row, blob, start in jobs:
            blobs.append(blob)
            whose.append((name, row, start))
    if not blobs:
        return {}, [], 0
    found, refused = run(exe, blobs)
    for (name, row, start), t in zip(whose, found):
        if t is not None:
            draws[name][2].append((row, start, t))
    out, said = {}, []
    for name, (rows, d, results) in draws.items():
        if results:
            out[rows[0]], out[rows[1]] = d.apply(results)
            before = sum(r[5] for r in d.rows) // 3
            said.append((name, before, before - sum(r[0][5] // 3 - len(r[2]) for r in results)))
    return out, sorted(said, key=lambda r: r[2] - r[1]), refused
