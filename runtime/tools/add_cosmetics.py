"""Adds new picture cosmetics (tags, decals ...) to the PC's cosmetics.zip. quest_packs/build_textures.py then makes the Quest's
pack from the result, items included.

    python -I add_cosmetics.py --pack cosmetics.zip --items cosmetics/eml_tags.json --art <folder> --game <a rad15/win10 folder>
                               --texconv <Microsoft texconv.exe> --out new/cosmetics.zip

--items: [{"internal_name", "display_name", "description", "rarity", "source", "template", "art", "thumbnail"}], art and thumbnail
being PNG names below --art. Rarity is the game's word (superb, epic ...). An item copies its template, one of the game's own (cdn_catalog.h);
its pictures get the sizes, format and mips of the template's. An item the pack has already is replaced.
Made from the game's files: never commit or upload the output from here.
"""
import argparse
import hashlib
import json
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE / "quest_packs")]  # python -I leaves it out
from PIL import Image  # noqa: E402
from radstore import Store, symbol  # noqa: E402

TEX, GPU = symbol("CGTextureResourceWin10"), symbol("CGTextureResourceWin10GPU")
SPEC = symbol("evr_cdn_cosmetic")
ITEMS = (symbol("Win10", symbol("CR15NetRewardItemCR")), symbol("r14_glb_global_root"))
FORMATS = {77: "BC3_UNORM", 78: "BC3_UNORM_SRGB", 98: "BC7_UNORM", 99: "BC7_UNORM_SRGB"}
RARITIES = ("common", "fine", "superb", "epic", "legendary", "mythic", "story")


def templates(game):
    """{internal name: (thumbnail, texture)} of the game's own items"""
    d = game.read(ITEMS)
    n = struct.unpack_from("<Q", d, 40)[0]
    rows = [d[56 + 664 * i:][:664] for i in range(n)]
    return {r[40:104].split(b"\0")[0].decode(): (struct.unpack_from("<Q", r, 128)[0], struct.unpack_from("<Q", r, 320)[0]) for r in rows}


def cook(texconv, tmp, png, record, stock):
    """The picture as the game's own texture (record, stock) has it"""
    w, h, mips, layers, _, fmt = struct.unpack_from("<6I", record, 196)
    with Image.open(png) as im:
        if im.size != (w, h) or layers != 1 or fmt not in FORMATS:
            sys.exit(f"{png}: {im.size}, the game's own is {w}x{h}, format {fmt}, {layers} layers")
    srgb = ["-srgbi", "-srgbo"] if FORMATS[fmt].endswith("SRGB") else []
    subprocess.run([texconv, "-nologo", "-y", "-dx10", "-sepalpha", "-f", FORMATS[fmt], "-m", str(mips), *srgb, "-o", tmp, png],
                   check=True, stdout=subprocess.DEVNULL)
    out = (Path(tmp) / (Path(png).stem + ".dds")).read_bytes()
    if len(out) != len(stock) or out[:4] != b"DDS " or out[12:20] != stock[12:20] or out[128:132] != stock[128:132]:
        sys.exit(f"{png}: cooked to {len(out)} bytes, the game's own has {len(stock)}")
    return stock[:148] + out[148:]  # the game's own header


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("pack", "items", "art", "game", "texconv", "out"):
        ap.add_argument("--" + n, type=Path, required=True)
    a = ap.parse_args()
    items, game = json.loads(a.items.read_text(encoding="utf-8")), Store.open(a.game)
    stock = templates(game)
    with tempfile.TemporaryDirectory() as t:
        t = Path(t)
        with zipfile.ZipFile(a.pack) as z:
            z.extractall(t / "pack")
        mine = {i["internal_name"] for i in items}
        entries = [e for e in json.loads((t / "pack/evr_cdn.json").read_text(encoding="utf-8"))["entries"] if e["asset"] not in mine]
        for it in items:
            name = it["internal_name"]
            if name in stock or not name.startswith("rwd_") or it["rarity"] not in RARITIES:
                sys.exit(f"{name}: the game's own name, not rwd_..., or an unknown rarity")
            spec = {k: it[k] for k in ("template", "internal_name", "display_name", "description", "source")}
            if any(len(v.encode()) > 63 for v in spec.values()):
                sys.exit(f"{name}: a text is longer than the game's 63 bytes")
            spec["rarity"] = f"{symbol(it['rarity']):016x}"
            files = []
            for key, png, like, new in (("thumbnail", it["thumbnail"], stock[it["template"]][0], symbol(name + "_icon")),
                                        ("texture", it["art"], stock[it["template"]][1], symbol(name))):
                record = game.read((TEX, like))
                files += [(TEX, new, record), (GPU, new, cook(a.texconv, t, a.art / png, record, game.read((GPU, like))))]
                if (TEX, new) in game.rows:
                    sys.exit(f"{name}: the game has a texture of that name")
                spec[key] = f"{new:016x}"
            files.append((SPEC, symbol(name), json.dumps(spec).encode()))
            for n, (kind, sym, data) in enumerate(files):
                sha = hashlib.sha256(data).hexdigest()
                (t / "pack/files" / sha).write_bytes(data)
                entries.append({"id": f"{name.replace('_', '-')}/{n}", "kind": "cosmetic", "platform": "pc", "type": f"{kind:016x}",
                                "name": f"{sym:016x}", "sha256": sha, "size": len(data), "asset": name, "title": it["display_name"]})
            print(f"  {name}: {it['display_name']}")
        (t / "pack/evr_cdn.json").write_text(json.dumps({"schema": 1, "entries": entries}), encoding="utf-8")
        subprocess.run([sys.executable, "-I", HERE / "make_cdn_pack.py", "--atlas", t / "pack", "--platform", "pc", "--what", "cosmetics",
                        "--out", a.out, "--data", t / "pack/data"], check=True)


if __name__ == "__main__":
    main()
