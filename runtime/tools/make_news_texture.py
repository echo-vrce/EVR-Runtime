"""Makes the UPDATES card's art (ui_mnu_news_latest) for a release from a picture.

    python -I make_news_texture.py update.png out/news/ui_mnu_news_latest.dds     PC
    python -I make_news_texture.py update.png out/news/ui_mnu_news_latest.astc    Quest

The picture is scaled to 2048 x 1024 (the stock texture's size; give it a 2:1 picture) and stored as the stock one is:
BC1 sRGB with a full mip chain on PC, bare ASTC 8 x 8 sRGB blocks with the same mips on the Quest. The runtime serves it in place of the stock UPDATE NEWS art (updates/news_texture.h).
Needs Pillow and numpy.
"""
import struct
import sys

import numpy as np
from PIL import Image

WIDTH, HEIGHT = 2048, 1024
DXGI_BC1_UNORM_SRGB = 72

def to565(c):
    c = np.clip(np.rint(c), 0, 255).astype(np.int32)
    return ((c[..., 0] * 31 + 127) // 255 << 11) | ((c[..., 1] * 63 + 127) // 255 << 5) | ((c[..., 2] * 31 + 127) // 255)

def from565(v):
    return np.stack([((v >> 11) & 31) * 255 / 31, ((v >> 5) & 63) * 255 / 63, (v & 31) * 255 / 31], -1)

def encode_level(img):
    h, w, _ = img.shape
    ph, pw = (h + 3) // 4 * 4, (w + 3) // 4 * 4
    if (ph, pw) != (h, w):
        img = np.pad(img, ((0, ph - h), (0, pw - w), (0, 0)), mode="edge")
    bh, bw = ph // 4, pw // 4
    px = img.reshape(bh, 4, bw, 4, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 3).astype(np.float32)
    mean = px.mean(1, keepdims=True)
    d = px - mean
    cov = np.einsum("nki,nkj->nij", d, d)
    v = np.ones((len(px), 3), np.float32)
    for _ in range(8):
        v = np.einsum("nij,nj->ni", cov, v)
        v /= np.linalg.norm(v, axis=1, keepdims=True) + 1e-9
    t = np.einsum("nki,ni->nk", d, v)
    lo = mean[:, 0] + v * t.min(1, keepdims=True)
    hi = mean[:, 0] + v * t.max(1, keepdims=True)
    c0, c1 = to565(hi), to565(lo)
    swap = c0 < c1
    c0, c1 = np.where(swap, c1, c0), np.where(swap, c0, c1)
    p0, p1 = from565(c0), from565(c1)
    eq = c0 == c1
    pal = np.stack([p0, p1, (2 * p0 + p1) / 3, (p0 + 2 * p1) / 3], 1)
    dist = ((px[:, :, None, :] - pal[:, None, :, :]) ** 2).sum(-1)
    idx = dist.argmin(2).astype(np.uint32)
    idx[eq] = 0
    bits = np.zeros(len(px), np.uint32)
    for i in range(16):
        bits |= idx[:, i] << (2 * i)
    out = np.zeros((len(px), 8), np.uint8)
    out[:, 0], out[:, 1] = c0 & 255, c0 >> 8
    out[:, 2], out[:, 3] = c1 & 255, c1 >> 8
    for k in range(4):
        out[:, 4 + k] = (bits >> (8 * k)) & 255
    return out.tobytes()

def write_dds(path, image, w, h, dxgi):
    im = image.convert("RGB").resize((w, h), Image.LANCZOS)
    mips, levels = 0, []
    mw, mh = w, h
    while True:
        levels.append(encode_level(np.asarray(im.resize((mw, mh), Image.LANCZOS) if (mw, mh) != (w, h) else im)))
        mips += 1
        if mw == 1 and mh == 1:
            break
        mw, mh = max(1, mw // 2), max(1, mh // 2)
    hdr = bytearray(148)
    hdr[0:4] = b"DDS "
    struct.pack_into("<IIIIIII", hdr, 4, 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000, h, w, len(levels[0]), 1, mips)  # depth 1, as the stock header
    struct.pack_into("<II4s", hdr, 76, 32, 0x4, b"DX10")
    struct.pack_into("<I", hdr, 108, 0x1000 | 0x8 | 0x400000)
    struct.pack_into("<IIIII", hdr, 128, dxgi, 3, 0, 1, 0)
    data = bytes(hdr) + b"".join(levels)
    open(path, "wb").write(data)
    return data


# ---- ASTC 8 x 8, one partition, RGB endpoints (Khronos Data Format Specification, chapter 23) ----
# (grid width, height, weight levels, block mode bits). Each block takes the one that fits it best: many coarse weights
# for text, few fine ones for soft pictures.
def small_mode(w, h, r):  # grids of 6..9 a side, one weight range table
    return (r >> 1 & 3) << 2 | (r & 1) << 4 | (w - 6) << 5 | 1 << 8 | (h - 6) << 9


def wide_mode(w, h, r):  # the rows of the block mode table with R1 and R2 in bits 0 and 1
    m = (r >> 1 & 3) | (r & 1) << 4
    if 4 <= w <= 7 and h <= 5:
        return m | (h - 2) << 5 | (w - 4) << 7
    if w == 8:
        return m | 1 << 2 | (h - 2) << 5
    return m | 2 << 2 | (w - 2) << 5 | (h - 8) << 7


MODES = [(8, 8, 2, small_mode(8, 8, 2)), (7, 7, 3, small_mode(7, 7, 3)), (6, 6, 4, small_mode(6, 6, 4)),
         (8, 5, 3, wide_mode(8, 5, 3)), (5, 8, 3, wide_mode(5, 8, 3)), (5, 5, 8, wide_mode(5, 5, 7))]
WEIGHTS = {2: [0, 64], 3: [0, 32, 64], 4: [0, 21, 43, 64], 8: [0, 9, 18, 27, 37, 46, 55, 64]}
# levels: (bits, base of the rest). Endpoint ranges, largest first: the decoder takes the largest that fits.
RANGES = {2: (1, 1), 3: (0, 3), 4: (2, 1), 8: (3, 1), 256: (8, 1), 192: (6, 3), 160: (5, 5), 128: (7, 1), 96: (5, 3), 80: (4, 5),
          64: (6, 1), 48: (4, 3), 40: (3, 5), 32: (5, 1)}


def ise_bits(levels, n):
    bits, base = RANGES[levels]
    return n * bits + (0 if base == 1 else (8 * n + 4) // 5 if base == 3 else (7 * n + 2) // 3)


def trits_of(t):
    b = [t >> i & 1 for i in range(8)]
    if t >> 2 & 7 == 7:
        c, t4, t3 = (t >> 5 & 7) << 2 | (t & 3), 2, 2
    else:
        c = t & 31
        t4, t3 = (2, b[7]) if t >> 5 & 3 == 3 else (b[7], t >> 5 & 3)
    if c & 3 == 3:
        t2, t1, t0 = 2, c >> 4 & 1, (c >> 3 & 1) << 1 | (c >> 2 & 1 & ~(c >> 3) & 1)
    elif c >> 2 & 3 == 3:
        t2, t1, t0 = 2, 2, c & 3
    else:
        t2, t1, t0 = c >> 4 & 1, c >> 2 & 3, (c >> 1 & 1) << 1 | (c & 1 & ~(c >> 1) & 1)
    return t0, t1, t2, t3, t4


def quints_of(q):
    b = [q >> i & 1 for i in range(7)]
    if q >> 1 & 3 == 3 and q >> 5 & 3 == 0:
        return 4, 4, b[0] << 2 | (b[4] & ~b[0] & 1) << 1 | (b[3] & ~b[0] & 1)
    if q >> 1 & 3 == 3:
        q2, c = 4, (q >> 3 & 3) << 3 | (~(q >> 5) & 3) << 1 | b[0]
    else:
        q2, c = q >> 5 & 3, q & 31
    return (c >> 3 & 3, 4, q2) if c & 7 == 5 else (c & 7, c >> 3 & 3, q2)


def inverse(decode, base, n, codes):  # the smallest code: a block cut short then has zeros where it is cut
    table = np.zeros(base ** n, np.int64)
    for code in reversed(range(codes)):
        table[sum(v * base ** i for i, v in enumerate(decode(code)))] = code
    return table


PACK = {3: (5, inverse(trits_of, 3, 5, 256), (2, 2, 1, 2, 1)), 5: (3, inverse(quints_of, 5, 3, 128), (3, 2, 2))}


def ise(values, levels):
    """The bits (blocks x n, 0 or 1) of `values` (blocks x count) as an integer sequence."""
    bits, base = RANGES[levels]
    out = []
    put = lambda v, n: out.extend((v >> i & 1) for i in range(n))
    count = values.shape[1]
    if base == 1:
        for i in range(count):
            put(values[:, i], bits)
    else:
        per, table, share = PACK[base]
        for at in range(0, count, per):
            part = values[:, at:at + per]
            code = table[sum((part[:, i] >> bits) * base ** i for i in range(part.shape[1]))]
            for i in range(part.shape[1]):
                put(part[:, i] & ((1 << bits) - 1), bits)
                put(code, share[i])
                code = code >> share[i]
    return np.stack(out, 1)[:, :ise_bits(levels, count)]


def endpoint_table(levels):
    """The 0..255 value of every code of an endpoint range."""
    bits, base = RANGES[levels]
    v = np.arange(levels)
    if base == 1:
        return sum(((v << (8 - bits)) >> (bits * k)) for k in range(8 // bits + 1)) if bits < 8 else v
    m, d = v & ((1 << bits) - 1), v >> bits
    x = m >> 1
    b, c = {(3, 4): (lambda: x << 6 | x, 22), (3, 5): (lambda: x << 5 | x >> 2, 11), (3, 6): (lambda: x << 4 | x >> 4, 5),
            (5, 3): (lambda: x << 7 | x << 1 | x >> 1, 26), (5, 4): (lambda: x << 6 | x >> 1, 13),
            (5, 5): (lambda: x << 5 | x >> 3, 6)}[(base, bits)]
    a = (m & 1) * 511
    t = (d * c + b()) ^ a
    return (a & 128) | t >> 2


def infill(gw, gh):
    """How much of each grid weight (sixteenths) every texel of a block gets."""
    m = np.zeros((64, gw * gh), np.int64)
    d = (1024 + 4) // 7
    for t in range(8):
        for s in range(8):
            gs, gt = (d * s * (gw - 1) + 32) >> 6, (d * t * (gh - 1) + 32) >> 6
            js, fs, jt, ft = gs >> 4, gs & 15, gt >> 4, gt & 15
            w11 = (fs * ft + 8) >> 4
            for dx, dy, w in ((0, 0, 16 - fs - ft + w11), (1, 0, fs - w11), (0, 1, ft - w11), (1, 1, w11)):
                if w:
                    m[t * 8 + s, (jt + dy) * gw + js + dx] += w
    return m


def nearest(table, x):
    order = np.argsort(table)
    s = table[order]
    i = np.clip(np.searchsorted(s, x), 1, len(s) - 1)
    return order[np.where(x - s[i - 1] <= s[i] - x, i - 1, i)]


def encode_mode(px, lo, hi, mode):
    gw, gh, wl, bits = mode
    n = gw * gh
    room = 111 - ise_bits(wl, n)
    el = max(k for k in RANGES if k >= 32 and ise_bits(k, 6) <= room)
    table, wt, m = endpoint_table(el), np.array(WEIGHTS[wl]), infill(gw, gh)
    solve = np.linalg.pinv(m / 16.0).T
    for step in range(3):
        if step:  # endpoints that fit the weights just chosen
            a = (64 - w) / 64.0
            b = 1 - a
            aa, ab, bb = (a * a).sum(1), (a * b).sum(1), (b * b).sum(1)
            det = aa * bb - ab * ab
            ok = det > 1e-3
            det = np.where(ok, det, 1)[:, None]
            pa, pb = np.einsum("nk,nkc->nc", a, px), np.einsum("nk,nkc->nc", b, px)
            lo = np.where(ok[:, None], (pa * bb[:, None] - pb * ab[:, None]) / det, lo)
            hi = np.where(ok[:, None], (pb * aa[:, None] - pa * ab[:, None]) / det, hi)
        c0, c1 = nearest(table, np.clip(lo, 0, 255)), nearest(table, np.clip(hi, 0, 255))
        swap = (table[c1].sum(1) < table[c0].sum(1))[:, None]  # that order means another colour mode
        c0, c1 = np.where(swap, c1, c0), np.where(swap, c0, c1)
        lo, hi = np.where(swap, hi, lo), np.where(swap, lo, hi)
        e0, e1 = table[c0].astype(np.float32), table[c1].astype(np.float32)
        d = e1 - e0
        t = np.einsum("nkc,nc->nk", px - e0[:, None], d) / np.maximum((d * d).sum(1), 1e-6)[:, None]
        grid = nearest(wt, np.clip(np.clip(t, 0, 1) @ solve, 0, 1) * 64)
        w = (wt[grid] @ m.T + 8) >> 4
        got = np.floor((e0[:, None] * 256 + 128) * (64 - w[..., None]) / 64 / 256 + (e1[:, None] * 256 + 128) * w[..., None] / 64 / 256)
        err = ((got - px) ** 2).sum((1, 2))
        if step == 0:
            best, bg, b0, b1 = err, grid, c0, c1
        else:
            up = err < best
            best = np.where(up, err, best)
            bg, b0, b1 = np.where(up[:, None], grid, bg), np.where(up[:, None], c0, b0), np.where(up[:, None], c1, b1)
    block = np.zeros((len(px), 128), np.uint8)
    for i in range(11):
        block[:, i] = bits >> i & 1
    block[:, 16] = 1  # endpoint mode 8 in bits 13..16
    ends = ise(np.stack([b0[:, 0], b1[:, 0], b0[:, 1], b1[:, 1], b0[:, 2], b1[:, 2]], 1), el)
    block[:, 17:17 + ends.shape[1]] = ends
    wb = ise(bg, wl)
    block[:, 128 - wb.shape[1]:] = wb[:, ::-1]
    return best, np.packbits(block, axis=1, bitorder="little")


def encode_astc(img):
    h, w, _ = img.shape
    ph, pw = (h + 7) // 8 * 8, (w + 7) // 8 * 8
    img = np.pad(img, ((0, ph - h), (0, pw - w), (0, 0)), mode="edge")
    px = img.reshape(ph // 8, 8, pw // 8, 8, 3).transpose(0, 2, 1, 3, 4).reshape(-1, 64, 3).astype(np.float32)
    out = []
    for at in range(0, len(px), 4096):
        p = px[at:at + 4096]
        mean = p.mean(1, keepdims=True)
        d = p - mean
        cov = np.einsum("nki,nkj->nij", d, d)
        v = np.ones((len(p), 3), np.float32)
        for _ in range(8):
            v = np.einsum("nij,nj->ni", cov, v)
            v /= np.linalg.norm(v, axis=1, keepdims=True) + 1e-9
        t = np.einsum("nki,ni->nk", d, v)
        lo, hi = mean[:, 0] + v * t.min(1, keepdims=True), mean[:, 0] + v * t.max(1, keepdims=True)
        tried = [encode_mode(p, lo, hi, m) for m in MODES]
        pick = np.stack([e for e, _ in tried]).argmin(0)
        out.append(np.stack([b for _, b in tried])[pick, np.arange(len(p))].tobytes())
    return b"".join(out)


def write_astc(path, image, w, h):
    im = image.convert("RGB").resize((w, h), Image.LANCZOS)
    levels = []
    for m in range(w.bit_length()):
        levels.append(encode_astc(np.asarray(im.resize((max(1, w >> m), max(1, h >> m)), Image.LANCZOS) if m else im)))
    data = b"".join(levels)
    open(path, "wb").write(data)
    return data


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    quest = sys.argv[2].endswith(".astc")
    data = (write_astc(sys.argv[2], Image.open(sys.argv[1]), WIDTH, HEIGHT) if quest else
            write_dds(sys.argv[2], Image.open(sys.argv[1]), WIDTH, HEIGHT, DXGI_BC1_UNORM_SRGB))
    print(f"{sys.argv[2]}: {WIDTH} x {HEIGHT} {'ASTC 8x8' if quest else 'BC1'}, {len(data)} bytes")
