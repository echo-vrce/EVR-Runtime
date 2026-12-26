"""The Christmas lobby's tables for use with combat, made by drawing it: which pieces show at least PIXELS pixels from where.

    python see.py read  --work <work of prepare.py> --pack <content-xmas.zip> --combat <content-combat.zip> --cells <folder> --blocks <folder> --dir <folder>
    python see.py cast  --dir <folder> corners | centres | random <seed>      each about a quarter of an hour, one after another; every one adds
    python see.py write --dir <folder>       evr_sight_combat.bin, _combat_pieces.bin, _combat_blocks.bin, _combat_movers.bin
    python see.py check --dir <folder> <places> <seed>      draws what the tables hide over what they keep: any pixel is a mistake

--cells: sight.py's `scene --combat` folder once cast (its seen.bin says which cells are places); --blocks: its `blocks --combat` folder.
Needs moderngl and a graphics card, and python without -I.

Only opaque materials hide anything (their type is "Forward Opaque"; cutouts have one of their own, "Alpha Tested"), only from their
front, and only as far as the game draws the piece. Combat's level meshes hide nothing, nor do the loose models and decals that follow
the placed pieces in the game's lists: those may move, and the runtime shows whatever is not where the table has it.
Made from the game's files: never commit or upload what it writes.
"""
import argparse
import collections
import pickle
import struct
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import numpy as np  # noqa: E402
import blocks  # noqa: E402
import sight as S  # noqa: E402
import xmas_fix as F  # noqa: E402
from radstore import ANDROID, MAIN, XMAS, Store, symbol  # noqa: E402

PIXELS, FACE_SIZE = 16, 1700  # 4 by 4 of a side of a cube around the eye: as fine as the game at a resolution of 0.85
HOLOGRAM = S.MOVERS[-1][1]
CULLED = symbol("COcclusionCullCRAndroid")
LOOSE = symbol("CInstanceModelCRAndroid")
SCENES = symbol("CGSceneResourceAndroid")
FACES = (((1, 0, 0), (0, 1, 0)), ((-1, 0, 0), (0, 1, 0)), ((0, 1, 0), (0, 0, 1)), ((0, -1, 0), (0, 0, 1)), ((0, 0, 1), (0, 1, 0)), ((0, 0, -1), (0, 1, 0)))
OPAQUE = "PQLH"  # kinds whose opaque triangles hide others


def placed(v, t):
    """Triangles where an actor (rotation, place, scale) stands; mirrored ones turned round again"""
    q = (np.array(F.turned_all(v[:4], np.asarray(t, float).reshape(-1, 3) * v[7:10])) + v[4:7]).reshape(-1, 3, 3)
    return q[:, ::-1] if v[7] * v[8] * v[9] < 0 else q


class Scene:
    """All that is drawn, as items: (kind, number, ...) with triangles. Kinds: P the lobby's placed pieces and p its loose models, by
    their place in the game's list; Q and q the same of combat's part; L, C the levels' own meshes; H the hologram; A, B lights, bulbs"""

    def __init__(self, a, tmp):
        base, addon = Store.open(a.work / "base" / ANDROID), Store.open(a.work / "addon" / ANDROID, only=[1])
        self.xmas = [S.opened(a.pack, Path(tmp) / n, n) for n in (XMAS, MAIN)]
        self.combat = S.opened(a.combat, Path(tmp) / "combat", MAIN)
        self.base, self.addon = base, addon
        self.items, self.tris, self.solid, self.key, self.reach, self.middle = [], [], [], [], [], []
        self.materials = {k[1] for st in self.stores() for k in st.rows if k[0] == S.MATERIAL}
        self.models = {k[1] for st in self.stores() for k in st.rows if k[0] == F.MODEL}
        self.kinds = {}

    def stores(self):
        return (*self.xmas, self.combat, self.addon, self.base)

    @staticmethod
    def first(stores, base, k):
        return next((s for s in stores if k in s.rows and s.package(k) == 1), base).read(k)

    def hub(self, k):
        return self.first((*self.xmas, self.addon), self.base, k)

    def far(self, k):
        return self.first((self.combat,), self.base, k)

    def opaque(self, m, read):
        if m not in self.kinds:
            try:
                self.kinds[m] = read((S.MATERIAL, m))[24:28] == blocks.SOLID
            except (KeyError, StopIteration):
                self.kinds[m] = False
        return self.kinds[m]

    def add(self, item, t, solid=False, key=None, reach=1e9, middle=(0, 0, 0)):
        self.items.append(item)
        self.tris.append(np.asarray(t, "<f4").reshape(-1, 3, 3))
        self.solid.append(solid)
        self.key.append(key)
        self.reach.append(reach)
        self.middle.append(middle)

    def pieces(self, kind, level, read):
        """The placed pieces of a level, their nearest detail; how many are in the game's list, and those behind the placed ones"""
        raw = read((F.PLACED[0], level))
        models, actors = F.placed_models(raw), F.Actors(read((F.ACTORS[0], level)))
        w = np.frombuffer(raw[:len(raw) // 8 * 8], "<u8")
        order = list(dict.fromkeys(int(x) for x in w[np.isin(w, np.array(list(models), "<u8"))]))
        listed = read((CULLED, level))
        names = [struct.unpack_from("<Q", listed, 0x38 + 32 * i + 8)[0] for i in range(struct.unpack_from("<Q", listed, 0x28)[0])]
        if names[:len(order)] != order:
            raise F.FixError("the culling list has another order than the pieces")
        for j, e in enumerate(order):
            m, v = models[e], actors.get(e)
            if max(v[7:10]) <= 2 * F.HIDDEN:
                continue
            raw, gpu = read((F.MODEL, m)), read((F.MODEL_GPU, m))
            t, corners = F._tables(raw), F.model_meshes(raw)
            size = struct.unpack_from("<Q", raw, 0x2B8)[0]
            rows = [struct.unpack_from("<2I4f", raw, len(raw) - 8 - size + 24 * i) for i in range(size // 24)]
            for i in range(rows[0][0], rows[0][0] + rows[0][1]):
                draw, many = struct.unpack_from("<2I", raw, t[0][0] + 152 * i + 52)
                for d in range(t[1][0] + 112 * draw, t[1][0] + 112 * (draw + many), 112):
                    at, count = struct.unpack_from("<2I", raw, d + 76)
                    mat = struct.unpack_from("<Q", raw, t[5][0] + t[5][2] + 8 * struct.unpack_from("<I", raw, d + 40)[0])[0]
                    self.add((kind, j), placed(v, F.triangles(gpu, corners[i])[at // 3:(at + count) // 3]), self.opaque(mat, read),
                             (struct.unpack_from("<Q", raw, t[0][0] + 152 * i)[0], at, count), rows[-1][4] * max(v[7:10]), v[4:7])
        return order, models, names

    def loose(self, kind, level, read, names, begin):
        """What follows the placed pieces: models with all their far versions; anything else (decals) as a box twice its size"""
        raw, actors = read((LOOSE, level)), F.Actors(read((F.ACTORS[0], level)))
        w = [int(x) for x in np.frombuffer(raw[:len(raw) // 8 * 8], "<u8")]
        model = collections.defaultdict(set)
        for i in range(72 + 3 * struct.unpack_from("<Q", raw, 0x28)[0], len(w)):
            if w[i] in actors.at:
                model[w[i]] |= set([x for x in w[i + 1:i + 10] if x in self.models][:1])
        for j, e in enumerate(names[begin:], begin):
            if e not in actors.at:
                continue
            v = actors.get(e)
            for m in sorted(model.get(e, ())):
                gpu = read((F.MODEL_GPU, m))
                self.add((kind, j), placed(v, np.concatenate([F.triangles(gpu, q) for q in F.model_meshes(read((F.MODEL, m)))])))
            if not model.get(e):
                c = np.array([[x, y, z] for x in (-1, 1) for y in (-1, 1) for z in (-1, 1)], float)
                c = np.array(F.turned_all(v[:4], c * (np.array(v[7:10]) + 0.05))) + v[4:7]
                self.add((kind, j), c[np.array([(0, 1, 3), (0, 3, 2), (4, 6, 7), (4, 7, 5), (0, 4, 5), (0, 5, 1), (2, 3, 7), (2, 7, 6),
                                                (0, 2, 6), (0, 6, 4), (1, 5, 7), (1, 7, 3)])])

    def meshes(self, kind, model, read, v=None, number=None):
        raw, gpu = read((S.MESHES, model)), read((S.MESHES_GPU, model))
        n = struct.unpack_from("<I", raw, 0)[0]
        try:
            mats = S.materials(read((SCENES, model)), self.materials)
        except F.FixError:
            mats = {}  # nothing known: it hides nothing
        for i, q in enumerate(F.meshes(raw)):
            t = F.triangles(gpu, q)
            t = t if v is None else placed(v, t)
            draw, many = struct.unpack_from("<2I", raw, 4 + 152 * i + 52)
            for d in range(8 + 152 * n + 112 * draw, 8 + 152 * n + 112 * (draw + many), 112):
                at, count = struct.unpack_from("<2I", raw, d + 76)
                p = t[at // 3:(at + count) // 3]
                if len(p) and np.isfinite(p).all() and np.ptp(p.reshape(-1, 3), axis=0).max() <= 2000:
                    self.add((kind, i if number is None else number), p, self.opaque(mats.get(struct.unpack_from("<I", raw, d + 40)[0], 0), read),
                             (struct.unpack_from("<Q", raw, 4 + 152 * i)[0], at, count))

    def alone(self, kind, model):
        """The draws of a kind that no other model has too: the runtime knows a draw by its mesh's name and stretch"""
        mine = [k for k, i in zip(self.key, self.items) if i[0] == kind]
        some, bad = set(mine), set()
        for st in self.stores():
            for t, m in st.rows:
                if t in (F.MODEL, S.MESHES) and (t, m) != (S.MESHES, model) and (st is self.base or st.package((t, m)) == 1):
                    same = some.intersection(S.drawn(st.read((t, m)), t == F.MODEL))
                    if len(same) * 2 < len(some):  # else a level made from this one, never there with it
                        bad |= same
        return sorted(k for k in some if mine.count(k) == 1 and k not in bad)


def read(a):
    a.dir.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=a.dir) as tmp:
        s = Scene(a, tmp)
        hub, models, listed = s.pieces("P", F.HUB, s.hub)
        s.meshes("L", F.HUB, s.hub)
        s.meshes("C", S.COMBAT_LOBBY, s.far)
        s.meshes("H", HOLOGRAM, s.far, S.placed_movers(s.far, S.COMBAT_LOBBY, HOLOGRAM)[0], 0)
        far, _, listed2 = s.pieces("Q", S.COMBAT_LOBBY, s.far)
        s.loose("p", F.HUB, s.hub, listed, len(hub))
        s.loose("q", S.COMBAT_LOBBY, s.far, listed2, len(far))
        rows = []
        for kind, (level, model, parts) in zip("AB", S.MOVERS):
            for n, v in enumerate(S.placed_movers(s.hub, level, model)):
                at, count = len(rows), struct.unpack_from("<I", s.hub((S.MESHES, model)), 0)[0] if parts else 1
                rows += [struct.pack("<Q3fI", model, *v[4:7], i if parts else S.WHOLE) for i in range(count)]
                first = len(s.items)
                s.meshes(kind, model, s.hub, v, None if parts else 0)
                s.items[first:] = [(k, at + i) for k, i in s.items[first:]]
        v = S.placed_movers(s.far, S.COMBAT_LOBBY, HOLOGRAM)[0]
        rows.append(struct.pack("<Q3fI", HOLOGRAM, *v[4:7], S.WHOLE))
        s.items = [(k, len(rows) - 1) if k == "H" else (k, i) for k, i in s.items]
        # the blocks: sight.py's, and the draws of combat's level and of the hologram as combat's pack has it
        b = (a.blocks / "blocks.bin").read_bytes()
        nd, nb = struct.unpack_from("<2I", b, 4)
        draws = [struct.unpack_from("<Q4I", b, 12 + 24 * i) for i in range(nd)]
        size = [struct.unpack_from("<If", b, 12 + 24 * nd + 8 * i) for i in range(nb)]
        box = list(np.fromfile(a.blocks / "box.bin", "<f4").reshape(-1, 6))
        count, begin = [len(t) for t in s.tris], np.r_[0, np.cumsum([len(t) for t in s.tris])]
        by, detail = collections.defaultdict(list), collections.defaultdict(set)
        for i, k in enumerate(s.key):
            by[k].append(i)
        for j, e in enumerate(hub):
            for k in S.drawn(s.hub((F.MODEL, models[e])), True):
                detail[k].add(j)
        block, unknown, with_piece = np.full(begin[-1], -1, int), [], []
        for *k, at, many in draws:
            i = [i for i in by[tuple(k)] if s.items[i][0] in "PLH"]
            if len(i) == 1:
                o = begin[i[0]]
                for j in range(at, at + many):
                    block[o:o + size[j][0] // 3] = j
                    o += size[j][0] // 3
            elif tuple(k) in detail:  # of a far version: seen where its piece is
                with_piece += [(j, p) for j in range(at, at + many) for p in detail[tuple(k)]]
            else:
                unknown += range(at, at + many)
        had = {d[:3] for d in draws}
        for kind, model in (("C", S.COMBAT_LOBBY), ("H", HOLOGRAM)):
            for k in s.alone(kind, model):
                if k not in had:
                    i = next(i for i in by[k] if s.items[i][0] == kind)
                    q = s.tris[i].reshape(-1, 3)
                    block[begin[i]:begin[i + 1]] = len(size)
                    draws.append((*k, len(size), 1))
                    size.append((3 * count[i], blocks.surface(s.tris[i])))
                    box.append(np.r_[q.min(0) - 0.02, q.max(0) + 0.02])
        for st in (*s.xmas, s.combat):
            for m in st.maps.values():
                m.close()
    c = (a.cells / "seen.bin").read_bytes()
    nx, ny, nz, n = map(int, struct.unpack_from("<4f", c, 16))
    np.savez(a.dir / "lobby.npz", tris=np.concatenate(s.tris), item=np.repeat(np.arange(len(count)), count), solid=np.array(s.solid),
             reach=np.array(s.reach), middle=np.array(s.middle, float), block=block, grid=np.frombuffer(c[:28], "<f4"),
             done=np.frombuffer(c, "u1", nx * ny * nz, 32 + nx * ny * nz * ((n + 7) // 8)), box=np.array(box, "<f4"))
    (a.dir / "lobby.pkl").write_bytes(pickle.dumps((s.items, len(listed), len(listed2), draws, size, with_piece, unknown, rows)))
    print(f"{begin[-1]} triangles, {collections.Counter(k for k, _ in s.items)}, {len(size)} blocks, {len(unknown)} of them unknown")


class Lobby:
    """What read() wrote. A row of the answer: a bit per listed piece of the lobby, of combat's part, per block, per row of the movers"""

    def __init__(self, d):
        z = np.load(d / "lobby.npz")
        self.items, *n, self.draws, self.size, with_piece, unknown, self.rows = pickle.loads((d / "lobby.pkl").read_bytes())
        self.tris, self.box, self.grid, self.done = z["tris"], z["box"], z["grid"], z["done"]
        self.n = (*n, len(self.size), len(self.rows))
        self.at = np.r_[0, np.cumsum(self.n)]
        kind = np.array([k for k, _ in self.items])
        self.hides = z["solid"][z["item"]] & np.isin(kind, list(OPAQUE))[z["item"]]
        self.reach = np.c_[z["middle"], np.minimum(z["reach"] * 0.95, 1e9)].astype("f4")[z["item"]]
        both, self.part = np.unique(z["item"].astype(np.int64) * (self.n[2] + 1) + z["block"] + 1, return_inverse=True)
        self.part, self.parts = self.part.reshape(-1).astype("i4"), len(both)  # a part: one block of one item
        of, link = {"P": 0, "p": 0, "Q": 1, "q": 1, "A": 3, "B": 3, "H": 3}, []
        by_piece = collections.defaultdict(list)
        for p, x in enumerate(both):
            (k, i), b = self.items[x // (self.n[2] + 1)], x % (self.n[2] + 1) - 1
            if k in of:
                link.append((p, self.at[of[k]] + i))
            if b >= 0:
                link.append((p, self.at[2] + b))
            if k == "P":
                by_piece[i].append(p)
        kept = np.array(link)
        self.of_part = kept[:, 0], kept[:, 1]
        link += [(p, self.at[2] + j) for j, i in with_piece for p in by_piece[i]]
        self.link = tuple(np.array(link).T)
        self.always = np.ones(self.at[-1], bool)  # nothing known of it: it stays
        self.always[self.link[1]] = False
        self.always[self.at[2] + np.array(unknown, int)] = True

    def cells(self):
        nx, ny, _ = map(int, self.grid[4:7])
        i = np.flatnonzero(self.done)
        return i, np.stack([i % nx, i // nx % ny, i // nx // ny], 1)


def turned(e, f, u):
    """The matrix of a view of 90 degrees from e"""
    f, u, near, far = np.array(f, float), np.array(u, float), 0.05, 400.0
    r = np.cross(f, u)
    v, p = np.eye(4), np.diag([1.0, 1.0, 0, 0])
    v[0, :3], v[1, :3], v[2, :3] = r, np.cross(r, f), -f
    v[:3, 3] = -v[:3, :3] @ np.array(e)
    p[2, 2], p[2, 3], p[3, 2] = -(far + near) / (far - near), -2 * far * near / (far - near), -1
    return (p @ v).T.astype("f4").tobytes()


class Eye:
    """Pixels of every part around a place. hidden: parts that are not there; then only those count"""

    def __init__(self, lobby):
        import moderngl
        self.gl, self.parts = moderngl, lobby.parts
        c = self.c = moderngl.create_standalone_context(require=430)
        self.p = c.program(vertex_shader="""#version 430
            layout(std430, binding=1) buffer H { uint hidden[]; };
            uniform mat4 m; uniform vec3 eye; uniform int hides; uniform int gone; in vec3 p; in vec4 reach; in int i; flat out int part;
            void main() {
                bool off = hides == 1 ? (hidden[i] == 1u || distance(eye, reach.xyz) > reach.w) : gone == 1 && hidden[i] == 0u;
                gl_Position = off ? vec4(2, 2, 2, 1) : m * vec4(p, 1); part = i;
            }""", fragment_shader="""#version 430
            layout(early_fragment_tests) in; layout(std430, binding=0) buffer N { uint n[]; }; flat in int part;
            void main() { atomicAdd(n[part], 1u); }""")

        def drawn(k):
            n = np.repeat
            return c.vertex_array(self.p, [(c.buffer(np.ascontiguousarray(lobby.tris[k].reshape(-1, 3)).tobytes()), "3f", "p"),
                                           (c.buffer(n(lobby.reach[k], 3, 0).tobytes()), "4f", "reach"), (c.buffer(n(lobby.part[k], 3).tobytes()), "1i", "i")])
        self.solid, self.all = drawn(lobby.hides), drawn(np.ones(len(lobby.tris), bool))
        self.count, self.unused, self.off = (c.buffer(reserve=4 * self.parts) for _ in range(3))
        self.f = c.framebuffer(color_attachments=[c.renderbuffer((FACE_SIZE,) * 2, 1)], depth_attachment=c.depth_renderbuffer((FACE_SIZE,) * 2))
        self.f.use()
        self.f.color_mask = (False,) * 4
        c.enable(moderngl.DEPTH_TEST)
        c.depth_func, c.front_face, c.cull_face = "<=", "ccw", "back"

    def look(self, e, hidden=None):
        c, p, f = self.c, self.p, self.f
        p["eye"].value, p["gone"].value = tuple(map(float, e)), int(hidden is not None)
        self.off.write(np.zeros(self.parts, "u4").tobytes() if hidden is None else hidden.astype("u4").tobytes())
        self.off.bind_to_storage_buffer(1)
        self.count.clear()
        for face in FACES:
            p["m"].write(turned(e, *face))
            f.depth_mask = True
            f.clear(depth=1.0)
            c.enable(self.gl.CULL_FACE)
            self.unused.bind_to_storage_buffer(0)
            p["hides"].value = 1
            self.solid.render()
            c.disable(self.gl.CULL_FACE)
            f.depth_mask = False
            self.count.bind_to_storage_buffer(0)
            p["hides"].value = 0
            if hidden is None:
                c.polygon_offset = (-2.0, -4.0)  # a surface does not hide itself
            self.all.render()
            c.polygon_offset = (0, 0)
        c.memory_barrier()
        return np.frombuffer(self.count.read(), "u4").astype(np.int64)


def cast(a):
    s, file = Lobby(a.dir), a.dir / "seen.npy"
    eye, (cells, at), lo = Eye(s), s.cells(), s.grid[:3].astype(float)
    seen = np.load(file) if file.exists() else np.zeros((len(cells), (s.at[-1] + 7) // 8), "u1")
    if a.how == "corners":
        to = {tuple(p): i for i, p in enumerate(at.tolist())}
        eight = [(k & 1, k >> 1 & 1, k >> 2) for k in range(8)]
        places = np.unique((at[:, None] + np.array(eight)[None]).reshape(-1, 3), axis=0)
        near = [[to[q] for g in eight if (q := (p[0] - g[0], p[1] - g[1], p[2] - g[2])) in to] for p in places.tolist()]
    else:
        places, near = at + (0.5 if a.how == "centres" else np.random.default_rng(a.seed).random((len(at), 3))), [[i] for i in range(len(at))]
    always, new, large, begin = np.packbits(s.always, bitorder="little"), 0, 0, time.time()
    for i, (p, cs) in enumerate(zip(places * float(s.grid[3]) + lo, near)):
        n = eye.look(p)
        most = np.zeros(s.at[-1], np.int64)
        np.maximum.at(most, s.link[1], n[s.link[0]])
        row = np.packbits(most >= PIXELS, bitorder="little") | always
        for j in cs:
            if len(cs) == 1:
                q = most[np.unpackbits(row & ~seen[j], bitorder="little")[:s.at[-1]].astype(bool)]
                new, large = new + len(q), large + int((q >= 64).sum())
            seen[j] |= row
        if i % 10000 == 9999:
            np.save(file, seen)
            print(f"{i + 1} of {len(places)}, {time.time() - begin:.0f} s", flush=True)
    np.save(file, seen)
    print(f"{a.how}: {len(places)} places; {new / len(places):.2f} a place were not known yet, {large / len(places):.3f} of 64 pixels or more")


def with_neighbours(seen, at):
    """What the six cells beside one see counts for it too: a slit shows only from a layer thinner than the places cast() tried."""
    to, out = {tuple(p): i for i, p in enumerate(at.tolist())}, seen.copy()
    for x, y, z in ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1)):
        j = np.array([to.get((p[0] + x, p[1] + y, p[2] + z), -1) for p in at.tolist()])
        out[j >= 0] |= seen[j[j >= 0]]
    return out


def write(a):
    s = Lobby(a.dir)
    cells, at = s.cells()
    seen = np.unpackbits(with_neighbours(np.load(a.dir / "seen.npy"), at), axis=1, bitorder="little")[:, :s.at[-1]]
    item = np.repeat(np.arange(len(s.items)), np.diff(np.r_[np.flatnonzero(np.r_[True, np.diff(np.load(a.dir / "lobby.npz")["item"]) != 0]), len(s.tris)]))

    def boxes(kinds, n):
        out = np.tile(np.array((0, S.NOWHERE, 0, 0.01, S.NOWHERE + 0.01, 0.01), "f4"), (n, 1))
        some = np.isin(np.array([k for k, _ in s.items]), list(kinds))
        number = np.array([i for _, i in s.items])[item]
        for t, i in ((s.tris[some[item]], number[some[item]]),):
            lo, hi = np.full((n, 3), 1e9, "f4"), np.full((n, 3), -1e9, "f4")
            np.minimum.at(lo, i, t.min(1))
            np.maximum.at(hi, i, t.max(1))
            out[lo[:, 0] < 1e8] = np.concatenate([lo, hi], 1)[lo[:, 0] < 1e8]
        return out

    def put(name, part, box, before=b""):
        bits = np.packbits(seen[:, s.at[part]:s.at[part + 1]], axis=1, bitorder="little")
        full = np.zeros((len(s.done), bits.shape[1]), "u1")
        full[cells] = bits
        with tempfile.TemporaryDirectory(dir=a.dir) as tmp:
            (Path(tmp) / "seen.bin").write_bytes(s.grid.tobytes() + struct.pack("<f", s.n[part]) + full.tobytes() + s.done.tobytes())
            box.astype("<f4").tofile(Path(tmp) / "box.bin")
            (a.dir / name).write_bytes(before + S.table(Path(tmp)))

    put("evr_sight_combat.bin", 0, boxes("Pp", s.n[0]))
    put("evr_sight_combat_pieces.bin", 1, boxes("Qq", s.n[1]))
    put("evr_sight_combat_blocks.bin", 2, s.box, b"EVRB" + struct.pack("<2I", len(s.draws), len(s.size))
        + b"".join(struct.pack("<Q4I", *d) for d in s.draws) + b"".join(struct.pack("<If", *x) for x in s.size))
    put("evr_sight_combat_movers.bin", 3, boxes("ABH", s.n[3]) + np.array([-0.05] * 3 + [0.05] * 3, "f4"),
        b"EVRM" + struct.pack("<I", len(s.rows)) + b"".join(s.rows))


class Table:
    """As the runtime reads it (sight.h)"""

    def __init__(self, b):
        self.lo, (self.cell,), self.n = np.array(struct.unpack_from("<3f", b, 8)), struct.unpack_from("<f", b, 20), struct.unpack_from("<3I", b, 24)
        self.pieces, rows = struct.unpack_from("<2I", b, 36)
        at, cells, self.wide = 44 + 24 * self.pieces, self.n[0] * self.n[1] * self.n[2], (self.pieces + 7) // 8
        self.index = np.frombuffer(b, "<u2", cells, at)
        self.rows = np.frombuffer(b, "u1", rows * self.wide, at + 2 * cells).reshape(-1, self.wide)

    def seen(self, e):
        out = np.zeros(self.wide, "u1")
        for k in range(8):
            q = np.floor((np.array(e) + [0.12 if k >> i & 1 else -0.12 for i in range(3)] - self.lo) / self.cell).astype(int)
            if (q >= 0).all() and (q < np.array(self.n)).all():
                r = self.index[q[0] + self.n[0] * (q[1] + self.n[1] * q[2])]
                out |= self.rows[r] if r != 0xFFFF else 0
        return np.unpackbits(out, bitorder="little")[:self.pieces].astype(bool)


def check(a):
    s, rng = Lobby(a.dir), np.random.default_rng(a.seed)
    eye, at = Eye(s), s.cells()[1]
    b = [(a.dir / f"evr_sight_combat{n}.bin").read_bytes() for n in ("", "_pieces", "_blocks", "_movers")]
    tables = [Table(x[x.index(b"EVRV"):]) for x in b]
    lost, worst = [], []
    for c in rng.choice(len(at), min(a.places, len(at)), replace=False):
        e = s.grid[:3] + (at[c] + rng.random(3)) * s.grid[3]
        keep, hidden = np.concatenate([t.seen(e) for t in tables]), np.zeros(s.parts, bool)
        np.logical_or.at(hidden, s.of_part[0], ~keep[s.of_part[1]])
        n = eye.look(e, hidden)
        lost.append(int(n.sum()))
        worst.append((int(n.max()), tuple(np.round(e, 1).tolist())))
    print(f"{len(lost)} places: {np.mean(lost):.1f} of 17 million pixels wrong, {np.mean(np.array(lost) > 100):.2%} of the places over 100; "
          f"places where one thing misses over 64: {np.mean([w > 64 for w, _ in worst]):.2%}; the worst things: {sorted(worst, reverse=True)[:5]}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    for name in ("read", "cast", "write", "check"):
        q = sub.add_parser(name)
        q.add_argument("--dir", type=Path, required=True)
        if name == "read":
            for n in ("work", "pack", "combat", "cells", "blocks"):
                q.add_argument("--" + n, type=Path, required=True)
        elif name == "cast":
            q.add_argument("how", choices=("corners", "centres", "random"))
            q.add_argument("seed", type=int, nargs="?", default=0)
        elif name == "check":
            q.add_argument("places", type=int)
            q.add_argument("seed", type=int)
    a = p.parse_args()
    {"read": read, "cast": cast, "write": write, "check": check}[a.what](a)


if __name__ == "__main__":
    main()
