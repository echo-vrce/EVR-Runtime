"""Reads and writes RAD package sets (rad15 manifests and packages, Quest and PC). Used by the other scripts here.

A manifest file is 'ZSTD', u32 16, u64 size, u64 packed size, one zstd frame. Unpacked: u32 package count, u32 frame
size, u64 0, three section heads at 0x10 / 0x50 / 0x90 (byte length at +0, capacity at +0x20, count at +0x28), then
resources (32 bytes: type, name, frame, offset, size, align), infos (40 bytes, same order) and frames (16 bytes:
package, offset, packed size, size; an end record per package, then in repacked manifests a zero record).
"""
import collections
import hashlib
import mmap
import struct
from pathlib import Path

import zstandard

MAIN = "48037dc70b0ecab2"
XMAS = "f1125a8b2192945f"
ANDROID = "_data/5932408047/rad15/android"
FRAME_TARGET = 0x80000
Res = collections.namedtuple("Res", "type name frame offset size align info")


def md5(b):
    return hashlib.md5(b).hexdigest()


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        while b := f.read(1 << 22):
            h.update(b)
    return h.hexdigest()


def unpack_manifest(b):
    if b[:4] != b"ZSTD":
        raise ValueError("not a RAD manifest")
    _, size, packed = struct.unpack_from("<IQQ", b, 4)
    m = zstandard.ZstdDecompressor().decompress(b[24:24 + packed], max_output_size=size)
    if len(m) != size:
        raise ValueError("wrong unpacked size")
    return m


def pack_manifest(m):
    z = zstandard.ZstdCompressor(level=19).compress(m)
    return b"ZSTD" + struct.pack("<IQQ", 16, len(m), len(z)) + z


def build_manifest(resources, frames, packages):
    """The manifest_merge.h layout: exact section sizes. `frames` includes the end records and the zero record."""
    n, nb = len(resources), len(frames)
    head = bytearray(0xC0)
    struct.pack_into("<II", head, 0, packages, FRAME_TARGET)
    for i, (per, count) in enumerate(((32, n), (40, n), (16, nb))):
        struct.pack_into("<6Q", head, 0x10 + 0x40 * i, per * count, 0, 1 << 32, 0x20, count, count)
    out = [bytes(head)]
    out += [struct.pack("<QQIIII", *r[:6]) for r in resources]
    out += [struct.pack("<QQ", r.type, r.name) + r.info for r in resources]
    out += [struct.pack("<4I", *f) for f in frames]
    return b"".join(out)


class Store:
    """One manifest with its package files. packages: {package index: file}; an index left out cannot be read."""

    def __init__(self, manifest, packages):
        self.path = Path(manifest)
        self.raw = unpack_manifest(self.path.read_bytes())
        m = self.raw
        self.npackages, = struct.unpack_from("<I", m, 0)
        n, ni, nf = (struct.unpack_from("<Q", m, 0x38 + 0x40 * i)[0] for i in range(3))
        self.exact = 0xC0 + 32 * n + 40 * ni + 16 * nf == len(m)
        if n != ni or not self.exact:
            raise ValueError(f"{manifest}: section sizes do not add up")
        self.capacity = [struct.unpack_from("<Q", m, 0x30 + 0x40 * i)[0] for i in range(3)]
        self.frames = [struct.unpack_from("<4I", m, 0xC0 + 72 * n + 16 * i) for i in range(nf)]
        self.rows = {}
        for i in range(n):
            r = struct.unpack_from("<QQIIII", m, 0xC0 + 32 * i)
            at = 0xC0 + 32 * n + 40 * i
            info = m[at:at + 40]
            if struct.unpack_from("<QQ", info) != r[:2] or r[:2] in self.rows:
                raise ValueError(f"{manifest}: row {i} is out of step or listed twice")
            self.rows[r[:2]] = Res(*r, info[16:])
        self.maps = {}
        for i, p in packages.items():
            with open(p, "rb") as f:
                self.maps[i] = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        self._last = (None, None)

    @classmethod
    def open(cls, root, name=MAIN, only=None):
        root = Path(root)
        files = {int(p.name.rsplit("_", 1)[1]): p for p in (root / "packages").glob(name + "_*")}
        return cls(root / "manifests" / name, {i: p for i, p in files.items() if only is None or i in only})

    def package(self, key):
        return self.frames[self.rows[key].frame][0]

    def frame(self, i):
        if self._last[0] != i:
            pk, off, packed, size = self.frames[i]
            raw = self.maps[pk][off:off + packed]
            data = zstandard.ZstdDecompressor().decompress(raw, max_output_size=max(size, 1))
            if len(data) != size:
                raise ValueError(f"frame {i}: wrong size")
            self._last = (i, data)
        return self._last[1]

    def read(self, key):
        r = self.rows[key]
        return self.frame(r.frame)[r.offset:r.offset + r.size]

    def read_many(self, keys):
        """(key, bytes) for every key, in frame order (each frame is unpacked once)."""
        for k in sorted(keys, key=lambda k: (self.rows[k].frame, self.rows[k].offset)):
            yield k, self.read(k)

    def has_end_records(self):
        """What manifest_merge.h's HasEndRecords wants."""
        n, f = self.npackages, self.frames
        return (len(f) > n and f[-1] == (0, 0, 0, 0)
                and all(e[0] == i and e[2:] == (0, 0) for i, e in enumerate(f[-1 - n:-1])))


def symbol(text, seed=(1 << 64) - 1):
    """RAD's CSymbol64 of a lower-cased name; a resource type's name continues its class's."""
    v = seed
    for c in text.lower().encode():
        top, v = v >> 56, (v << 8) & ((1 << 64) - 1)
        for bit in range(8):
            if top >> bit & 1:
                v ^= (0x95AC9329AC4BC9B5 << (bit + 1)) & ((1 << 64) - 1)
        v ^= c
    return v


# A resource type is the symbol of its class name with the platform behind it.
T = {n: symbol(n + "Android") for n in (
    "CArchiveResource", "CScriptResource", "CScriptCR", "CPhysicsResource", "CGameLevelResource",
    "CGTextureResource", "CGMaterialResource", "CGShaderSetResource", "CActorDataResource")}
