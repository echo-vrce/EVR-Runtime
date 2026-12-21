"""Makes a posters or cosmetics pack for cdn.readyatdusk.com (runtime/src/cdn/cdn_pack.h).

    python -I make_cdn_pack.py --atlas <plugins/cdn> --platform pc --what posters   --out posters.zip
    python -I make_cdn_pack.py --atlas <plugins/cdn> --platform pc --what cosmetics --out cosmetics.zip [--data <folder>]

--atlas: a folder of the old Atlas CDN's cache (index.signed.json and files/<sha256>), or any folder with an
         evr_cdn.json of the same entries. posters: the lobby poster and the stock posters' fixes; cosmetics: the rest.
--data:  also put in the package sets below <folder>/rad15/<win10|android> (models), e.g. a release's data folder.

Prints the pack's sha256. The same input always gives the same bytes. Game-derived: never commit a pack.
"""
import argparse
import hashlib
import json
import re
import sys
import zipfile
from pathlib import Path


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--atlas", type=Path, required=True)
    ap.add_argument("--platform", choices=["pc", "quest"], required=True)
    ap.add_argument("--what", choices=["posters", "cosmetics"], required=True)
    ap.add_argument("--data", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args()

    signed = a.atlas / "index.signed.json"
    if signed.is_file():
        index = json.loads(json.loads(signed.read_text(encoding="utf-8"))["index"])
    else:
        index = json.loads((a.atlas / "evr_cdn.json").read_text(encoding="utf-8"))

    def is_poster(e):
        return e["kind"] == "poster" or "poster" in e.get("asset", "")

    entries = [e for e in index["entries"] if e.get("platform", a.platform) == a.platform
               and is_poster(e) == (a.what == "posters")]
    members = {}
    for e in entries:
        data = (a.atlas / "files" / e["sha256"]).read_bytes()
        if len(data) != e["size"] or hashlib.sha256(data).hexdigest() != e["sha256"]:
            sys.exit(f"{e['id']}: its file does not match the index")
        members[f"files/{e['sha256']}"] = data
    if a.data:
        plat = "win10" if a.platform == "pc" else "android"
        for f in sorted((a.data / "rad15" / plat).rglob("*")):
            rel = f.relative_to(a.data).as_posix()
            if f.is_file():
                if not re.fullmatch(rf"rad15/{plat}/(manifests/[0-9a-f]{{16}}|packages/[0-9a-f]{{16}}_\d{{1,4}})", rel):
                    sys.exit(f"{rel} is not a package set file")
                members[f"data/{rel}"] = f.read_bytes()
    if not members:
        sys.exit("nothing to pack")
    # Schema 2 when an entry has "when" (cdn_index.h, runtime 0.10.8 on): older runtimes refuse such a pack whole
    # instead of serving its Christmas-lobby-only textures everywhere.
    schema = 2 if any(e.get("when") for e in entries) else 1
    members["evr_cdn.json"] = json.dumps({"schema": schema, "entries": entries}, indent=1).encode() + b"\n"

    a.out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(a.out, "w") as z:
        for name in sorted(members):
            zi = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            zi.create_system = 0
            packed = name.startswith("data/") and "/packages/" in name  # already compressed
            zi.compress_type = zipfile.ZIP_STORED if packed else zipfile.ZIP_DEFLATED
            z.writestr(zi, members[name])
    digest = hashlib.sha256(a.out.read_bytes()).hexdigest()
    print(f"{a.out}: {len(entries)} entries, {len(members)} files, {a.out.stat().st_size} bytes\nsha256 {digest}")


if __name__ == "__main__":
    main()
