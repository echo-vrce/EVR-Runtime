"""Cooks the Quest's posters.zip, posters-xmas.zip and cosmetics.zip from the PC's: same pictures, in the format, sizes and
mips the Quest's own texture has, so its descriptor stays as it is and only the picture is replaced.

    python -I build_textures.py --work <work> --pc <folder with posters.zip, posters-xmas.zip> --cosmetics cosmetics.zip
                                --astcenc astcenc.exe --frost frost.png --out <folder>
                                [--models <folder>]

A layer the PC shows as the Quest already does keeps the Quest's own bytes. A texture of ours that the game never had (the
lobby poster, evr_lobby_poster) gets a record of its own. Its copy for the Christmas lobby is made here, with --frost: on PC
the lobby itself lays the frost over the main board, on the Quest it has to be in the picture. Other entries without a Quest resource are listed.
New items in the PC's cosmetics.zip (add_cosmetics.py) go in as they are, their pictures as new textures.
The names cosmetics.zip gives the game's own items are the same on the Quest. --models: what build_chassis.py wrote, the light
chassis and boosters, which go into cosmetics.zip.
Made from the game's files: never commit or upload the output from here.
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
import numpy as np  # noqa: E402
import texture2ddecoder  # noqa: E402
from PIL import Image  # noqa: E402
from radstore import ANDROID, Store, symbol  # noqa: E402

PC_GPU = "beac1969cb7b8861"
STOCK_FIX = f"{symbol('evr_cdn_stock_fix'):016x}"  # a new name for one of the game's own items
SPEC = f"{symbol('evr_cdn_cosmetic'):016x}"  # a new item
TEX, GPU = symbol("CGTextureResourceAndroid"), symbol("CGTextureResourceAndroidGPU")
LOBBY_POSTER = symbol("evr_lobby_poster")
FORMATS = {74: (4, "-cs"), 88: (8, "-cs")}  # a Quest texture's format number: ASTC block size, sRGB
SAME = 20  # RMS difference (0-255) up to which two layers are the same picture (measured: 11 at most, or 42 and up)


def descriptor(d):
    """(width, height, mips, layers, ASTC block, colour profile) of a Quest texture's 248-byte record"""
    one, w, h, mips, layers, zero, fmt = struct.unpack_from("<7I", d, 192)
    if len(d) != 248 or one != 1 or zero != 0 or fmt not in FORMATS:
        raise ValueError("a texture record this script does not know")
    return w, h, mips, layers, *FORMATS[fmt]


def new_descriptor(w, h, mips, size, fmt=88):
    """A Quest texture record as the game's own single pictures have it: one layer, ASTC 8x8 (88) or 4x4 (74), sRGB"""
    return b"\xff" * 192 + struct.pack("<14I", 1, w, h, mips, 1, 0, fmt, 1, 0, 0, w, h, mips, size)


def mip_sizes(w, h, mips, block, unit=16):
    return [-(-max(1, w >> m) // block) * -(-max(1, h >> m) // block) * unit for m in range(mips)]


def pc_layers(dds):
    """[[RGBA image per mip] per layer] of a PC texture: BC1, BC3, BC7 or plain BGRA with a DX10 header"""
    if dds[:4] != b"DDS " or dds[84:88] != b"DX10":
        raise ValueError("not a DX10 DDS")
    h, w = struct.unpack_from("<2I", dds, 12)
    mips = max(1, struct.unpack_from("<I", dds, 28)[0])
    fmt, _, _, layers, _ = struct.unpack_from("<5I", dds, 128)
    at, out = 148, []
    for _ in range(max(1, layers)):
        mine = []
        for m in range(mips):
            mw, mh = max(1, w >> m), max(1, h >> m)
            if fmt in (87, 91):
                size, get = mw * mh * 4, lambda b, *_: b
            elif fmt in (71, 72):
                size, get = mip_sizes(mw, mh, 1, 4, 8)[0], texture2ddecoder.decode_bc1
            elif fmt in (77, 78):
                size, get = mip_sizes(mw, mh, 1, 4)[0], texture2ddecoder.decode_bc3
            elif fmt in (98, 99):
                size, get = mip_sizes(mw, mh, 1, 4)[0], texture2ddecoder.decode_bc7
            else:
                raise ValueError(f"DXGI format {fmt}")
            raw = dds[at:at + size]
            at += size
            mine.append((raw, mw, mh, get))
        out.append(mine)
    if at != len(dds):
        raise ValueError("the DDS size does not add up")
    return [[lambda t=t: Image.frombytes("RGBA", t[1:3], t[3](*t[:3]), "raw", "BGRA") for t in mine] for mine in out]


def astc_image(raw, w, h, block):
    return Image.frombytes("RGBA", (w, h), texture2ddecoder.decode_astc(raw, w, h, block, block), "raw", "BGRA")


def rms(a, b):
    x, y = (np.asarray(i.convert("RGB"), np.float32) for i in (a, b))
    return float(np.sqrt(np.mean((x - y) ** 2)))


def frosted(image, frost):
    """`frost` screened over the picture, as dev/xmtools/xmasfrost.py does for the PC's posters"""
    p, f = (np.asarray(i.convert("RGB"), np.float32) / 255 for i in (image, frost.convert("RGB").resize(image.size, Image.LANCZOS)))
    out = Image.fromarray((255 * (1 - (1 - p) * (1 - f)) + 0.5).astype(np.uint8)).convert("RGBA")
    out.putalpha(image.getchannel("A"))
    return out


class Cooker:
    def __init__(self, exe, tmp):
        self.exe, self.tmp, self.n = exe, tmp, 0
        self.pool = ThreadPoolExecutor(max(1, min(6, (os.cpu_count() or 4) // 2)))

    def encode(self, image, block, profile):
        self.n += 1
        src, dst = self.tmp / f"{self.n}.tga", self.tmp / f"{self.n}.astc"

        def run():
            image().save(src)
            subprocess.run([self.exe, profile, src, dst, f"{block}x{block}", "-thorough", "-silent", "-j", "2"], check=True)
            out = dst.read_bytes()[16:]
            src.unlink()
            dst.unlink()
            return out
        return self.pool.submit(run)

    def new_texture(self, dds, frost=None):
        """(record, picture data) of a texture the Quest does not have: one layer, all mips; a picture of at
        most 128 pixels is sharper (ASTC 4x4) and has one mip, as the game's later thumbnails"""
        pc = pc_layers(dds)
        if len(pc) != 1:
            raise ValueError("a new texture has one layer")
        first = pc[0][0]()
        if frost is not None:
            first = frosted(first, frost)
        w, h = first.size
        block, fmt, mips = (4, 74, 1) if max(w, h) <= 128 else (8, 88, max(w, h).bit_length())
        done = [self.encode(lambda m=m: first.resize((max(1, w >> m), max(1, h >> m)), Image.BOX), block, "-cs")
                for m in range(mips)]
        data = b"".join(f.result() for f in done)
        if len(data) != sum(mip_sizes(w, h, mips, block)):
            raise ValueError("the cooked texture has another size")
        print(f"  new: {w}x{h}, {mips} mips, ASTC {block}x{block}, error {rms(first, astc_image(data[:mip_sizes(w, h, 1, block)[0]], w, h, block)):.1f}")
        return new_descriptor(w, h, mips, len(data), fmt), data

    def texture(self, name, base, dds, keep_stock=True):
        """The new picture data for the Quest texture `name`, or None when it equals the stock one."""
        w, h, mips, layers, block, profile = descriptor(base.read((TEX, name)))
        stock, sizes = base.read((GPU, name)), mip_sizes(w, h, mips, block)
        if len(stock) != sum(sizes) * layers:
            raise ValueError("the Quest texture's size does not add up")
        pc = pc_layers(dds)
        if len(pc) != layers:
            raise ValueError(f"{name:016x}: {len(pc)} layers on PC, {layers} on the Quest")
        parts, notes = [], []
        for n, mine in enumerate(pc):
            own = stock[n * sum(sizes):(n + 1) * sum(sizes)]
            first = mine[0]()
            if first.size != (w, h):
                raise ValueError(f"{name:016x}: {first.size} on PC, {w}x{h} on the Quest")
            m = min(mips - 1, max(0, w.bit_length() - 10))  # compared at 512 pixels wide
            small = first.resize((w >> m, h >> m), Image.BOX)
            apart = rms(small, astc_image(own[sum(sizes[:m]):][:sizes[m]], w >> m, h >> m, block))
            notes.append(round(apart))
            if keep_stock and apart <= SAME:
                parts.append(own)
                continue
            get = [mine[i] if i < len(mine) else
                   (lambda i=i, f=first: f.resize((max(1, w >> i), max(1, h >> i)), Image.BOX)) for i in range(mips)]
            parts.append([self.encode(g, block, profile) for g in get])
        done = b"".join(p if isinstance(p, bytes) else b"".join(f.result() for f in p) for p in parts)
        if len(done) != len(stock):
            raise ValueError("the cooked texture has another size")
        worst = max(rms(mine[0](), astc_image(done[n * sum(sizes):][:sizes[0]], w, h, block)) for n, mine in enumerate(pc)
                    if not isinstance(parts[n], bytes)) if any(not isinstance(p, bytes) for p in parts) else 0
        print(f"  {name:016x} {w}x{h}, {mips} mips, {layers} layers, ASTC {block}x{block}: difference to the stock "
              f"layers {notes}, cooked {sum(not isinstance(p, bytes) for p in parts)}, worst cooked error {worst:.1f}",
              flush=True)
        return None if done == stock else done


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("work", "pc", "cosmetics", "astcenc", "out"):
        ap.add_argument("--" + n, type=Path, required=True)
    ap.add_argument("--frost", type=Path, required=True, help="the Christmas screen's overlay, texture 78e6a545b690b943, as a picture")
    ap.add_argument("--models", type=Path, help="build_chassis.py's --out, for cosmetics.zip")
    ap.add_argument("--only", help="make this zip alone")
    a = ap.parse_args()
    base = Store.open(a.work / "base" / ANDROID)
    tmp = a.work / "textures"
    tmp.mkdir(exist_ok=True)
    cook = Cooker(a.astcenc, tmp)
    a.out.mkdir(parents=True, exist_ok=True)
    for zname, src, what in (("posters.zip", a.pc / "posters.zip", "posters"),
                             ("posters-xmas.zip", a.pc / "posters-xmas.zip", "posters"),
                             ("cosmetics.zip", a.cosmetics, "cosmetics")):
        if a.only not in (None, zname):
            continue
        print(zname)
        pack = tmp / zname[:-4]
        (pack / "files").mkdir(parents=True)
        entries, missing = [], []

        def put(e, kind, new, suffix):
            sha = hashlib.sha256(new).hexdigest()
            (pack / "files" / sha).write_bytes(new)
            entries.append({"id": e["id"].replace("-pc/", "-quest/") + suffix, "kind": e["kind"], "platform": "quest",
                            "type": f"{kind:016x}", "name": e["name"], "sha256": sha, "size": len(new),
                            **({"when": e["when"]} if e.get("when") else {}),
                            "asset": e["asset"].replace("-pc", "-quest"), "title": e["title"].replace("(pc)", "(Quest)")})

        with zipfile.ZipFile(src) as z:
            listed = json.loads(z.read("evr_cdn.json"))["entries"]
            items = {e["asset"] for e in listed if e["type"] == SPEC}
            for e in listed:
                name = int(e["name"], 16)
                if e["type"] in (STOCK_FIX, SPEC):
                    new = z.read("files/" + e["sha256"])
                    if hashlib.sha256(new).hexdigest() != e["sha256"]:
                        sys.exit(f"{src}: {e['id']} does not match its hash")
                    put(e, int(e["type"], 16), new, "")
                    continue
                if e["type"] != PC_GPU:
                    continue  # descriptors stay the Quest's own
                own = (GPU, name) not in base.rows
                if own and name != LOBBY_POSTER and e["asset"] not in items:
                    missing.append(e["name"] + " " + e["title"])
                    continue
                data = z.read("files/" + e["sha256"])
                if hashlib.sha256(data).hexdigest() != e["sha256"]:
                    sys.exit(f"{src}: {e['id']} does not match its hash")
                if own:
                    record, new = cook.new_texture(data)
                    parts = [(TEX, record, "/record"), (GPU, new, "")]
                else:
                    new = cook.texture(name, base, data, keep_stock=not e.get("when"))  # frost is a small difference
                    if new is None:
                        print(f"  {e['name']}: the same on the Quest already")
                        continue
                    parts = [(GPU, new, "")]
                for kind, new, suffix in parts:
                    put(e, kind, new, suffix)
        if zname == "posters-xmas.zip":
            with zipfile.ZipFile(a.pc / "posters.zip") as z:
                plain = [e for e in json.loads(z.read("evr_cdn.json"))["entries"]
                         if e["type"] == PC_GPU and int(e["name"], 16) == LOBBY_POSTER and not e.get("when")]
                if len(plain) != 1:
                    sys.exit("posters.zip has no lobby poster to put the frost on")
                data = z.read("files/" + plain[0]["sha256"])
            if hashlib.sha256(data).hexdigest() != plain[0]["sha256"]:
                sys.exit("the lobby poster does not match its hash")
            record, new = cook.new_texture(data, Image.open(a.frost))
            e = dict(plain[0], id="xmas-frost/lobby-poster", when="christmas_lobby", asset="xmas-frost-posters",
                     title="Lobby poster with the Christmas frost (Christmas lobby only)")
            put(e, TEX, record, "/record")
            put(e, GPU, new, "")
        if missing:
            print("  no such texture on the Quest:", "; ".join(missing))
        (pack / "evr_cdn.json").write_text(json.dumps({"schema": 1, "entries": entries}), encoding="utf-8")
        models = ["--data", a.models] if a.models and what == "cosmetics" else []
        subprocess.run([sys.executable, "-I", Path(__file__).resolve().parents[1] / "make_cdn_pack.py", "--atlas", pack,
                        "--platform", "quest", "--what", what, "--out", a.out / zname, *models], check=True)
        shutil.rmtree(pack)
    tmp.rmdir()


if __name__ == "__main__":
    main()
