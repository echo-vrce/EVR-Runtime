"""Makes the UPDATES card's art (ui_mnu_news_latest) for a release from a picture.

    python -I make_news_texture.py update.png out/news/ui_mnu_news_latest.dds

The picture is scaled to 2048 x 1024 (the stock texture's size; give it a 2:1 picture) and stored as the stock one is:
BC1 sRGB with a full mip chain. The runtime serves it in place of the stock UPDATE NEWS art (updates/news_texture.h).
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


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    data = write_dds(sys.argv[2], Image.open(sys.argv[1]), WIDTH, HEIGHT, DXGI_BC1_UNORM_SRGB)
    print(f"{sys.argv[2]}: {WIDTH} x {HEIGHT} BC1, {len(data)} bytes")
