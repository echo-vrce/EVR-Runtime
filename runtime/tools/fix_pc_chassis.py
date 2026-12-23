"""Puts right what the PC pack's Jack and Delta-13 have wrong on a live player, in place (sizes and all other data stay as they are):

 - the player's decal and number were painted over the whole suit: their texture places were a copy of the suit's own.
   Now they lie outside 0..1 and the materials no longer ask for them.
 - an emote was painted by the glass's picture places. Now by those of the game's own visor of that shape; other glass
   (strips on wrists and legs) shows none of it.

    python -I fix_pc_chassis.py --pack cosmetics.zip --game <a rad15/win10 folder> --out new/cosmetics.zip

Made from the game's files: never commit or upload the output from here.
"""
import argparse
import struct
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE / "quest_packs")]  # python -I leaves it out
import numpy as np  # noqa: E402
import zstandard  # noqa: E402
from build_chassis import CHASSIS, NO_DECAL, W, MeshList, archive_read, carried, check, material_switches, scene_entries  # noqa: E402
from radstore import Store, pack_manifest, symbol  # noqa: E402

SET = f"{symbol('evr_newcosmetics_chassis'):016x}"
MESH, GPU, MATERIAL = W["CGMeshListResource"], W["CGMeshListResource#GPU"], W["CGMaterialResource"]
VISOR = {"jack": (0xDAC6537A23236325, 1), "delta": (0xDAC6537A23226325, 10)}  # Series-11's, Series-10's: model, slot
OFF = {"customization.applydecal": 0, "customization.enablenumbers": 0}


def places(gpu, prim, mesh, i, meaning, number, value, rows=slice(None)):
    """Writes one vertex element of slot i into the GPU data"""
    s = mesh.slots[i]
    e = next(e for e in s["decl"] if e[0] == meaning and e[4] == number)
    check(e[6] == 0, "a vertex element in the second stream")
    at, = struct.unpack_from("<I", prim, mesh.a[2][0] + 0x150 * i + 0x128)
    n, stride = s["streams"][0].shape
    view = np.frombuffer(gpu, np.uint8, n * stride, at).reshape(n, stride)
    view[rows, e[1]:e[1] + e[5]] = np.frombuffer(np.ascontiguousarray(value).tobytes(), np.uint8).reshape(-1, e[5])


def draws(store, name, mesh, i):
    """[(material, the vertices it draws)] of slot i"""
    own = {r for t, r in archive_read(store.read((W["CArchiveResource"], name)))[0] if t == MATERIAL} | {name}
    entries, s = scene_entries(store.read((W["CGSceneResource"], name)), own)[1], mesh.slots[i]
    for d in s["draws"]:
        f = struct.unpack("<28I", d)
        yield entries[f[11]][1], np.unique(s["tris"][f[19] // 3:(f[19] + f[20]) // 3])


def fixed(pack, game):
    """{resource: its new bytes}"""
    out = {}
    for key, c in CHASSIS.items():
        like, slot = VISOR[key]
        own = MeshList(game.read((MESH, like)), game.read((GPU, like)))
        own = own.get(slot, 0), own.slots[slot]["tris"], own.get(slot, 4, 1).astype(np.float64)
        for name in (c["third"], c["first"], c["booster"]):
            prim, gpu = pack.read((MESH, name)), bytearray(pack.read((GPU, name)))
            mesh, bodies, glasses = MeshList(prim, bytes(gpu)), 0, 0
            for i in range(len(mesh.slots)):
                for mat, v in draws(pack, name, mesh, i):
                    if (MATERIAL, mat) not in pack.rows or len(v) < 4:
                        continue
                    b = pack.read((MATERIAL, mat))
                    if struct.pack("<Q", symbol("emissive_emote_map")) in b:
                        p = mesh.get(i, 0)[v]
                        glass = p[:, 1].min() > 1.6 and p[:, 1].max() > 1.8 and p[:, 2].min() < 0  # the visor itself
                        uv = carried(p, *own) if glass else np.full((len(v), 2), NO_DECAL)
                        places(gpu, prim, mesh, i, 4, 1, uv.astype("<f4"), v)
                        if glass:  # the rest as Series-11's visor has it, whose glass material both use
                            for number, colour in enumerate(((255, 0, 0, 255), (255, 255, 255, 255))):
                                places(gpu, prim, mesh, i, 1, number, np.tile(np.array(colour, np.uint8), (len(v), 1)), v)
                            places(gpu, prim, mesh, i, 4, 4, np.round(mesh.get(i, 4)[v] % 1 * 65535).astype("<u2"), v)
                        glasses += glass
                    elif struct.pack("<Q", symbol("customization.applydecal")) in b:
                        out[MATERIAL, mat] = material_switches(b, OFF)
                        number = 1 if name == c["booster"] else 2
                        places(gpu, prim, mesh, i, 4, number, np.full((len(v), 2), NO_DECAL, "<f4"), v)
                        bodies += 1
            check(bodies and (glasses or name != c["third"]), f"{key}: nothing to put right in {name:016x}")
            out[GPU, name] = bytes(gpu)
            print(f"  {key} {name:016x}: {bodies} suit parts, {glasses} visors")
    return out


def rewritten(store, package, new):
    """(manifest, package) with these resources exchanged for others of the same size"""
    m, data = bytearray(store.raw), bytearray()
    by, first = {}, 0xC0 + 72 * len(store.rows)
    for k, b in new.items():
        check(len(b) == store.rows[k].size, "a resource of another size")
        by.setdefault(store.rows[k].frame, []).append(k)
    for i, (pk, at, packed, size) in enumerate(store.frames):
        raw = package[at:at + packed]
        if i in by:
            whole = bytearray(store.frame(i))
            for k in by[i]:
                r = store.rows[k]
                whole[r.offset:r.offset + r.size] = new[k]
            how = zstandard.ZstdCompressionParameters.from_level(19, window_log=19, source_size=len(whole))  # the game's own never look further back
            raw = zstandard.ZstdCompressor(compression_params=how).compress(bytes(whole))
        if (pk, at, packed, size) != (0, 0, 0, 0):
            struct.pack_into("<4I", m, first + 16 * i, pk, len(data), len(raw), size)
        data += raw
    return pack_manifest(bytes(m)), bytes(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("pack", "game", "out"):
        ap.add_argument("--" + n, type=Path, required=True)
    a = ap.parse_args()
    import tempfile
    man, pkg = f"data/rad15/win10/manifests/{SET}", f"data/rad15/win10/packages/{SET}_0"
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as t, zipfile.ZipFile(a.pack) as z:
        t = Path(t)
        for n in (man, pkg):
            z.extract(n, t / "old")
        old = Store.open(t / "old/data/rad15/win10", SET)
        new = fixed(old, Store.open(a.game))
        files = dict(zip((man, pkg), rewritten(old, (t / "old" / pkg).read_bytes(), new)))
        for n, b in files.items():
            p = t / "new" / n
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b)
        back = Store.open(t / "new/data/rad15/win10", SET)
        check(set(back.rows) == set(old.rows), "the written set lists other resources")
        check(all(back.read(k) == new.get(k, d) for k, d in old.read_many(old.rows)), "the written set reads back differently")
        a.out.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(a.out, "w") as o:
            for i in z.infolist():
                o.writestr(i, files.get(i.filename) or z.read(i), compress_type=i.compress_type)
        print(f"{len(new)} of {len(old.rows)} resources changed, the rest reads back the same: {a.out}")


if __name__ == "__main__":
    main()
