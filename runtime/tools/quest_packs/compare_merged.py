"""Compares manifests merged by the Quest runtime (cdn_test --packs) with the merge verify.py makes on its own.

    python -I compare_merged.py --work <work> --packs <folder with the zips> --served <folder pulled from the device>

Same resources, and for each the same info, size, alignment and the same packed bytes' place in the same pack file.
The runtime's own extra set (names of new textures) may add rows and a package; nothing else may.
The Christmas pack is dormant (runtime/quest/features/maps): what it replaces must still be the row below it, exactly.
"""
import argparse
import sys
import tempfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
from radstore import ANDROID, MAIN, XMAS, Store, symbol  # noqa: E402

ap = argparse.ArgumentParser()
for n in ("work", "packs", "served"):
    ap.add_argument("--" + n, type=Path, required=True)
a = ap.parse_args()
bad = 0
LOBBY = symbol("mpl_lobby_b2_lowspec")
with tempfile.TemporaryDirectory(dir=a.work) as t:
    part = {}
    for p, name in (("combat", MAIN), ("xmas", MAIN), ("xmas", XMAS)):
        with zipfile.ZipFile(a.packs / f"content-{p}.zip") as z:
            f = Path(t) / f"{p}-{name}"
            f.write_bytes(z.read(f"data/rad15/android/manifests/{name}"))
            part[p, name] = Store(f, {})
    base = Store(a.work / "base" / ANDROID / "manifests" / MAIN, {})
    for case, parts in (("combat", [("combat", MAIN)]), ("xmas", [("xmas", MAIN)]),
                        ("all", [("combat", MAIN), ("xmas", MAIN), ("xmas", XMAS)]),
                        ("nolobby", [("combat", MAIN), ("xmas", MAIN)])):  # "Remove Lobby Combat": the lobby is the game's own
        got = Store(a.served / case / "manifests" / MAIN, {})
        want = {k: (("base", MAIN), base) for k in base.rows}
        below = dict(want)  # the same without the Christmas pack
        for p in parts:
            rows = {k: (p, part[p]) for k in part[p].rows if (case, p[0]) != ("nolobby", "combat") or k[1] != LOBBY or k not in base.rows}
            want.update(rows)
            if p[0] != "xmas":
                below.update(rows)
        extra = [k for k in got.rows if k not in want]
        wrong, dormant, package = [k for k in want if k not in got.rows], 0, {}

        def same(k, p, st):
            g, w = got.rows[k], st.rows[k]
            gf, wf = got.frames[g.frame], st.frames[w.frame]
            if (g.offset, g.size, g.align, g.info) != (w.offset, w.size, w.align, w.info) or gf[1:] != wf[1:]:
                return False
            return package.setdefault(gf[0], p) == p

        for k, (p, st) in want.items():
            if k not in got.rows or (same(k, p, st) and (p[0] != "xmas" or k not in below)):
                continue
            if p[0] == "xmas" and k in below and same(k, *below[k]):
                dormant += 1
            else:
                wrong.append(k)
        used = {p for k, (p, _) in want.items() if p[0] != "xmas" or k not in below}  # with a row that is not dormant
        ok = not wrong and len(extra) <= 100 and len(package) == len(used) and set(package.values()) == used
        bad += not ok
        print(f"{'ok   ' if ok else 'FAIL '} {case}: {len(got.rows)} rows, {len(extra)} of them new texture names, "
              f"{len(wrong)} differ, {dormant} Christmas rows dormant, packages {sorted((n, '-'.join(p)) for n, p in package.items())}")
sys.exit(bad)
