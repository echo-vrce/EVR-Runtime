"""The Christmas lobby's data as the working add-on has it, corrected. build_content.py puts the result in the pack and
verify.py checks it (xmas_check.py).

The add-on's Quest lobby is PC's from before PC's own corrections (the "evr-posterspots" ... "evr-frostposters" maps):

* stock pieces that Christmas rebuilt are still drawn, a few millimetres from the Christmas copy, partly in front of it and
  partly behind. PC takes them out. On Quest the stock lobby is one mesh list, so their triangles are made empty
  (xmas_hub_tris.txt, "hide");
* Christmas' own posters and screens stand on the stock lobby's poster spots, and the stock boards there, which show the
  CDN's pictures, are hidden. PC turns that round. So here: SPOTS back, CHRISTMAS_BOARDS away, and the frames behind the
  centre screen back ("show");
* the lobby's big news board (the server names its picture) is one of those boards. Its Christmas copy, and 16 others, wear
  a hand-drawn "XMAS Lobby" note, white with red letters. None is in view any more; the three pictures become one grey
  block each (PLACEHOLDERS, 6.6 MB less to load);
* three pieces are in the level twice, in the same place;
* six models (80 pieces: lamps, garlands' bulbs, posters' light bars) are not drawn from further than 12 m, the end of their
  only level of detail. FAR, FAR_SMALL;
* combat opens the wall to its own part of the lobby, and the Christmas lobby was made on top of that. Without combat the
  wall must be closed, or it is a hole into nothing: hub_mesh(closed=True), as quest_sets.py does for the collision;
* two stock grab poles came through the Christmas wood behind the nutcrackers ("hide" too), and the snowstorm of the
  "make it snow" button was thin and outside its room (xmas_storm.py);
* one triangle of the ceiling vent by the fireplace was empty, a hole into nothing ("show").

An actor or a placed piece is hidden the way the add-on hides them: scale 1e-4, in both tables that hold it.
"""
import collections
import math
import struct
from pathlib import Path

import numpy as np

import xmas_storm
from radstore import symbol

HUB = symbol("mpl_lobby_b2_lowspec")
MESH = (symbol("CGMeshListResourceAndroid"), HUB)
MESH_GPU = (symbol("CGMeshListResourceAndroidGPU"), HUB)
ACTORS = (symbol("CActorDataResourceAndroid"), HUB)
TRANSFORMS = (symbol("CTransformCRAndroid"), HUB)
PLACED = (symbol("CStaticInstanceModelCRAndroid"), HUB)
STORM = (symbol("CGParticleEffectResourceAndroid"), xmas_storm.EFFECT)
MODEL = symbol("CGInstancedModelResourceAndroid")
MODEL_GPU = symbol("CGInstancedModelResourceAndroidGPU")
HIDDEN = 1e-4

_h = lambda s: [int(x, 16) for x in s.split()]  # noqa: E731
# The stock lobby's poster boards: door posters, wall posters, the ring's six screens, the centre screen,
# the big news board.
SPOTS = _h("c6fa8171e442f655 571e648477d9bde7 81ea7cd9907a3a0d 2ce4f76e51f516e3 c90c5b3ab29365a3 6402d08d731c494d"
           " 11b9024985281691 1ecb1d85fb183279 a8a8eee95ec39d25"
           " f0e499014890724d 01634b992363c9bb 8fbcdb3de336a363 b6a9b922e788b3a5 472e6bba8c7b0853 7e3b09a588c51895"
           " 40bbdfe5ce8181c5 144685d0f347e8b5")
# What Christmas put there: 25 placed pieces and two actors.
CHRISTMAS_BOARDS = _h("c44e4c17c793b62f 199e82b7f2b6eb5e 7b8f2177a96c73e2 7f33512e1924a2bd 7f427f9639f48e04 3381c845e61c181f"
                      " 97f4cbc700fce6c4 8392b9171f2ab733 a605022cfa639d0c 1349655a87f67fde 18406ce11998267b 9508bfecc2c7297f"
                      " d1ba55bb6e0b0875 0e169bad1951128a 7cadc6be2f23f8c2 074afe84d7d1b358 7d18083895181e3a 87e9682d104563a5"
                      " 4a9000380d0e4a8d f4c3dad8d3f37974 16bbb127bd8e28e7 62aed9b6d64845e5 17836a0b41a75cd0"
                      " 48e849aec7c13ec6 23e64d3975936e52 e0a60078ccd8b9db 3c69914e9778b75a")
# The "XMAS Lobby" note: 1024 x 512 in 37 layers (no board of ours names it), 1024 x 512, 256 x 128.
PLACEHOLDERS = _h("20271baeef37e7b9 0d2c98aaeb685cbd b4bd0d5a9c4dba52")
TEXTURE, TEXTURE_GPU = symbol("CGTextureResourceAndroid"), symbol("CGTextureResourceAndroidGPU")
TWICE = _h("f583819deab11f4c ef01b55c69088448 640a4c16b62a5ad2")  # the second of each pair
# A stock poster in the opening of the Christmas frame around it, as on PC: {board: (scale or None, right, up, out)} in metres,
# along the board, up, and off the wall.
WALL = (-0.0956, 0.0, 0.9954)
FIT = {0x11B9024985281691: (None, -0.131, -0.170, 0.06), 0x1ECB1D85FB183279: (None, -0.131, 0.104, 0.06),
       0xC90C5B3AB29365A3: (0.9, 0.111, -0.006, 0.0), 0x6402D08D731C494D: (0.9, -0.110, -0.006, 0.0)}
# How far a piece has to be drawn: until it is half a degree wide, about 11 of the headset's pixels. Echo multiplies the
# distance in a model's table by the size a piece is placed at (CBaseInstanceModelCS::UpdateWorldTransforms), so a present at
# half its size ends at half the distance: with 36 m for every present 219 pieces went between 11 and 30 m, each still 1.7
# degrees wide, and a player saw them vanish while looking at them. Pieces of one model are drawn together: this costs about
# 3 more draws and 10,000 triangles in the widest views.
SMALLEST = math.radians(0.5)
FAR, FAR_SMALL = 100.0, 36.0  # the lobby is 70 m long
WALL_MESHES = (0, 36, 70, 73, 74)  # where combat opened the wall; it emptied 60 and 72 (the stock hologram map) for good


class FixError(ValueError):
    pass


def tri_lists(path=Path(__file__).with_name("xmas_hub_tris.txt")):
    """{"hide" | "show" | "collar": {mesh: [triangle numbers]}}"""
    out = collections.defaultdict(lambda: collections.defaultdict(list))
    for line in path.read_text(encoding="utf-8").splitlines():
        w = line.split("#")[0].split()
        if not w:
            continue
        for part in w[2].split(","):
            a, _, b = part.partition("-")
            out[w[0]][int(w[1])] += range(int(a), int(b or a) + 1)
    return {k: dict(v) for k, v in out.items()}


# The lobby's mesh list -------------------------------------------------------------------------------------------------
def meshes(primary):
    """[(position offset, position stride, position type, vertices, index offset, indices, index size)]"""
    u32 = lambda o: struct.unpack_from("<I", primary, o)[0]  # noqa: E731
    n = u32(0)
    o = 4 + 152 * n
    o += 4 + 112 * u32(o)
    if u32(o) != n:
        raise FixError("mesh list: as many vertex buffers as meshes expected")
    vb = o + 4
    ib = vb + 336 * n + 8
    if u32(ib) != n or u32(ib - 8) or u32(ib - 4):
        raise FixError("mesh list: as many index buffers as meshes expected")
    out = []
    for i in range(n):
        a = vb + 336 * i
        start, count, size, _ = struct.unpack_from("<4I", primary, ib + 4 + 16 * i)
        out.append((*_positions(primary, a, struct.unpack_from("<Q", primary, a + 288)[0]), start, count, size))
    return out


def _positions(b, at, used):
    """(offset, stride, bytes, vertices) of a vertex buffer's positions. An element: use, offset, 3 more, bytes, stream."""
    elements = [b[at + 8 * i:at + 8 * i + 8] for i in range(used)]
    pos = [e for e in elements if e[0] == 0]
    if not pos or pos[0][5] not in (8, 12, 16):
        raise FixError("a vertex buffer without positions")
    start, count = struct.unpack_from("<Q", b, at + 296)[0], struct.unpack_from("<I", b, at + 296 + 20)[0]
    width = [max([e[1] + e[5] for e in elements if e[6] == k] or [0]) for k in (0, 1)]
    e = pos[0]
    return start + (count * width[0] if e[6] else 0) + e[1], width[1 if e[6] else 0], e[5], count


def triangles(gpu, mesh):
    """The corners of one of meshes()' or model_meshes()' meshes: (triangles, 3, 3)"""
    at, step, size, count, start, indices, width = mesh
    v = np.ndarray((count, 3), "<f2" if size == 8 else "<f4", gpu, at, (step, 2 if size == 8 else 4)).astype(float)
    return v[np.frombuffer(gpu, {2: "<u2", 4: "<u4"}[width], indices // 3 * 3, start).reshape(-1, 3)]


def hub_mesh(stock, combat, christmas, closed):
    """The lobby's triangles. Each argument: (primary, GPU bytes). `closed`: the wall combat opens is closed."""
    lists, s, c, x = tri_lists(), *(_indices(*q) for q in (stock, combat, christmas))
    raw = bytearray(christmas[1])
    out = {m: t.copy() for m, t in x.items()}
    for m, tris in lists["hide"].items():
        out[m][tris] = out[m][tris][:, :1]
    show = [lists["show"]] + ([lists["collar"]] if closed else [])
    for part in show:
        for m, tris in part.items():
            out[m][tris] = s[m][tris]
    if closed:
        for m in WALL_MESHES:
            n = len(s[m])
            opened = np.flatnonzero(_full(s[m]) & ~_full(c[m][:n]))
            out[m][opened] = s[m][opened]
            out[m][n:] = out[m][n:][:, :1]
    for m, (_, _, _, _, start, count, size) in enumerate(meshes(christmas[0])):
        if (out[m] != x[m]).any():
            b = out[m].astype({2: "<u2", 4: "<u4"}[size]).tobytes()
            raw[start:start + len(b)] = b
    return bytes(raw)


def _indices(primary, gpu):
    return {m: np.frombuffer(gpu, {2: "<u2", 4: "<u4"}[size], count // 3 * 3, start).reshape(-1, 3).astype(np.int64)
            for m, (*_, start, count, size) in enumerate(meshes(primary))}


def _full(t):
    return (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2])


# Where things stand ----------------------------------------------------------------------------------------------------
class Actors:
    """CActorDataResource: each actor's rotation, place and scale (48 bytes), found by its id."""

    def __init__(self, raw):
        self.raw = bytearray(raw)
        q = lambda o: struct.unpack_from("<Q", raw, o)[0]  # noqa: E731
        k, groups, n = q(0x28), q(0x38 + 0x30), q(0x78 + 0x30)
        o = 0x308 + 16 * k + 8
        members = sum(q(o + 64 * i + 0x30) for i in range(groups))
        o = -(-(o + 64 * groups + 2 * members) // 8) * 8
        self.ids = struct.unpack_from(f"<{n}Q", raw, o)
        sizes = [q(0xB8 + 56 * i + 8) for i in range(6)]
        if len(set(self.ids)) != n or sizes[:3] != [8 * n, 8 * n, 48 * n] or q(0x78 + 0x10) != 8 * n:
            raise FixError("the actor table is not the known one")
        self.at = {e: o + 8 * n + 16 * n + 48 * i for i, e in enumerate(self.ids)}

    def get(self, e):
        """(x, y, z, w, x, y, z, scale x, y, z)"""
        return struct.unpack_from("<10f", self.raw, self.at[e])

    def put(self, e, v):
        struct.pack_into("<10f", self.raw, self.at[e], *v)


def transform_rows(raw):
    """{actor: where its row's rotation starts} of CTransformCR"""
    _, size, _, _, _, _, count, used = struct.unpack_from("<QQQIIQQQ", raw, 0)
    if count == 0 or size % count or count != used or 56 + size != len(raw):
        raise FixError("the transform table is not the known one")
    step = size // count
    return {struct.unpack_from("<Q", raw, 56 + step * i + 8)[0]: 56 + step * i + 32 for i in range(count)}


def turned(q, v):
    x, y, z, w = q
    a = (y * v[2] - z * v[1] + w * v[0], z * v[0] - x * v[2] + w * v[1], x * v[1] - y * v[0] + w * v[2])
    b = (y * a[2] - z * a[1], z * a[0] - x * a[2], x * a[1] - y * a[0])
    return tuple(v[i] + 2 * b[i] for i in range(3))


def places(stock, actors, transforms):
    """(CActorDataResource, CTransformCR) with the boards swapped."""
    was, now, table, rows = Actors(stock), Actors(actors), bytearray(transforms), transform_rows(transforms)
    new = {}
    for e in SPOTS:
        v = list(was.get(e))
        size, right, up, out = FIT.get(e, (None, 0.0, 0.0, 0.0))
        d = turned(v[:4], (right, up, 0.0))
        v[4:7] = [v[4 + i] + d[i] + out * WALL[i] for i in range(3)]
        new[e] = v[:7] + ([size] * 3 if size else v[7:])
    for e in CHRISTMAS_BOARDS + TWICE:
        new[e] = [*now.get(e)[:7], HIDDEN, HIDDEN, HIDDEN]
    for e, v in new.items():
        if struct.unpack_from("<10f", table, rows[e]) != now.get(e):
            raise FixError(f"{e:016x} stands in two places")
        now.put(e, v)
        struct.pack_into("<10f", table, rows[e], *v)
    return bytes(now.raw), bytes(table)


def placed_models(raw):
    """{placed piece: its model} of CStaticInstanceModelCR"""
    q = lambda o: struct.unpack_from("<Q", raw, o)[0]  # noqa: E731
    n, at = q(0x28), 0x2A8
    if q(0x30) != n or q(0x08) != 24 * n:
        raise FixError("the table of placed pieces is not the known one")
    names = at + 24 * n + q(0x40)
    models = struct.unpack_from(f"<{q(0xA8)}Q", raw, names)
    which = struct.unpack_from(f"<{n}H", raw, names + 8 * len(models))
    return {q(at + 24 * i + 8): models[w] for i, w in enumerate(which)}


# Models of placed pieces -----------------------------------------------------------------------------------------------
def _tables(raw):
    """[(offset, count)] of the mesh, section, vertex and index tables of a CGInstancedModelResource"""
    o, out = 0x378, {}
    for i in range(10):
        size, count = struct.unpack_from("<Q", raw, 56 * i + 8)[0], struct.unpack_from("<Q", raw, 56 * i + 40)[0]
        out[i] = o, count, size
        o += size
    return out


def model_meshes(raw):
    """As meshes(), of a model"""
    t = _tables(raw)
    (vb, n, size), (ib, k, _) = t[2], t[5]
    if n != k or size != 336 * n:
        raise FixError("a model's vertex buffers are not the known ones")
    return [(*_positions(raw, vb + 336 * i, struct.unpack_from("<Q", raw, vb + 336 * i + 288)[0]),
             *struct.unpack_from("<3I", raw, ib + 16 * i)) for i in range(n)]


# Levels of detail ------------------------------------------------------------------------------------------------------
def detail(raw):
    """(where the table is, [(first mesh, meshes, from, to)]) of a CGInstancedModelResource. The table is the last thing
    before 8 bytes of zero; past the last `to` nothing is drawn."""
    size, count = struct.unpack_from("<Q", raw, 0x2B8)[0], struct.unpack_from("<Q", raw, 0x2D8)[0]
    at = len(raw) - 8 - size
    if size != 24 * count or count == 0 or raw[-8:] != bytes(8):
        raise FixError("a model's table of detail is not the known one")
    rows = [struct.unpack_from("<IIffff", raw, at + 24 * i) for i in range(count)]
    if any(r[2] != r[3] or r[4] != r[5] for r in rows) or any(a[4] != b[2] for a, b in zip(rows, rows[1:])):
        raise FixError("a model's table of detail is not the known one")
    return at, [(r[0], r[1], r[2], r[4]) for r in rows]


def seen_until(size, scale):
    """What a model's table has to say for a piece of this size (its longest side as placed, m) placed at this scale."""
    return max(FAR_SMALL, min(FAR, size / (2 * math.tan(SMALLEST / 2))) / scale)


def drawn_further(raw, need):
    """The model's bytes with a table that goes on to `need`; None: it does already."""
    at, rows = detail(raw)
    if rows[-1][3] >= need:
        return None
    out = bytearray(raw)
    struct.pack_into("<2f", out, at + 24 * (len(rows) - 1) + 16, *[float(math.ceil(need))] * 2)
    return bytes(out)


# Pictures --------------------------------------------------------------------------------------------------------------
def plain(record):
    """(record, picture) of a texture of the same kind: 8 x 8, one layer, all one grey"""
    if len(record) != 248 or struct.unpack_from("<I", record, 192)[0] != 1 or struct.unpack_from("<I", record, 216)[0] != 88:
        raise FixError("a texture record this script does not know")
    out, block = bytearray(record), struct.pack("<8B4H", 0xFC, 0xFD, *[0xFF] * 6, 0x2020, 0x2020, 0x2020, 0xFFFF)
    struct.pack_into("<4I", out, 196, 8, 8, 4, 1)  # width, height, mips, layers
    struct.pack_into("<4I", out, 232, 8, 8, 4, 4 * len(block))  # width, height, mips, bytes
    return bytes(out), 4 * block


# All of it -------------------------------------------------------------------------------------------------------------
class Lobby:
    """The Christmas lobby's pieces. read((type, name)) -> bytes"""

    def __init__(self, read):
        self.read, self._models = read, {}
        self.placed = placed_models(read(PLACED))
        self.actors = Actors(read(ACTORS))

    def model(self, m):
        """([the triangles of each mesh], the detail rows)"""
        if m not in self._models:
            raw, gpu = self.read((MODEL, m)), self.read((MODEL_GPU, m))
            self._models[m] = [triangles(gpu, q) for q in model_meshes(raw)], detail(raw)[1]
        return self._models[m]

    def piece(self, e):
        """The triangles of a placed piece where it stands, its nearest detail"""
        parts, rows = self.model(self.placed[e])
        t = np.concatenate(parts[rows[0][0]:rows[0][0] + rows[0][1]])
        v = self.actors.get(e)
        return (np.array(turned_all(v[:4], t.reshape(-1, 3) * v[7:10])) + v[4:7]).reshape(-1, 3, 3)

    def needs(self):
        """{model: how far its table has to go for the piece of it that needs most}"""
        out = collections.defaultdict(float)
        for e, m in self.placed.items():
            scale = max(self.actors.get(e)[7:10])
            if scale > 2 * HIDDEN:
                t = self.piece(e).reshape(-1, 3)
                out[m] = max(out[m], seen_until(float((t.max(0) - t.min(0)).max()), scale))
        return out


def turned_all(q, p):
    a = np.cross(q[:3], p) + q[3] * p
    return p + 2 * np.cross(q[:3], a)


def fixed(stock, combat, christmas):
    """({row: new bytes}, the lobby's triangles for use with combat). Arguments: read((type, name)) -> bytes of the stock
    game, of combat over it, and of the Christmas add-on over both."""
    out = dict(zip((ACTORS, TRANSFORMS), places(stock(ACTORS), christmas(ACTORS), christmas(TRANSFORMS))))
    out[ACTORS], out[TRANSFORMS] = xmas_storm.moved(out[ACTORS], out[TRANSFORMS])
    out[STORM] = xmas_storm.effect(christmas(STORM), "quest")
    lists = [(r(MESH), r(MESH_GPU)) for r in (stock, combat, christmas)]
    out[MESH_GPU] = hub_mesh(*lists, closed=True)
    lobby = Lobby(lambda k: out.get(k) or christmas(k))
    for m, need in sorted(lobby.needs().items()):
        if new := drawn_further(christmas((MODEL, m)), need):
            out[(MODEL, m)] = new
    for x in PLACEHOLDERS:
        out[(TEXTURE, x)], out[(TEXTURE_GPU, x)] = plain(christmas((TEXTURE, x)))
    return out, hub_mesh(*lists, closed=False)
