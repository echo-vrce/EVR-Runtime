"""Makes the Quest's own light versions of the PC's added models (Delta-13 and Jack, their boosters) and their pictures.

    python -I build_chassis.py --pc <PC cosmetics.zip, unpacked> --base <work>/base/_data/5932408047/rad15/android
                               --astcenc astcenc.exe --decimate decimate.exe --tmp <folder> --out <folder>

<out>/rad15/android then holds one package set, for make_cdn_pack.py --data. Everything here is made from the game's files:
never commit or upload the output from here. decimate.exe is decimate.cpp, built with -O2.

What the Quest's shaders read (stock ones, taken apart) decides what is made:
  body    colour map x light, plus the red of the emissive map in the player's glow colour. No normal, metal or roughness map:
          the PC's shadows in the creases (its height/AO map) and a little of its normal map go into the colour map.
          Vertex colour: red = hit effects show here (the head), blue = 255 left hand, 127 right hand; green 0 keeps the glow
          in the player's colour. Other texture places: the front view of the body, for moving glow patterns, and the player's decal.
  visor   the game's own glass material. Second texture place = where an emote is drawn.
So a body is one draw with one colour map, as the game's own are: the PC's 13 materials of Jack become one picture.

A PC body is hundreds of loose plates, cables and bolts. They stay as they are, with the PC's own cuts in the picture: those lie in
creases. Any other cut across a smooth plate shows in the headset as a thin dark line. Triangles nobody can see from outside go;
decimate.cpp lightens the rest.
"""
import argparse
import collections
import hashlib
import json
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
import numpy as np  # noqa: E402
import texture2ddecoder as t2d  # noqa: E402
import zstandard  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402
from radstore import FRAME_TARGET, Res, Store, build_manifest, pack_manifest, symbol  # noqa: E402

SET = "evr_newcosmetics_chassis"  # the package set's name, the same as on PC (cosmetics_items.h)
SET_ID = f"{symbol(SET):016x}"
KINDS = ("CArchiveResource", "CSkeletonResource", "CGMeshListResource", "CGMeshListResource#GPU", "CGMaterialResource",
         "CGTextureResource", "CGTextureResource#GPU", "CGSceneResource")


def kind(name, platform):
    base, _, gpu = name.partition("#")
    return symbol(base + platform + gpu)


A = {k: kind(k, "Android") for k in KINDS}
W = {k: kind(k, "Win10") for k in KINDS}

# Material slots, by symbol
BASE, EMISSIVE = 0x01BC8BF07FBFC184, 0xF55DB9261547732A
NORMAL, HEIGHT_AO = 0x760BA3C3F12EED10, 0x1EA5D65D02ED2414
MASKS = (0x94FFD3D8117518B9, 0x7ABBB0B3B865219B)
BODY_GLOW = 0x75E42B6E5E5A14B5   # "emissive.intensity"
BLACK = 0x4AE6B4E577D09DE7  # the game's own 8x8 picture

# The game's own light models these are built on
S10_VISOR = 0x964FD9DEEC588BD2                  # Delta-13's glass is Series-10's
S11 = dict(model=0xBD16FF8DB4CF18B8, body=0xDAC6537A23236325, glass=0xBD16FF9BADCB18BF, slots=(0, 2, 4, 6, 8), visor=(1, 3, 5, 7, 9))
FIRST = dict(model=0x86A566D23F13A808, body=0xDAC6537A23236325, hands=0x3EC2BFB7BB2C82A4)  # slots: 0 arms, 1 neck, 2 torso
BOOSTER = dict(model=0x30F73AD7F7995077, body=0x30F73AD7F7995077, slots=(0, 1, 2, 3))

CHASSIS = {
    "delta": dict(third=0x5CBFC8FB292585BF, first=0x55517547374D8DC4, glass=10,
                  visor_like=S10_VISOR, booster=0xAE32A9AE46AFD867, booster_tris=(800, 500, 260, 90)),
    "jack": dict(third=0x7029A59D8961CC8F, first=0x6204FCE0972B9054, glass=1,
                 visor_like=S11["model"], booster=0xACE3CD8F444FF05D, booster_tris=(1500, 800, 400, 130)),
}
# Triangles for each level of detail. The game's own have 4200 .. 240, but are one skin; these are hundreds of plates and cables,
# and cables and wrists tear first. The first level is what people see of themselves and of whoever stands next to them.
BODY_TRIS = (18000, 11000, 7500, 5500, 4000)
VISOR_TRIS = (170, 110, 70, 40, 20)             # the game's own: 132, 96, 61, 31, 13
ARM_TRIS, TORSO_TRIS = 17000, 5000              # only ever one of these on the screen: one's own
SHEET = 4096                                    # the game shows a body's picture from its second size on: 2048 of these
ARM_JOINTS = set(range(20, 24)) | {26, 27} | set(range(29, 43)) | set(range(45, 85)) | set(range(101, 105)) | set(range(119, 125))
HEAD_JOINT = 24
UNUSED_JOINTS = {0, 1, 2, 3, 4, 16, 25, 28, 50, 51, 52, 53, 54, 55, 56, 58, 69, 70, 71, 72, 73, 74}  # by all 66 of the Quest's bodies
HIPS = 5
HEAD_PRICE = 6.0                                # a head's shape counts this much more than the body's: people look at faces
EYE_PRICE = 8.0                                 # rings of 20 corners around a light: a few less and they cover it
HAND_PRICE = 4.0                                # thin plates and cables: they tear long before a body's big faces do
LOWER_ARMS = {26, 27, 32, 33, 34, 38} | set(range(29, 43)) | set(range(49, 85))
HANDS = {0: 255, 1: 127}                        # vertex blue: left (x > 0), right
NO_DECAL = -2.5                                 # a texture place that shows nothing of the player's decal
LIVE_SIZE = 1024                                # a player's own suit picture on a Quest, without smaller sizes (libr15.so, "Customization Target")
LIVE_RIM = 1.5 / LIVE_SIZE                      # so far it is painted past every piece's edge; Atlas leaves this much room
ICONS = (0x57C8BCCE0355AE83, 0xD61EB3DF90C1F617, 0xC4EF139859107C83, 0xD68D9470C69BB3C5)
ICON_SIZE = 256


def front_view(p):
    """The body seen from the front, 0..1: the game's own places for its moving glow patterns"""
    return np.c_[0.536 * p[:, 0] + 0.5, 0.997 - 0.536 * p[:, 1]]


def check(ok, what):
    if not ok:
        raise SystemExit("stopped: " + what)


# ---- mesh lists -------------------------------------------------------------------------------------------------------------

SIZES = (0x98, 0x70, 0x150, 0x150, 0x10, 0x10, 0x04, 0x04, 0x10, 0x18)


def arrays(b):
    out, at = [], 0
    for size in SIZES:
        n, = struct.unpack_from("<I", b, at)
        out.append((at + 4, n))
        at += 4 + n * size
    check(at + 16 == len(b), "a mesh list of another shape")
    return out, at


def declaration(b, at):
    out = []
    for k in range(36):
        e = b[at + 8 * k:at + 8 * k + 8]
        if e[0] == 0xFF or e[1] == 0xFF:
            break
        out.append(tuple(e[:7]))  # meaning, offset, type, parts, number, size, stream
    return out


def strides(decl):
    return [max((e[1] + e[5] for e in decl if e[6] == s), default=0) for s in (0, 1)]


class MeshList:
    """slots: [{draws: [112-byte records], streams: [n x stride bytes], tris, decl}]"""

    def __init__(self, prim, gpu):
        self.prim = prim
        self.a, self.end = arrays(prim)
        self.slots = []
        for i in range(self.a[2][1]):
            rp, vb, ib = self.a[0][0] + 0x98 * i, self.a[2][0] + 0x150 * i, self.a[5][0] + 16 * i
            first, count = struct.unpack_from("<2I", prim, rp + 52)
            decl = declaration(prim, vb)
            n, = struct.unpack_from("<I", prim, vb + 0x13C)
            at, size0 = struct.unpack_from("<I", prim, vb + 0x128)[0], struct.unpack_from("<I", prim, vb + 0x130)[0]
            st = strides(decl)
            streams = [np.frombuffer(gpu, np.uint8, n * s, at + o).reshape(n, s) for s, o in zip(st, (0, size0))]
            ioff, icount, isize = struct.unpack_from("<3I", prim, ib)
            self.slots.append(dict(draws=[prim[self.a[1][0] + 112 * d:self.a[1][0] + 112 * d + 112] for d in range(first, first + count)],
                                   streams=streams, decl=decl,
                                   tris=np.frombuffer(gpu, {2: "<u2", 4: "<u4"}[isize], icount, ioff).reshape(-1, 3).astype(np.uint32)))

    def get(self, i, meaning, number=0):
        s = self.slots[i]
        e = next(e for e in s["decl"] if e[0] == meaning and e[4] == number)
        raw = np.ascontiguousarray(s["streams"][e[6]][:, e[1]:e[1] + e[5]])
        return raw.view({8: "<f4", 5: "<i2", 3: "<u2", 1: "u1", 0: "u1"}[e[2]]).reshape(len(raw), -1)

    def write(self):
        """(primary, GPU data) with each slot's streams, triangles and draws as they are now"""
        prim, gpu, draws = bytearray(self.prim[:self.a[1][0] - 4]), bytearray(), []
        tail = bytearray(self.prim[self.a[1][0] + 112 * self.a[1][1]:])
        shift = self.a[1][0] + 112 * self.a[1][1]
        for i, s in enumerate(self.slots):
            n, tris = len(s["streams"][0]), np.asarray(s["tris"])
            check(n <= 0xFFFF and len(tris) and tris.max() < n, f"slot {i}: {n} vertices, {len(tris)} triangles")
            gpu += bytes(-len(gpu) % 16)
            at = len(gpu)
            gpu += s["streams"][0].tobytes() + s["streams"][1].tobytes()
            ioff = len(gpu)
            gpu += tris.astype("<u2").tobytes()
            p = self.position(s)[np.unique(tris)]
            lo, hi = p.min(0), p.max(0)
            mid = (lo + hi) / 2
            rp = self.a[0][0] + 0x98 * i
            struct.pack_into("<6f", prim, rp + 60, *lo, *hi)
            struct.pack_into("<4f", prim, rp + 84, *mid, float(np.sqrt(((p - mid) ** 2).sum(1).max())))
            struct.pack_into("<2I", prim, rp + 52, len(draws), len(s["draws"]))
            draws += s["draws"]
            vb, ib = self.a[2][0] + 0x150 * i - shift, self.a[5][0] + 16 * i - shift
            struct.pack_into("<I", tail, vb + 0x128, at)
            struct.pack_into("<I", tail, vb + 0x130, len(s["streams"][0]) * s["streams"][0].shape[1])
            for o in (0x13C, 0x140, 0x14C):
                struct.pack_into("<I", tail, vb + o, n)
            struct.pack_into("<4I", tail, ib, ioff, tris.size, 2, 0)
        gpu += bytes(-len(gpu) % 16)
        struct.pack_into("<Q", tail, len(tail) - 8, len(gpu))
        return bytes(prim) + struct.pack("<I", len(draws)) + b"".join(draws) + bytes(tail), bytes(gpu)

    @staticmethod
    def position(s):
        e = next(e for e in s["decl"] if e[0] == 0)
        return np.ascontiguousarray(s["streams"][e[6]][:, e[1]:e[1] + 12]).view("<f4").reshape(-1, 3)


def pack(decl, g):
    """Streams for vertices g: pos, nrm, tan, uv0 .. uv3, colour, joints, weights"""
    n = len(g["pos"])
    out = [np.zeros((n, s), np.uint8) for s in strides(decl)]
    snorm = lambda a: np.clip(np.round(a * 32767), -32767, 32767).astype("<i2")  # noqa: E731
    for what, at, typ, _, number, size, stream in decl:
        if what in (0, 11) and typ == 8:
            d = g["pos"].astype("<f4")
        elif what == 2 and typ == 5:
            d = snorm(np.c_[g["nrm"], np.zeros(n)])
        elif what == 3 and typ == 5:
            d = snorm(np.c_[g["tan"][:, :3], np.where(g["tan"][:, 3] < 0, -1.0, 1.0)])
        elif what == 4 and typ == 8:
            d = g[f"uv{number}"].astype("<f4")
        elif what == 4 and typ == 3:
            d = np.round(g["uv4"] % 1 * 65535).astype("<u2") if "uv4" in g else np.zeros((n, 2), "<u2")
        elif what == 1 and typ == 1:
            d = g["colour"] if number == 0 else g.get("colour1", np.tile(np.array([0, 0, 0, 255], np.uint8), (n, 1)))
        elif what == 5 and typ == 0:
            d = g["joints"]
        elif what == 6 and typ == 1:
            d = g["weights"]
        else:
            raise SystemExit(f"stopped: vertex element {what}/{typ}/{number} is new to this script")
        d = np.ascontiguousarray(d).view(np.uint8).reshape(n, -1)
        check(d.shape[1] == size, "a vertex element of another size")
        out[stream][:, at:at + size] = d
    return out


def widened(pos, uv, tris, by):
    """The texture places with every piece's outline moved outwards by `by`"""
    spot = np.unique(np.c_[np.round(pos * 1e5), np.round(uv * 1e6)], axis=0, return_inverse=True)[1].reshape(-1)
    t, at = spot[tris], np.zeros((spot.max() + 1, 2))
    at[spot] = uv
    edge = np.concatenate([t[:, [0, 1]], t[:, [1, 2]], t[:, [2, 0]]])
    third = np.concatenate([t[:, 2], t[:, 0], t[:, 1]])
    _, back, times = np.unique(np.sort(edge, 1), axis=0, return_inverse=True, return_counts=True)
    rim = (times[back.reshape(-1)] == 1) & (edge[:, 0] != edge[:, 1])
    a, b, c = at[edge[rim, 0]], at[edge[rim, 1]], at[third[rim]]
    out = np.c_[(b - a)[:, 1], (a - b)[:, 0]]
    out *= np.where(((c - a) * out).sum(1, keepdims=True) > 0, -1, 1)
    out /= np.linalg.norm(out, axis=1, keepdims=True) + 1e-20
    total, n = np.zeros_like(at), np.zeros(len(at))
    for k in (0, 1):
        np.add.at(total, edge[rim, k], out)
        np.add.at(n, edge[rim, k], 1)
    mean = total / np.maximum(n, 1)[:, None]
    size = np.linalg.norm(mean, axis=1, keepdims=True)
    return uv + (mean / np.maximum(size, 1e-9) * by * np.minimum(1 / np.maximum(size, 1e-9), 2) * (size > 1e-6))[spot]


def carried(p, pos, tris, value):
    """What a surface (pos, tris) holds at its points nearest to p"""
    a, b, c = (pos[tris[:, k]].astype(np.float64) for k in range(3))
    out = np.zeros((len(p), value.shape[1]))
    for i, q in enumerate(np.asarray(p, np.float64)):
        best = np.inf
        for x, y, u, v in ((a, b, 0, 1), (b, c, 1, 2), (c, a, 2, 0)):  # the edges
            d = y - x
            f = np.clip(((q - x) * d).sum(1) / np.maximum((d * d).sum(1), 1e-20), 0, 1)
            far = ((x + d * f[:, None] - q) ** 2).sum(1)
            j = far.argmin()
            if far[j] < best:
                best, out[i] = far[j], value[tris[j, u]] * (1 - f[j]) + value[tris[j, v]] * f[j]
        e, g, h = b - a, c - a, q - a  # and the insides
        ee, eg, gg, he, hg = (e * e).sum(1), (e * g).sum(1), (g * g).sum(1), (h * e).sum(1), (h * g).sum(1)
        det = np.maximum(ee * gg - eg * eg, 1e-20)
        s, t = (gg * he - eg * hg) / det, (ee * hg - eg * he) / det
        far = np.where((s >= 0) & (t >= 0) & (s + t <= 1), ((e * s[:, None] + g * t[:, None] - h) ** 2).sum(1), np.inf)
        j = far.argmin()
        if far[j] < best:
            out[i] = value[tris[j, 0]] * (1 - s[j] - t[j]) + value[tris[j, 1]] * s[j] + value[tris[j, 2]] * t[j]
    return out


def cache_order(tris, size=24):
    """The same triangles in an order that reuses freshly shaded vertices (Tipsify)"""
    tris = np.asarray(tris)
    ids, t = np.unique(tris, return_inverse=True)
    t = t.reshape(-1, 3).tolist()
    around = [[] for _ in ids]
    for i, f in enumerate(t):
        for k in f:
            around[k].append(i)
    left, stamp, done = [len(a) for a in around], [0] * len(ids), [False] * len(t)
    time, cursor, fan, out, dead = size + 1, 0, 0, [], []
    while fan >= 0:
        near = []
        for i in around[fan]:
            if done[i]:
                continue
            done[i] = True
            out.append(i)
            for k in t[i]:
                dead.append(k)
                near.append(k)
                left[k] -= 1
                if time - stamp[k] > size:
                    stamp[k] = time
                    time += 1
        best, fan = -1, -1
        for k in near:
            if left[k] > 0:
                p = time - stamp[k] if time - stamp[k] + 2 * left[k] <= size else 0
                if p > best:
                    best, fan = p, k
        while fan < 0 and dead:
            k = dead.pop()
            if left[k] > 0:
                fan = k
        while fan < 0 and cursor < len(ids):
            if left[cursor] > 0:
                fan = cursor
            else:
                cursor += 1
    check(len(out) == len(t), "a triangle got lost in the new order")
    return tris[out]


# ---- archives, scenes, materials --------------------------------------------------------------------------------------------

def archive_read(b):
    children, = struct.unpack_from("<I", b, 0)
    n, = struct.unpack_from("<I", b, 4)
    pairs = [struct.unpack_from("<QQ", b, 8 + 16 * i) for i in range(n)]
    check(children == 0 and all(t for t, _ in pairs), "an archive with children")
    return pairs, b[8 + 16 * n:]


def archive_write(pairs, rest):
    return struct.pack("<II", 0, len(pairs)) + b"".join(struct.pack("<QQ", *p) for p in pairs) + rest


def material_slots(b):
    """{slot: offset of its texture} (the slot and texture pairs end the record)"""
    out, at = {}, len(b) - 16
    while at > 0:
        slot, tex = struct.unpack_from("<QQ", b, at)
        if slot in out or slot >> 40 == 0 or tex >> 40 == 0:
            break
        out[slot] = at + 8
        at -= 16
    return out


def material_with(b, textures):
    b, slots = bytearray(b), material_slots(b)
    for slot, tex in textures.items():
        check(slot in slots, f"the material has no slot {slot:016x}")
        struct.pack_into("<Q", b, slots[slot], tex)
    return bytes(b)


def material_switches(b, values):
    """The record with whole-number settings changed: {"customization.applydecal": 0}"""
    b = bytearray(b)
    block, = struct.unpack_from("<Q", b, 0x30)
    n, = struct.unpack_from("<Q", b, 0x90)
    table = 0x1A8 + (block + 7) // 8 * 8
    fields = {k: (at, size) for k, at, size, _ in (struct.unpack_from("<QIHH", b, table + 16 * i) for i in range(n))}
    check(all(at + size <= block and size % 4 == 0 for at, size in fields.values()), "a material with another table of settings")
    for name, v in values.items():
        check(fields.get(symbol(name), (0, 0))[1] == 4, f"the material has no setting {name}")
        struct.pack_into("<I", b, 0x1A8 + fields[symbol(name)][0], v)
    return bytes(b)


def scene_entries(b, own):
    """(offset, [(shader set, material, shader, material index)])"""
    for at in range(0, len(b) - 28):
        n, = struct.unpack_from("<I", b, at)
        if 0 < n < 64 and at + 4 + 24 * n <= len(b):
            e = [struct.unpack_from("<QQII", b, at + 4 + 24 * i) for i in range(n)]
            if all(x[1] in own and x[3] < 64 for x in e):
                return at, e
    raise SystemExit("stopped: a scene without a shader table")


# ---- pictures ---------------------------------------------------------------------------------------------------------------

DECODE = {71: (8, t2d.decode_bc1), 72: (8, t2d.decode_bc1), 83: (16, t2d.decode_bc5), 98: (16, t2d.decode_bc7), 99: (16, t2d.decode_bc7)}


def linear(a):
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def srgb(a):
    a = np.clip(a, 0, 1)
    return np.where(a <= 0.0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - 0.055)


class Pictures:
    """The PC pack's pictures, decoded once per size"""

    def __init__(self, pc):
        self.pc, self.kept = pc, {}

    def has(self, name):
        return (W["CGTextureResource#GPU"], name) in self.pc.rows

    def size(self, name):
        h, w = struct.unpack_from("<2I", self.pc.read((W["CGTextureResource#GPU"], name)), 12)
        return w, h

    def get(self, name, largest):
        """RGBA floats, the first mip no larger than `largest`"""
        key = (name, largest)
        if key not in self.kept:
            b = self.pc.read((W["CGTextureResource#GPU"], name))
            h, w = struct.unpack_from("<2I", b, 12)
            mips = struct.unpack_from("<I", b, 28)[0]
            block, decode = DECODE[struct.unpack_from("<I", b, 128)[0]]
            at = 148
            while max(w, h) > largest and mips > 1:
                at += -(-w // 4) * -(-h // 4) * block
                w, h, mips = max(1, w // 2), max(1, h // 2), mips - 1
            im = Image.frombytes("RGBA", (w, h), decode(b[at:], w, h), "raw", "BGRA")
            self.kept[key] = np.asarray(im, np.float32) / 255
        return self.kept[key]


def sample(a, u, v):
    """Picture a at texture places u, v: repeating, smoothed between pixels"""
    h, w = a.shape[:2]
    x, y = u * w - 0.5, v * h - 0.5
    x0, y0 = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
    fx, fy = (x - x0)[..., None], (y - y0)[..., None]
    at = lambda i, j: a[(y0 + j) % h, (x0 + i) % w]  # noqa: E731
    return (at(0, 0) * (1 - fx) + at(1, 0) * fx) * (1 - fy) + (at(0, 1) * (1 - fx) + at(1, 1) * fx) * fy


class Cooker:
    def __init__(self, exe, tmp):
        self.exe, self.tmp, self.pool, self.n = exe, tmp, ThreadPoolExecutor(3), 0

    def encode(self, image, block):
        self.n += 1
        src, dst = self.tmp / f"{self.n}.tga", self.tmp / f"{self.n}.astc"

        def run():
            image.save(src)
            subprocess.run([str(self.exe), "-cs", str(src), str(dst), f"{block}x{block}", "-thorough", "-silent", "-j", "2"], check=True)
            return dst.read_bytes()[16:]
        return self.pool.submit(run)

    def texture(self, image, block=8):
        """(record, data) of a whole picture with all mips, made smaller in linear light"""
        w, h = image.size
        mips = max(w, h).bit_length()
        a = np.asarray(image, np.float32) / 255
        lin = np.dstack([linear(a[..., :3]), a[..., 3]])
        parts = [self.encode(image, block)]
        for _ in range(1, mips):
            hh, ww = max(1, lin.shape[0] // 2), max(1, lin.shape[1] // 2)
            lin = lin.reshape(hh, lin.shape[0] // hh, ww, lin.shape[1] // ww, 4).mean((1, 3))
            parts.append(self.encode(Image.fromarray((np.dstack([srgb(lin[..., :3]), lin[..., 3]]) * 255 + 0.5).astype(np.uint8)), block))
        data = b"".join(p.result() for p in parts)
        check(len(data) == sum(-(-max(1, w >> m) // block) * -(-max(1, h >> m) // block) * 16 for m in range(mips)), "a cooked picture's size")
        back = Image.frombytes("RGBA", (w, h), t2d.decode_astc(data[:-(-w // block) * -(-h // block) * 16], w, h, block, block), "raw", "BGRA")
        err = float(np.sqrt(np.mean((np.asarray(back, np.float32)[..., :3] - np.asarray(image, np.float32)[..., :3]) ** 2)))
        record = b"\xff" * 192 + struct.pack("<14I", 1, w, h, mips, 1, 0, {8: 88, 4: 74}[block], 1, 0, 0, w, h, mips, len(data))
        return record, data, err


# ---- geometry ---------------------------------------------------------------------------------------------------------------

def nearest(points, of):
    import open3d as o3d
    s = o3d.core.nns.NearestNeighborSearch(o3d.core.Tensor(np.ascontiguousarray(of, np.float32)))
    s.knn_index()
    return s.knn_search(o3d.core.Tensor(np.ascontiguousarray(points, np.float32)), 1)[0].numpy()[:, 0]


def cut(g, keep):
    """Geometry g with only the triangles `keep`, and only the vertices they use"""
    used, t = np.unique(g["tris"][keep], return_inverse=True)
    return {k: (t.reshape(-1, 3).astype(np.uint32) if k == "tris" else v[used]) for k, v in g.items()}


def join(*parts):
    at, out = 0, {k: [] for k in parts[0]}
    for g in parts:
        for k, v in g.items():
            out[k].append(v + at if k == "tris" else v)
        at += len(g["pos"])
    return {k: np.concatenate(v) for k, v in out.items()}


def areas(p, t):
    if p.shape[1] == 2:
        a, b = p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]
        return abs(a[:, 0] * b[:, 1] - a[:, 1] * b[:, 0]) / 2
    return np.linalg.norm(np.cross(p[t[:, 1]] - p[t[:, 0]], p[t[:, 2]] - p[t[:, 0]]), axis=1) / 2


def seen(g, rays=128, spots=5):
    """(triangles that have a free view out from one of `spots` places or touch one that has, how open each vertex lies 0..1)"""
    import open3d as o3d
    scene = o3d.t.geometry.RaycastingScene()
    scene.add_triangles(o3d.core.Tensor(g["pos"].astype(np.float32)), o3d.core.Tensor(g["tris"].astype(np.uint32)))
    rng = np.random.default_rng(1)
    d = rng.normal(size=(rays, 3))
    d /= np.linalg.norm(d, axis=1, keepdims=True)
    p = g["pos"][g["tris"]].astype(np.float64)
    n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-20
    free = np.zeros(len(p))
    for _ in range(spots):
        c = (p * rng.dirichlet([1, 1, 1], len(p))[..., None]).sum(1) + n * 2e-4
        for r in d:
            side = np.where((n @ r)[:, None] > 0, r, -r)
            free += np.isinf(scene.cast_rays(o3d.core.Tensor(np.c_[c, side].astype(np.float32)))["t_hit"].numpy())
    _, place = np.unique(g["pos"], axis=0, return_inverse=True)
    place = place.reshape(-1)
    free /= rays * spots
    open_place = np.zeros(place.max() + 1)
    np.maximum.at(open_place, place[g["tris"]], free[:, None])
    return (free > 0) | (open_place[place[g["tris"]]] > 0).any(1), np.minimum(1, open_place[place] / 0.12)


class Model:
    """One of the PC pack's models: its slots' geometry with a material per triangle"""

    def __init__(self, pc, name, joint_map):
        self.mesh = MeshList(pc.read((W["CGMeshListResource"], name)), pc.read((W["CGMeshListResource#GPU"], name)))
        own = {r for t, r in archive_read(pc.read((W["CArchiveResource"], name)))[0] if t == W["CGMaterialResource"]} | {name}
        self.entries = scene_entries(pc.read((W["CGSceneResource"], name)), own)[1]
        self.pc, self.joint_map = pc, joint_map

    def slot(self, i):
        """[(material, geometry)] of the slot's draws with a material the pack brings; and the first draw, whatever it is"""
        m, s, out = self.mesh, self.mesh.slots[i], []
        g = dict(pos=m.get(i, 0).astype(np.float32), nrm=m.get(i, 2)[:, :3] / 32767.0, tan=m.get(i, 3) / 32767.0,
                 uv=m.get(i, 4).astype(np.float64), joints=self.joint_map[m.get(i, 5)] if self.has(i, 5) else np.zeros((len(m.get(i, 0)), 4), np.uint8),
                 weights=m.get(i, 6).copy() if self.has(i, 6) else np.tile(np.array([255, 0, 0, 0], np.uint8), (len(m.get(i, 0)), 1)))
        for d in s["draws"]:
            f = struct.unpack("<28I", d)
            mat = self.entries[f[11]][1]
            if (W["CGMaterialResource"], mat) in self.pc.rows and f[20]:
                out.append((mat, dict(g, tris=s["tris"][f[19] // 3:(f[19] + f[20]) // 3])))
        return out

    def has(self, i, what):
        return any(e[0] == what for e in self.mesh.slots[i]["decl"])


def shaded(pos, nrm, tris, keep=0.9):
    """The shading normals for fewer triangles: a normal the lighter surface no longer fits becomes that surface's own"""
    nrm = np.asarray(nrm, np.float64) / (np.linalg.norm(nrm, axis=1, keepdims=True) + 1e-20)
    p = pos[tris].astype(np.float64)
    face = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])  # as long as twice the area
    key = np.unique(np.c_[np.unique(pos, axis=0, return_inverse=True)[1].reshape(-1), np.round(nrm * 8)], axis=0, return_inverse=True)[1].reshape(-1)
    total = np.zeros((key.max() + 1, 3))  # one normal for all vertices that were one smooth vertex
    for k in range(3):
        np.add.at(total, key[tris[:, k]], face)
    n = total[key]
    size = np.linalg.norm(n, axis=1, keepdims=True)
    n = np.where(size > 1e-14, n / np.maximum(size, 1e-14), nrm)
    fit = np.clip(((n * nrm).sum(1, keepdims=True) - keep + 0.1) / 0.1, 0, 1)  # 1: the old one still fits
    n = nrm * fit + n * (1 - fit)
    return n / (np.linalg.norm(n, axis=1, keepdims=True) + 1e-20)


def merged(parts, materials):
    """One geometry of a slot's parts, `mat` = the material's number in `materials` (added to it)"""
    out = []
    for mat, g in parts:
        if mat not in materials:
            materials.append(mat)
        g = cut(g, slice(None))
        g["mat"] = np.full(len(g["pos"]), materials.index(mat), np.uint32)
        out.append(g)
    return join(*out)


# ---- the atlas --------------------------------------------------------------------------------------------------------------

def charts(g):
    """A number per vertex: which connected piece of its material's picture it lies on"""
    key = np.c_[g["mat"].astype(np.int64), np.round(g["uv"] * 20000).astype(np.int64)]
    _, spot = np.unique(key, axis=0, return_inverse=True)
    spot = spot.reshape(-1)
    root = list(range(spot.max() + 1))

    def find(x):
        while root[x] != x:
            root[x] = root[root[x]]
            x = root[x]
        return x
    for a, b, c in spot[g["tris"]].tolist():
        a = find(a)
        root[find(b)] = a
        root[find(c)] = a
    r = np.array([find(x) for x in range(len(root))])
    return np.unique(r[spot], return_inverse=True)[1].reshape(-1)


GRID = 512


class Atlas:
    """Lays the pieces of many pictures that a model really shows into one picture. A piece is moved, turned and scaled evenly,
    so vertices only get new texture places. Pieces that show the same spot (left and right arm) share it."""

    def __init__(self, g, size, weight):
        # as wide a rim in a 4096 picture's second size as in a 2048 one
        self.size, self.margin, self.cell = size, max(3, 6 * size // 4096), max(8, size // 256)
        key = np.c_[g["mat"], np.round(g["uv"] * 20000).astype(np.int64)][g["tris"]].reshape(-1, 9)
        self.g = g
        self.single = np.zeros(len(g["tris"]), bool)  # each triangle of the picture once: the views share many
        self.single[np.unique(key, axis=0, return_index=True)[1]] = True
        chart = charts(g)
        n = chart.max() + 1
        t, tc = g["tris"], chart[g["tris"][:, 0]]
        # whole-number shifts bring every piece's middle into the picture's own square
        lo, hi = np.full((n, 2), 1e9), np.full((n, 2), -1e9)
        np.minimum.at(lo, chart, g["uv"])
        np.maximum.at(hi, chart, g["uv"])
        self.shift = np.floor((lo + hi) / 2)
        uv = g["uv"] - self.shift[chart]
        # pieces over one another in the picture belong together
        order = np.argsort(tc, kind="stable")
        by = np.split(order, np.flatnonzero(np.diff(tc[order])) + 1) if len(tc) else []
        root = list(range(n))

        def find(x):
            while root[x] != x:
                root[x] = root[root[x]]
                x = root[x]
            return x
        cells = {}
        for tris in by:
            c = tc[tris[0]]
            p = uv[t[tris]]
            a, b = np.floor(p.min((0, 1)) * GRID).astype(int), np.ceil(p.max((0, 1)) * GRID).astype(int) + 1
            im = Image.new("1", tuple(int(x) for x in b - a))
            dr = ImageDraw.Draw(im)
            for q in (p * GRID - a - 0.5):
                dr.polygon([tuple(x) for x in q], fill=1, outline=1)
            ys, xs = np.nonzero(np.asarray(im))
            m = int(g["mat"][t[tris[0], 0]])
            hit = collections.Counter()
            mine = [(m, x, y) for x, y in zip((xs + a[0]).tolist(), (ys + a[1]).tolist())]
            for k in mine:
                if k in cells:
                    hit[find(cells[k])] += 1
            for r, k in hit.items():
                if k > 0.15 * len(mine) or k > 40:
                    root[find(r)] = find(int(c))
            for k in mine:
                cells.setdefault(k, int(c))
        group = np.array([find(x) for x in range(n)])
        ids, group = np.unique(group, return_inverse=True)
        self.chart, self.group_of_chart = chart, group.reshape(-1)
        self.group = self.group_of_chart[chart]
        self.uv = uv
        # metres a picture's width covers, per piece; how much sharper than the rest a piece should be
        tg = self.group[t[:, 0]]
        world, flat = areas(g["pos"].astype(np.float64), t), areas(uv, t)
        k = len(ids)
        self.metres = np.sqrt(np.bincount(tg, world, k) / np.maximum(1e-9, np.bincount(tg, flat, k)))
        self.metres = np.clip(self.metres, 0.02, 20)
        self.weight = np.bincount(tg, world * weight[t].mean(1), k) / np.maximum(1e-12, np.bincount(tg, world, k))
        self.weight[np.bincount(tg, minlength=k) == 0] = 0
        self.all = [np.flatnonzero(tg == i) for i in range(k)]
        self.tris = [x[self.single[x]] for x in self.all]
        self.mat = np.array([g["mat"][t[x[0], 0]] if len(x) else 0 for x in self.tris])

    def mask(self, i, scale, turned):
        """(pixels piece i covers, its corner's place in the picture)"""
        p = self.uv[self.g["tris"][self.tris[i]]]
        lo = p.min((0, 1)) - (self.margin + 1) / scale
        size = np.ceil((p.max((0, 1)) - lo) * scale).astype(int) + self.margin + 1
        im = Image.new("L", tuple(int(x) for x in size))
        dr = ImageDraw.Draw(im)
        for q in (p - lo) * scale - 0.5:
            dr.polygon([tuple(x) for x in q], fill=255, outline=255)
        a = np.asarray(im) > 0
        for _ in range(self.margin):
            b = a.copy()
            b[1:] |= a[:-1]; b[:-1] |= a[1:]; b[:, 1:] |= a[:, :-1]; b[:, :-1] |= a[:, 1:]  # noqa: E702
            a = b
        return (a.T if turned else a), lo

    def try_pack(self, density, source, c):
        n = self.size // c
        taken = np.zeros((n, n), np.float32)
        scale = np.minimum(self.metres * density * self.weight, source)
        out = [None] * len(self.tris)
        todo = [i for i in range(len(self.tris)) if len(self.tris[i])]
        shapes = {}
        for i in todo:  # drawn at a quarter of a cell, as wide as mask() draws it and a little more
            f = 4 / c
            p = self.uv[self.g["tris"][self.tris[i]]]
            p = ((p - p.min((0, 1))) * scale[i] + self.margin + 1) * f
            w, h = (-(-(np.ceil(p.max((0, 1))).astype(int) + 2) // 4)).tolist()
            im = Image.new("L", (4 * w, 4 * h))
            dr = ImageDraw.Draw(im)
            for q in p - 0.5:
                dr.polygon([tuple(x) for x in q], fill=1, outline=1)
            b = np.asarray(im) > 0
            for _ in range(int(np.ceil(self.margin * f))):
                a = b.copy()
                a[1:] |= b[:-1]; a[:-1] |= b[1:]; a[:, 1:] |= b[:, :-1]; a[:, :-1] |= b[:, 1:]  # noqa: E702
                b = a
            shapes[i] = b.reshape(h, 4, w, 4).any((1, 3))
        for i in sorted(todo, key=lambda i: -max(shapes[i].shape) * 1000 - shapes[i].sum()):
            space = np.fft.rfft2(taken)
            best = None
            for turned in (False, True):
                s = shapes[i].T if turned else shapes[i]
                h, w = s.shape
                if h > n or w > n:
                    continue
                full = np.zeros((n, n), np.float32)
                full[:h, :w] = s
                over = np.fft.irfft2(space * np.conj(np.fft.rfft2(full)), (n, n))[:n - h + 1, :n - w + 1]
                ys, xs = np.nonzero(over < 0.5)
                if len(ys):
                    k = np.argmin(np.maximum(ys + h, xs + w) * 4096 + ys + xs)
                    v = max(ys[k] + h, xs[k] + w)
                    if best is None or v < best[0]:
                        best = (v, int(ys[k]), int(xs[k]), turned, s)
            if best is None:
                return None
            _, y, x, turned, s = best
            taken[y:y + s.shape[0], x:x + s.shape[1]] += s
            out[i] = (x * c, y * c, turned)
        return scale, out, float(taken.mean())

    def pack(self, source):
        """The sharpest even density (pixels a metre) at which every piece finds room. source: each piece's own pixels a width"""
        lo, hi, best = 0.0, None, None
        area = sum((self.metres[i] * self.weight[i]) ** 2 * areas(self.uv, self.g["tris"][x]).sum() for i, x in enumerate(self.tris) if len(x))
        d = self.size * 0.75 / np.sqrt(area)
        for _ in range(9):  # on a coarse grid first: quick
            if self.try_pack(d, source, 2 * self.cell):
                lo, d = d, (d + hi) / 2 if hi else d * 1.12
            else:
                hi, d = d, (lo + d) / 2 if lo else d * 0.8
            if hi and lo and hi / lo < 1.03:
                break
        d = lo * 1.12
        while best is None and d > lo * 0.8:
            r = self.try_pack(d, source, self.cell)
            best = r and r + (d,)
            d *= 0.96
        check(best is not None, "no room in the atlas")
        self.scale, self.place, self.filled, self.density = best
        return self

    def corner(self, i):
        return self.uv[self.g["tris"][self.tris[i]]].min((0, 1)) - (self.margin + 1) / self.scale[i]

    def texture_places(self):
        """Every vertex's place in the atlas, 0..1"""
        out = np.zeros_like(self.uv)
        for i, p in enumerate(self.place):
            if p is None:
                continue
            v = np.unique(self.g["tris"][self.all[i]])
            q = (self.uv[v] - self.corner(i)) * self.scale[i]
            out[v] = (q[:, ::-1] if p[2] else q) + p[:2]
        return out / self.size

    def bake(self, layer):
        """layer(material number, pixels a picture's width, u, v) -> n x parts floats; the gaps get the nearest piece's edge"""
        out, have = None, np.zeros((self.size, self.size), bool)
        for i, p in enumerate(self.place):
            if p is None:
                continue
            a, _ = self.mask(i, self.scale[i], False)
            ys, xs = np.nonzero(a)
            c, total = self.corner(i), 0
            for ox in (-0.25, 0.25):
                for oy in (-0.25, 0.25):
                    total = total + layer(int(self.mat[i]), self.scale[i], c[0] + (xs + 0.5 + ox) / self.scale[i], c[1] + (ys + 0.5 + oy) / self.scale[i])
            x, y = (ys, xs) if p[2] else (xs, ys)
            if out is None:
                out = np.zeros((self.size, self.size, total.shape[1]), np.float32)
            keep = ~have[y + p[1], x + p[0]]
            out[(y + p[1])[keep], (x + p[0])[keep]] = (total / 4)[keep]
            have[y + p[1], x + p[0]] = True
        # smaller and smaller copies fill the gaps, so that mips do not bleed the background in
        levels = [(out * have[..., None], have.astype(np.float32))]
        while levels[-1][0].shape[0] > 1:
            a, w = levels[-1]
            n = a.shape[0] // 2
            levels.append((a.reshape(n, 2, n, 2, -1).sum((1, 3)), w.reshape(n, 2, n, 2).sum((1, 3))))
        fill = levels[-1][0] / np.maximum(levels[-1][1], 1e-9)[..., None]
        for a, w in reversed(levels[:-1]):
            up = fill.repeat(2, 0).repeat(2, 1)
            fill = np.where(w[..., None] > 0, a / np.maximum(w, 1e-9)[..., None], up)
        return fill


# ---- a chassis --------------------------------------------------------------------------------------------------------------

class Maker:
    def __init__(self, a):
        self.a = a
        self.pc = Store.open(a.pc / "data/rad15/win10", f"{symbol(SET):016x}")
        self.base = Store.open(a.base)
        self.pictures = Pictures(self.pc)
        self.cook = Cooker(a.astcenc, a.tmp)
        self.files, self.info, self.report = {}, {}, {}
        self.materials = []
        self.joint_map = self.joints()

    def joints(self):
        """PC joint -> Quest joint: the Quest's skeleton is the PC's first 85 joints; the others go to their parent"""
        def table(b, n):
            for o in range(0, len(b) - 16 * n, 4):
                r = [struct.unpack_from("<QII", b, o + 16 * i) for i in (0, n - 1)]
                if r[0][2] or r[1][2] or r[0][1] >= n or r[1][1] >= n:
                    continue
                r = [struct.unpack_from("<QII", b, o + 16 * i) for i in range(n)]
                if all(x[2] == 0 for x in r) and sorted(x[1] for x in r) == list(range(n)):
                    names = [0] * n
                    for x in r:
                        names[x[1]] = x[0]
                    return names
            raise SystemExit("stopped: a skeleton without its joint table")
        name = CHASSIS["jack"]["third"]
        b = self.pc.read((W["CSkeletonResource"], name))
        mine, theirs = table(b, 125), table(self.base.read((A["CSkeletonResource"], S11["model"])), 85)
        check(mine[:85] == theirs, "the Quest's skeleton is not the PC's first 85 joints")
        parents = next([struct.unpack_from("<i", b, o + 24 * i + 8)[0] for i in range(125)] for o in range(0, len(b) - 3000, 4)
                       if all(struct.unpack_from("<Q", b, o + 24 * i)[0] == mine[i] for i in range(125)))
        out = np.zeros(256, np.uint8)
        for i in range(125):
            j = i
            while j > 4 and (j >= 85 or j in UNUSED_JOINTS):
                j = parents[j]
            if j in UNUSED_JOINTS:  # the hips' own parents
                j = HIPS
            out[i] = j
        return out

    # -- pictures of a material --

    def slots(self, m):
        b = self.pc.read((W["CGMaterialResource"], self.materials[m]))
        return {s: struct.unpack_from("<Q", b, at)[0] for s, at in material_slots(b).items()}

    def glow(self, m):
        """How strongly a material glows, against the game's own bodies"""
        b = self.pc.read((W["CGMaterialResource"], self.materials[m]))
        return self.numbers(b).get(BODY_GLOW, 2.0)

    @staticmethod
    def numbers(b):
        """{setting: value} of the numbers this script needs"""
        used = [struct.unpack_from("<Q", b, at)[0] for at in (0x28 + 0x30, 0x60 + 0x30, 0xA0 + 0x30, 0xD8 + 0x30, 0x118 + 0x30, 0x150 + 0x30)]
        size = [n * s for n, s in zip(used, (1, 16, 8, 8, 32, 16))]
        start = len(b) - sum(size)
        out = {}
        if 0 < start < len(b):
            for i in range(used[1]):
                name, at = struct.unpack_from("<QI", b, start + size[0] + 16 * i)
                if name == BODY_GLOW and at * 4 + 4 <= size[0]:
                    out[name], = struct.unpack_from("<f", b, start + at * 4)
        return out

    def colour(self, m, scale, u, v):
        s, P = self.slots(m), self.pictures
        big = lambda n: min(max(P.size(n)), 2 ** int(np.ceil(np.log2(max(8, scale * 1.4)))))  # noqa: E731
        base = linear(sample(P.get(s[BASE], big(s[BASE])), u, v)[:, :3])
        if P.has(s.get(HEIGHT_AO, 0)):
            base = base * sample(P.get(s[HEIGHT_AO], big(s[HEIGHT_AO])), u, v)[:, 1:2]
        if P.has(s.get(NORMAL, 0)):
            n = big(s[NORMAL])
            a = P.get(s[NORMAL], n)
            d = 1.0 / a.shape[1]
            at = lambda du, dv: sample(a, u + du * d, v + dv * d)[:, :2] * 2 - 1  # noqa: E731
            c = at(0, 0)
            z = np.sqrt(np.clip(1 - (c ** 2).sum(1), 0, 1))
            edge = (at(1.5, 0) - at(-1.5, 0))[:, 0] + (at(0, 1.5) - at(0, -1.5))[:, 1]  # over 0: a raised edge
            base = base * (0.8 + 0.2 * z + np.clip(0.06 * edge, -0.08, 0.08))[:, None]
        return base

    def emission(self, m, scale, u, v):
        s, P = self.slots(m), self.pictures
        if not P.has(s.get(EMISSIVE, 0)):
            return np.zeros((len(u), 1), np.float32)
        n = min(max(P.size(s[EMISSIVE])), 2 ** int(np.ceil(np.log2(max(8, scale * 1.4)))))
        return linear(sample(P.get(s[EMISSIVE], n), u, v)[:, :3].max(1, keepdims=True)) * min(2.0, max(1.0, self.glow(m) / 5))

    def page(self, name, g, weight, size=2048):
        """The atlas of geometry g and its two pictures: (texture places, {slot: texture})"""
        sizes = {m: max(self.pictures.size(self.slots(m)[BASE])) for m in set(g["mat"].tolist())}
        at = Atlas(g, size, weight)
        at.pack(np.array([sizes.get(int(m), 1024) * 1.0 for m in at.mat]))
        out = self.pictured(name, at.bake(self.colour), at.bake(self.emission))
        print(f"  {name}: {len([x for x in at.place if x])} pieces, {at.density:.0f} pixels a metre, {at.filled:.0%} full", flush=True)
        self.report[name] = dict(pieces=len([x for x in at.place if x]), pixels_a_metre=round(at.density), full=round(at.filled, 2))
        return at, out

    def pictured(self, name, c, e):
        """The colour and glow pictures, cooked: {slot: texture}"""
        size = len(c)
        full = lambda a: np.dstack([a, np.ones(a.shape[:2])])  # noqa: E731
        colour = Image.fromarray((full(srgb(c)) * 255 + 0.5).astype(np.uint8))
        n = size // 2
        e = np.clip(e[..., 0], 0, 1).reshape(n, 2, n, 2).mean((1, 3))
        glow = Image.fromarray((np.dstack([srgb(e), np.zeros_like(e), np.zeros_like(e), np.ones_like(e)]) * 255 + 0.5).astype(np.uint8))
        out = {}
        for slot, what, im in ((BASE, "colour", colour), (EMISSIVE, "glow", glow)):
            if slot == EMISSIVE and e.max() < 0.02:
                out[slot] = BLACK
                continue
            t = symbol(f"evr_quest_{name}_{what}")
            err = self.add_texture(t, im)
            im.save(self.a.tmp / f"{name}_{what}.png")
            out[slot] = t
            print(f"  {name} {what}: {im.size[0]}, cooked error {err:.1f} of 255", flush=True)
        return {**out, **{m: BLACK for m in MASKS}}

    # -- results --

    def put(self, what, name, data, like):
        """like: a resource of the game's own whose record details this one takes"""
        t = A.get(what, what)
        check((t, name) not in self.base.rows, f"{t:016x}/{name:016x} is one of the game's own")
        self.files[(t, name)] = data
        self.info[(t, name)] = self.base.rows[(t, like)]

    def add_texture(self, name, image, block=8):
        record, data, err = self.cook.texture(image, block)
        self.put("CGTextureResource", name, record, 0x9F60012242870384)
        self.put("CGTextureResource#GPU", name, data, 0x9F60012242870384)
        return err

    def material(self, name, like, textures, live=1):
        """live: see fill(). Set 1 is where the player's decal and number go on the game's bodies: here there are none"""
        m = name if isinstance(name, int) else symbol(name)
        b = material_with(self.base.read((A["CGMaterialResource"], like)), textures)
        off = {"customization.applydecal": 0, "customization.enablenumbers": 0} if live == 1 else {}
        self.put("CGMaterialResource", m, material_switches(b, {"baseuvset": live, **off}), like)
        return m

    def model(self, name, like, mesh, materials):
        """Everything a model needs under the new name, from the game's own `like`. materials: {the game's: ours}"""
        old, new = struct.pack("<Q", like), struct.pack("<Q", name)
        pairs, rest = archive_read(self.base.read((A["CArchiveResource"], like)))
        renamed = {struct.pack("<Q", a): struct.pack("<Q", b) for a, b in materials.items() if a != like}
        for t, r in list(self.base.rows):
            if r != like or t == A["CArchiveResource"]:
                continue
            if t in (A["CGMeshListResource"], A["CGMeshListResource#GPU"]):
                data = mesh[t == A["CGMeshListResource#GPU"]]
            elif t == A["CGMaterialResource"]:
                continue  # a booster's, put() by the caller
            elif t == A["CGSceneResource"]:
                data = self.base.read((t, r))
                for a, b in renamed.items():
                    data = data.replace(a, b)
                data = data.replace(old, new)
            else:
                data = self.base.read((t, r)).replace(old, new)
            self.put(t, name, data, like)
        # what only the replaced materials used is not loaded any more
        tex = {r: {struct.unpack_from("<Q", b, at)[0] for at in material_slots(b).values()} for r, b in
               ((r, self.files.get((t, r)) or self.base.read((t, r))) for t, r in pairs if t == A["CGMaterialResource"])}
        gone = set().union(*(tex.get(m, set()) for m in materials)) - set().union(set(), *(v for m, v in tex.items() if m not in materials))
        used = [struct.unpack_from("<Q", self.files[(A["CGMaterialResource"], m)], at)[0]
                for m in materials.values() for at in material_slots(self.files[(A["CGMaterialResource"], m)]).values()]
        out = []
        for t, r in pairs:
            if t == A["CGMaterialResource"] and r in materials:
                r = materials[r]
            elif r == like:
                r = name
            elif t == A["CGTextureResource"] and r in gone and r not in used:
                continue
            out.append((t, r))
        t = A["CGTextureResource"]
        have = {r for k, r in out if k == t}
        last = max(i for i, (k, _) in enumerate(out) if k == t)
        for r in dict.fromkeys(used):
            if r not in have and ((t, r) in self.base.rows or (t, r) in self.files):
                last += 1
                out.insert(last, (t, r))
        self.put("CArchiveResource", name, archive_write(out, rest), like)

    # -- vertices --

    def decimate(self, name, g, atlas_scale, importance, targets):
        """[triangles] for each target, of geometry g's own vertices"""
        chart = np.unique(np.c_[g["mat"], charts(g)], axis=0, return_inverse=True)[1].reshape(-1)
        v = np.zeros(len(g["pos"]), np.dtype([("p", "<f4", 3), ("n", "<f4", 3), ("uv", "<f4", 2), ("i", "<f4"), ("c", "<u4"), ("j", "u1", 4), ("w", "u1", 4)]))
        v["p"], v["n"], v["uv"], v["i"], v["c"] = g["pos"], g["nrm"], g["uv"] * atlas_scale[:, None], importance, chart
        v["j"], v["w"] = g["joints"], g["weights"]
        src, dst = self.a.tmp / f"{name}.in", self.a.tmp / f"{name}.out"
        src.write_bytes(struct.pack("<3I", len(v), len(g["tris"]), len(targets)) + v.tobytes() + g["tris"].astype("<u4").tobytes()
                        + struct.pack(f"<{len(targets)}I", *targets))
        subprocess.run([str(self.a.decimate.resolve()), str(src), str(dst)], check=True, stdout=subprocess.DEVNULL)
        b, at, out, errors = dst.read_bytes(), 0, [], []
        for _ in targets:
            n, e = struct.unpack_from("<If", b, at)
            out.append(np.frombuffer(b, "<u4", 3 * n, at + 8).reshape(-1, 3))
            at += 8 + 12 * n
            errors.append(round(e * 1000, 2))
        print(f"  {name}: {len(g['tris'])} -> {[len(t) for t in out]} triangles, given up {errors} mm", flush=True)
        self.report[name + "_tris"] = dict(before=len(g["tris"]), after=[len(t) for t in out], error_mm=errors)
        return out

    @staticmethod
    def share(g, joints):
        """How much of each vertex follows these joints, 0..1"""
        return (np.isin(g["joints"], list(joints)) * g["weights"].astype(np.float32)).sum(1) / 255

    @staticmethod
    def hand(g):
        return Maker.share(g, set(range(29, 43)) | set(range(49, 85))) > 0.5

    def glowing(self, g):
        """1 for vertices of triangles that glow somewhere (eyes, lights): their outline is what one sees of them"""
        t = g["tris"]
        mat, on = g["mat"][t[:, 0]], np.zeros(len(t), bool)
        for m in np.unique(mat):
            i = np.flatnonzero(mat == m)
            for share in ((1 / 3, 1 / 3, 1 / 3), (0.7, 0.15, 0.15), (0.15, 0.7, 0.15), (0.15, 0.15, 0.7)):
                uv = (g["uv"][t[i]] * np.array(share)[:, None]).sum(1)
                on[i] |= self.emission(int(m), 512, uv[:, 0], uv[:, 1])[:, 0] > 0.05
        out = np.zeros(len(g["pos"]))
        out[t[on].reshape(-1)] = 1
        return out

    def vertices(self, g, uv):
        """The rest of what a Quest vertex holds; places() says which texture place is which"""
        p = g["pos"]
        colour = np.tile(np.array([0, 0, 0, 255], np.uint8), (len(p), 1))
        colour[self.share(g, [HEAD_JOINT]) > 0.5, 0] = 255
        hand = self.hand(g)
        colour[hand, 2] = np.where(p[hand, 0] > 0, HANDS[0], HANDS[1])
        return dict(pos=p, nrm=g["nrm"], tan=g["tan"], uv0=uv,
                    front=front_view(p), colour=colour, joints=g["joints"], weights=g["weights"])

    @staticmethod
    def places(mesh, i, v):
        """v with its texture places 1..3 used as the game's own model in slot i uses them: the picture's places again, the
        body's front view, or the places of the player's decal. Which is where differs between the game's models. The decal is
        painted wherever its places lie within 0..1, so here they all lie outside, as nearly all do on the game's models"""
        own = {e[4]: mesh.get(i, 4, e[4]) for e in mesh.slots[i]["decl"] if e[0] == 4 and e[2] == 8}
        at, out = mesh.position(mesh.slots[i]), dict(v)
        for k in (1, 2, 3):
            if k not in own or f"uv{k}" in v:
                continue
            if np.abs(own[k] - own[0]).max() < 1e-3:
                out[f"uv{k}"] = v["uv0"]
            elif np.median(np.abs(own[k] - front_view(at))) < 0.03:
                out[f"uv{k}"] = v["front"]
            else:
                out[f"uv{k}"] = np.full_like(v["uv0"], NO_DECAL)
        del out["front"]
        return out

    @staticmethod
    def fill(mesh, i, v, tris, draws=None, live=None):
        """Slot i drawn with vertices v (only those the triangles use, in the order they come). live: the texture places a
        player's own suit picture is painted by (the material's `baseuvset`). The game draws the mesh flat into it, and what no
        triangle covers stays blank, which showed as light seams along every piece"""
        s = mesh.slots[i]
        tris = cache_order(tris)
        v = Maker.places(mesh, i, dict(v, nrm=shaded(v["pos"], v["nrm"], tris)))
        if live is not None:
            v[f"uv{live}"] = widened(v["pos"], v["uv0"], tris, LIVE_RIM)
        used, first, back = np.unique(tris, return_index=True, return_inverse=True)
        rank = np.empty(len(used), np.int64)
        rank[np.argsort(first)] = np.arange(len(used))
        v = {k: x[used[np.argsort(first)]] for k, x in v.items()}
        s["streams"], s["tris"] = pack(s["decl"], v), rank[back.reshape(-1)].reshape(-1, 3)
        s["draws"] = [Maker.ranged(d, 0, len(used), 0, tris.size) for d in (draws or s["draws"])]

    @staticmethod
    def ranged(d, v0, vn, i0, n, material=None, entry=None):
        d = bytearray(d)
        struct.pack_into("<4I", d, 68, v0, vn, i0, n)
        if material is not None:
            struct.pack_into("<2I", d, 40, material, entry)
        return bytes(d)

    def make(self, key):
        c = CHASSIS[key]
        self.materials = []
        print(key, flush=True)
        third, first = Model(self.pc, c["third"], self.joint_map), Model(self.pc, c["first"], self.joint_map)
        body3 = merged(third.slot(0), self.materials)
        body1 = merged(first.slot(0), self.materials)
        _, glass = third.slot(c["glass"])[0]
        # hidden triangles: glass does not hide what is under it
        keep3, body3["open"] = seen(body3)
        keep1, body1["open"] = seen(body1)
        before, base = (len(body3["tris"]), len(body1["tris"])), S11
        body3, body1 = cut(body3, keep3), cut(body1, keep1)
        arm = (np.isin(body1["joints"], list(ARM_JOINTS)) * body1["weights"].astype(int)).sum(1) > 127
        arm = arm[body1["tris"]].sum(1) >= 2
        arms, torso = cut(body1, arm), cut(body1, ~arm)
        print(f"  never seen: {before[0] - len(body3['tris'])} of {before[0]} triangles (third person), "
              f"{before[1] - len(body1['tris'])} of {before[1]} (first person)", flush=True)
        self.report[key] = dict(third_before=before[0], third_seen=len(body3["tris"]), first_before=before[1], first_seen=len(body1["tris"]))

        # one picture for the third person's body and the first person's torso, one for the first person's arms, as the game has
        head = lambda g: self.share(g, [HEAD_JOINT]) > 0.5  # noqa: E731
        price = lambda g: (0.3 + 0.7 * g["open"]) * (1 + 14 * self.glowing(g))  # noqa: E731  what lies deep inside may change more
        both = join(body3, torso)
        at, tex = self.page(f"{key}_body", both, np.where(head(both), 1.7, 1.0) * (0.5 + 0.5 * both["open"]), SHEET)
        at1, tex1 = self.page(f"{key}_arms", arms, 0.5 + 0.5 * arms["open"])
        uv, uv1, n3 = at.texture_places(), at1.texture_places(), len(body3["pos"])
        metres = at.metres[at.group]
        body_mat = self.material(f"evr_quest_{key}_body", base["body"], tex)
        arms_mat = self.material(f"evr_quest_{key}_arms", FIRST["hands"], tex1)

        # third person
        mesh = MeshList(self.base.read((A["CGMeshListResource"], base["model"])), self.base.read((A["CGMeshListResource#GPU"], base["model"])))
        light = body3["pos"][head(body3) & (self.glowing(body3) > 0)]
        eyes = np.where(np.sqrt(((body3["pos"][:, None] - light[None]) ** 2).sum(-1)).min(1) < 0.022, EYE_PRICE, 1)
        near = eyes * np.where(head(body3), HEAD_PRICE, np.where(self.share(body3, LOWER_ARMS) > 0.5, HAND_PRICE, 1)) * price(body3)
        far = np.where(head(body3), 1.5, np.where(self.hand(body3), 0.5, 1)) * price(body3)  # far away the whole figure counts
        lods = self.decimate(f"{key}_third", body3, metres[:n3], near, BODY_TRIS[:3])
        lods += self.decimate(f"{key}_third_far", body3, metres[:n3], far, BODY_TRIS[3:])
        v = self.vertices(body3, uv[:n3])
        for i, t in zip(base["slots"], lods):
            self.fill(mesh, i, v, t, live=1)
        # the glass keeps its texture places; an emote is painted by the second set, taken from the game's visor of that shape
        g = cut(glass, slice(None))
        g["mat"] = np.zeros(len(g["pos"]), np.uint32)
        like, j = c["visor_like"], base["visor"][0]
        own = MeshList(self.base.read((A["CGMeshListResource"], like)), self.base.read((A["CGMeshListResource#GPU"], like)))
        vis = self.vertices(g, g["uv"])
        vis["uv1"] = carried(g["pos"], own.get(j, 0), own.slots[j]["tris"], own.get(j, 4, 1).astype(np.float64))
        vis["uv4"], vis["colour"][:, 0], vis["colour1"] = g["uv"], 255, np.full((len(g["pos"]), 4), 255, np.uint8)
        lods = self.decimate(f"{key}_visor", g, np.full(len(g["pos"]), 0.3), np.ones(len(g["pos"])), VISOR_TRIS)
        for i, t in zip(base["visor"], lods):
            self.fill(mesh, i, vis, t)
        self.model(c["third"], base["model"], mesh.write(), {base["body"]: body_mat})

        # first person
        mesh = MeshList(self.base.read((A["CGMeshListResource"], FIRST["model"])), self.base.read((A["CGMeshListResource#GPU"], FIRST["model"])))
        self.fill(mesh, 0, self.vertices(arms, uv1), self.decimate(f"{key}_arms", arms, at1.metres[at1.group], price(arms), (ARM_TRIS,))[0], live=1)
        self.fill(mesh, 2, self.vertices(torso, uv[n3:]), self.decimate(f"{key}_torso", torso, metres[n3:], price(torso), (TORSO_TRIS,))[0], live=1)
        dot = {k: x[:3].copy() for k, x in self.vertices(torso, uv[n3:]).items()}  # the neck slot stays empty, as on PC
        dot["pos"][:] = (0, 1, 0)
        self.fill(mesh, 1, dot, np.array([[0, 1, 2]]))
        self.model(c["first"], FIRST["model"], mesh.write(), {FIRST["body"]: body_mat, FIRST["hands"]: arms_mat})

        # booster
        m = Model(self.pc, c["booster"], self.joint_map)
        g = merged([p for p in m.slot(0) if p[0] != c["booster"]], self.materials)
        keep, g["open"] = seen(g)
        g = cut(g, keep)
        at, tex = self.page(f"{key}_booster", g, 0.5 + 0.5 * g["open"], 1024)
        like = BOOSTER["model"]
        self.material(c["booster"], like, tex, live=3)
        mesh = MeshList(self.base.read((A["CGMeshListResource"], like)), self.base.read((A["CGMeshListResource#GPU"], like)))
        lods = self.decimate(f"{key}_booster", g, at.metres[at.group], 0.3 + 0.7 * g["open"], c["booster_tris"])
        v = self.vertices(g, at.texture_places())
        v["colour"][:] = (0, 0, 0, 255)
        for i, t in zip(BOOSTER["slots"], lods):
            self.fill(mesh, i, v, t, live=3)
        self.model(c["booster"], like, mesh.write(), {like: c["booster"]})

    def icons(self):
        for name in ICONS:
            im = Image.fromarray((self.pictures.get(name, ICON_SIZE) * 255 + 0.5).astype(np.uint8))
            check(im.size == (ICON_SIZE, ICON_SIZE), "an icon's size")
            print(f"  icon {name:016x}: cooked error {self.add_texture(name, im, 4):.1f} of 255", flush=True)

    def write(self):
        out = self.a.out / "rad15/android"
        for d in ("manifests", "packages"):
            (out / d).mkdir(parents=True, exist_ok=True)
        z = zstandard.ZstdCompressor(level=19)
        rows, frames, data, buf, cur = [], [], bytearray(), bytearray(), []

        def flush():
            if cur:
                p = z.compress(bytes(buf))
                rows.extend(r._replace(frame=len(frames)) for r in cur)
                frames.append((0, len(data), len(p), len(buf)))
                data.extend(p)
                buf.clear()
                cur.clear()
        for k in sorted(self.files):
            d, like = self.files[k], self.info[k]
            if cur and len(buf) + len(d) > FRAME_TARGET:
                flush()
            buf += bytes(-len(buf) % 16)
            cur.append(Res(*k, 0, len(buf), len(d), like.align, like.info))
            buf += d
        flush()
        signed = lambda v: v - (1 << 64) if v >> 63 else v  # noqa: E731
        rows.sort(key=lambda r: (signed(r.type), signed(r.name)))
        name = f"{symbol(SET):016x}"
        (out / "packages" / (name + "_0")).write_bytes(data)
        (out / "manifests" / name).write_bytes(pack_manifest(build_manifest(rows, frames + [(0, len(data), 0, 0), (0, 0, 0, 0)], 1)))
        back = Store.open(out, name)
        check(set(back.rows) == set(self.files) and all(back.read(k) == d for k, d in self.files.items()), "the written set reads back differently")
        total = sum(len(d) for d in self.files.values())
        self.report["set"] = dict(resources=len(rows), bytes=total, packed=len(data), sha256=hashlib.sha256(data).hexdigest())
        (self.a.tmp / "report.json").write_text(json.dumps(self.report, indent=1))
        print(f"{name}: {len(rows)} resources, {total / 1e6:.1f} MB, {len(data) / 1e6:.1f} MB packed; reads back the same")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("pc", "base", "astcenc", "decimate", "tmp", "out"):
        ap.add_argument("--" + n, type=Path, required=True)
    ap.add_argument("--only", choices=CHASSIS, help="one chassis alone, to try things out")
    a = ap.parse_args()
    a.tmp.mkdir(parents=True, exist_ok=True)
    m = Maker(a)
    for key in CHASSIS:
        if a.only in (None, key):
            m.make(key)
    m.icons()
    m.write()


if __name__ == "__main__":
    main()
