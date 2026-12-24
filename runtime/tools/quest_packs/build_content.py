"""Builds content-combat.zip and content-xmas.zip from the work folder of prepare.py.

    python -I build_content.py --work <work> --out <folder> --slim <slim.cpp, built> [--version 2026.12.21]

Each pack is what docs/QUEST-PARITY.md section 5 says: pack.json, one manifest with only the pack's own resources in
package 1 (merged over the installed one, stock_packages = 1), its scripts and side files. The Christmas pack has a second
manifest that is only merged when combat is in use too (pack.json "with"). The same input gives the same bytes.
Made from the game's files: never commit or upload the output from here.
"""
import argparse
import collections
import hashlib
import json
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
import blocks  # noqa: E402
import slim  # noqa: E402
import zstandard  # noqa: E402
from combat_sound import BANK, BANK_FILE  # noqa: E402
from quest_sets import LIBDIR, PHYSICS, Sets  # noqa: E402
from xmas_fix import MESH_GPU, MODEL, MODEL_GPU, Lobby  # noqa: E402
from radstore import ANDROID, FRAME_TARGET, MAIN, XMAS, build_manifest, pack_manifest, sha256_file  # noqa: E402

DATA = "data/rad15/android"
SEASON = {"from": "12-01", "to": "01-07"}  # chosen here: the PC build has no dates to copy


class PackageWriter:
    """Writes package 1 of a pack: whole frames copied as they are where the pack wants all of a frame, else its
    resources packed anew."""

    def __init__(self, path):
        self.f, self.at, self.frames, self.rows = open(path, "wb"), 0, [], []

    def frame(self, packed, size):
        self.f.write(packed)
        self.frames.append((1, self.at, len(packed), size))
        self.at += len(packed)
        if self.at >= 1 << 32:
            raise ValueError("a package over 4 GB")
        return len(self.frames) - 1

    def add(self, store, keys, replace=()):
        """`replace`: {row: new bytes}"""
        by = collections.defaultdict(list)
        for k in keys:
            by[store.rows[k].frame].append(k)
        wanted, loose = set(keys), []
        inside = collections.defaultdict(list)
        for k, r in store.rows.items():
            if r.frame in by:
                inside[r.frame].append(k)
        for i in sorted(by, key=lambda i: store.frames[i][:2]):
            if all(k in wanted and k not in replace for k in inside[i]):
                pk, off, packed, size = store.frames[i]
                n = self.frame(store.maps[pk][off:off + packed], size)
                self.rows += [store.rows[k]._replace(frame=n) for k in by[i]]
            else:
                loose += by[i]
        z = zstandard.ZstdCompressor(level=19)
        cur, buf = [], bytearray()

        def flush():
            if cur:
                n = self.frame(z.compress(bytes(buf)), len(buf))
                self.rows.extend(r._replace(frame=n) for r in cur)
                cur.clear()
                buf.clear()

        for k in sorted(loose, key=lambda k: (store.rows[k].frame, store.rows[k].offset)):
            r = store.rows[k]
            data = replace[k] if k in replace else store.read(k)
            r = r._replace(size=len(data))
            if cur and len(buf) + len(data) + 64 > FRAME_TARGET:
                flush()
            buf += bytes(-len(buf) % max(r.align, 16))
            cur.append(r._replace(offset=len(buf)))
            buf += data
        flush()

    def close(self):
        self.f.close()
        signed = lambda v: v - (1 << 64) if v >> 63 else v  # noqa: E731
        self.rows.sort(key=lambda r: (signed(r.type), signed(r.name)))
        if len({r[:2] for r in self.rows}) != len(self.rows):
            raise ValueError("a resource twice")
        return pack_manifest(build_manifest(self.rows, self.frames + [(0, 0, 0, 0), (1, self.at, 0, 0), (0, 0, 0, 0)], 2))


def write_zip(out, pack, files):
    """files: {path in the pack: Path or bytes}. Packages are stored (already compressed), the rest deflated."""
    listed = {}
    for name, src in sorted(files.items()):
        listed[name] = ({"sha256": hashlib.sha256(src).hexdigest(), "size": len(src)} if isinstance(src, bytes)
                        else {"sha256": sha256_file(src), "size": src.stat().st_size})
    files = dict(files, **{"pack.json": json.dumps(dict(pack, files=listed), indent=1).encode() + b"\n"})
    with zipfile.ZipFile(out, "w") as z:
        for name in sorted(files, key=lambda n: (n != "pack.json", n)):
            zi = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            zi.create_system = 0
            src = files[name]
            zi.compress_type = zipfile.ZIP_STORED if "/packages/" in name else zipfile.ZIP_DEFLATED
            zi.file_size = len(src) if isinstance(src, bytes) else src.stat().st_size
            with z.open(zi, "w") as o:
                if isinstance(src, bytes):
                    o.write(src)
                else:
                    with open(src, "rb") as f:
                        while b := f.read(1 << 22):
                            o.write(b)
    print(f"{out}: {len(files)} files, {out.stat().st_size} bytes\nsha256 {sha256_file(out)}", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--version", default="2026.12.21")
    ap.add_argument("--only", choices=("combat", "xmas"), help="build one of the two")
    ap.add_argument("--slim", type=Path, help="the program made of slim.cpp; without it the models keep every triangle")
    a = ap.parse_args()
    s = Sets(a.work)
    a.out.mkdir(parents=True, exist_ok=True)
    tmp = a.work / "build"
    tmp.mkdir(exist_ok=True)
    base = {MAIN: hashlib.sha256((a.work / "base" / ANDROID / "manifests" / MAIN).read_bytes()).hexdigest()}
    combat, xmas, _ = s.scripts()
    afk = a.work / "addon" / "afk"

    def package(name, tag, *adds):
        w = PackageWriter(tmp / f"{tag}_{name}_1")
        for add in adds:
            w.add(*add)
        return {f"{DATA}/manifests/{name}": w.close(), f"{DATA}/packages/{name}_1": tmp / f"{tag}_{name}_1"}

    def slimmer(read, keys):
        if a.slim is None:
            return {}
        halves = {MODEL: MODEL_GPU, slim.LIST: slim.LIST_GPU}
        # Both halves have to come from the same pack in every mix of packs.
        names = sorted((k[0] == MODEL, k[1]) for k in keys if k[0] in halves and not {k, (halves[k[0]], k[1])} & s.B
                       and (halves[k[0]], k[1]) in keys and (k in s.X) == ((halves[k[0]], k[1]) in s.X))
        rows, said, refused = slim.slimmed(read, names, a.slim)
        print(f"{len(said)} of {len(names)} models: {sum(r[1] for r in said)} -> {sum(r[2] for r in said)} triangles, {refused} draws stay "
              "because they would look different", flush=True)
        return rows

    combat_slim = slimmer(s.addon.read, s.C)
    if a.only != "xmas":
        native = a.work / "combat"  # combat_libs.py, combat_sound.py
        sound = native / BANK_FILE
        if not (native / "libvrapi.so").exists() or not sound.exists():
            sys.exit("run combat_libs.py and combat_sound.py first")
        files = package(MAIN, "combat", (s.addon, s.C, {BANK: sound.read_bytes(), **combat_slim}))
        files |= {f"{LIBDIR}/lib{h:016x}.so": s.working[h] for h in combat}
        files |= {f"afk/{n}": afk / n for n in ("decals.bin", "sprites.bin")}
        files |= {f"{LIBDIR}/{p.name}": p for p in native.glob("lib*.so")} | {f"afk/{p.name}": p for p in (native / "afk").iterdir()}
        write_zip(a.out / "content-combat.zip", {"format": 1, "id": "combat", "version": a.version, "order": 10,
                                                 "base_manifest_sha256": base, "season": None}, files)

    if a.only != "combat":
        walled, _ = s.walled_physics()
        corrected, open_wall = s.corrected()
        keys = s.X - s.wing - s.dropped
        thin = slimmer(lambda k: corrected.get(k) or s.xmas.read(k), keys)
        now = lambda k: thin.get(k) or corrected.get(k) or s.christmas(k)  # noqa: E731
        cut = blocks.cut(now, Lobby(now), keys)
        print(f"{len(cut)} large models cut into blocks", flush=True)
        thin |= cut
        files = package(MAIN, "xmas", (s.xmas, keys, {PHYSICS: walled, **corrected, **thin}), (s.addon, set(s.need()), combat_slim))
        files |= package(XMAS, "xmas", (s.xmas, s.wing | {PHYSICS, MESH_GPU}, {MESH_GPU: open_wall}))
        files |= {f"{LIBDIR}/lib{h:016x}.so": s.working[h] for h in xmas}
        files["afk/season.xmas"] = afk / "season.xmas"
        write_zip(a.out / "content-xmas.zip", {"format": 1, "id": "xmas", "version": a.version, "order": 20,
                                               "base_manifest_sha256": base, "season": SEASON,
                                               "with": {"combat": [XMAS]}}, files)
    for p in tmp.iterdir():
        p.unlink()
    tmp.rmdir()


if __name__ == "__main__":
    main()
