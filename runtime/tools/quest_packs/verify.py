"""Checks the built packs against the working add-on and against pack.json. Exit code 0 only when everything holds.

    python -I verify.py --work <work of prepare.py> --packs <folder with the zips> [--pc-scripts <win10/scripts folder>]

1. every file in pack.json is there with that size and sha256, and nothing else is in the zip;
2. each pack is merged over the stock manifest by the rules of runtime/src/combat/manifest_merge.h: combat alone, xmas alone,
   both; every resource is then read through the merged manifest and compared with the working add-on's bytes;
3. for each of the three, nothing a changed or new resource names is missing, neither a resource nor a script;
4. the Christmas lobby holds together: xmas_check.py (no stock piece inside a Christmas one, nothing that vanishes, ...);
5. the texture packs: every entry's hash, and its size is the size of the Quest's own texture; a texture the Quest does not
   have comes with a record of its own that says that size.
The one departure from manifest_merge.h: the Quest's stock manifest has one end record and no zero record, so the merged
one keeps the stock records in place and adds each package's records and end record behind them, as the add-on does.
"""
import argparse
import collections
import hashlib
import json
import os
import re
import shutil
import struct
import sys
import zipfile
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
import slim  # noqa: E402
import xmas_check  # noqa: E402
from combat_sound import BANK, BANK_FILE  # noqa: E402
from combat_libs import KIT_R15, MODULES, TEST_R15  # noqa: E402
from quest_sets import ARCHIVE, HUB, PHYSICS, POSTERS, WING, Sets, libs, scan  # noqa: E402
from xmas_fix import MESH_GPU, MODEL, MODEL_GPU  # noqa: E402
from radstore import ANDROID, MAIN, XMAS, Store, build_manifest, pack_manifest, sha256_file, symbol  # noqa: E402

DATA = "data/rad15/android"
failures = []


def check(ok, text):
    print(("ok    " if ok else "FAIL  ") + text, flush=True)
    if not ok:
        failures.append(text)


def unpack_checked(zp, out):
    """Unpacks a pack after checking it against its pack.json."""
    with zipfile.ZipFile(zp) as z:
        pack = json.loads(z.read("pack.json"))
        names = [i.filename for i in z.infolist()]
        ok = sorted(names) == sorted(["pack.json", *pack["files"]])
        ok &= all(re.fullmatch(r"(data/rad15/android/(manifests/[0-9a-f]{16}|packages/[0-9a-f]{16}_\d+)"
                               r"|lib/arm64-v8a/lib([0-9a-f]{16}|vrapi)\.so|afk/[a-z0-9_.]+)", n) for n in pack["files"])
        if not ok:
            check(False, f"{zp.name}: its files are the ones pack.json lists")
            return pack
        for n in names:
            p = out / n
            p.parent.mkdir(parents=True, exist_ok=True)
            with z.open(n) as i, open(p, "wb") as o:
                shutil.copyfileobj(i, o, 1 << 22)
    bad = [n for n, f in pack["files"].items()
           if (out / n).stat().st_size != f["size"] or sha256_file(out / n) != f["sha256"]]
    check(not bad, f"{zp.name}: {len(pack['files'])} files have the size and sha256 of pack.json {bad[:3]}")
    return pack


class Merged:
    """manifest_merge.h's MergeOwnResources, in Python, for one or more packs over the stock manifest."""

    def __init__(self, base):
        self.rows, self.frames = dict(base.rows), list(base.frames)
        self.files = {0: next((base.path.parents[1] / "packages").glob(MAIN + "_0"))}

    def add(self, root, name):
        p = Store.open(Path(root) / DATA, name)
        stock = 1
        check(p.has_end_records() and p.npackages == 2 and all(f[0] >= stock for f in p.frames[:-1 - p.npackages]),
              f"{Path(root).name}/{name}: the layout manifest_merge.h reads, all of it in package 1")
        end = p.frames[-2]
        check(end[1] == len(p.maps[1]) and all(f[1] + f[2] <= end[1] for f in p.frames[:-3]),
              f"{Path(root).name}/{name}: the package has the size its manifest says")
        at, pkg = len(self.frames), len(self.files)
        added = replaced = 0
        for k, r in p.rows.items():
            replaced += k in self.rows
            added += k not in self.rows
            self.rows[k] = r._replace(frame=at + r.frame)
        self.frames += [(pkg, *f[1:]) for f in p.frames[:-3]] + [(pkg, *end[1:])]
        self.files[pkg] = Path(root) / DATA / "packages" / f"{name}_1"
        print(f"      {Path(root).name}/{name}: {added} added, {replaced} replaced")
        return set(p.rows)

    def write(self, path):
        Path(path).write_bytes(pack_manifest(build_manifest(list(self.rows.values()), self.frames, len(self.files))))
        return str(path), {i: str(p) for i, p in self.files.items()}


def _compare(job):
    (man, files), addon, keys = job
    got, want = Store(man, files), {}
    bad = []
    for k, src in sorted(keys, key=lambda q: (got.rows[q[0]].frame, got.rows[q[0]].offset)):
        if src not in want:
            root, name = addon[src]
            want[src] = Store.open(root, name, None if name == XMAS else [0 if src == "base" else 1])
        w, a, b = want[src], got.rows[k], want[src].rows[k]
        if a.info != b.info or a.align != b.align or a.offset % max(1, a.align) or got.read(k) != w.read(k):
            bad.append(k)
    return bad


def compare(pool, merged, addon, expect):
    """Rows whose bytes, info or alignment differ. expect: {row: 'base', 'combat' or 'xmas'}"""
    st = Store(*merged)
    keys = sorted(expect.items(), key=lambda q: (st.rows[q[0]].frame, st.rows[q[0]].offset))
    jobs, cur, size = [], [], 0
    for i, q in enumerate(keys):
        cur.append(q)
        size += st.rows[q[0]].size
        if size > 120 << 20 or i == len(keys) - 1:
            jobs.append((merged, addon, cur))
            cur, size = [], 0
    return [k for r in pool.map(_compare, jobs) for k in r]


def archive_cites(b):
    """(type, name) pairs of a level's resource list; nothing for the few archives with the other layout"""
    word, n = struct.unpack_from("<II", b)
    if word != 0 or 8 + 16 * n > len(b):
        return ()
    return (struct.unpack_from("<QQ", b, 8 + 16 * i) for i in range(n))


THIN = {slim.LIST: (slim.LIST_GPU, False), MODEL: (MODEL_GPU, True)}


def thinner(new, old, k):
    """Whether this resource of a model differs from the old one only by slim.py's shorter lists"""
    for t, (gpu, model) in THIN.items():
        if k[0] in (t, gpu):
            pair = (t, k[1]), (gpu, k[1])
            try:
                return slim.only_slimmer(*map(old, pair), *map(new, pair), model)
            except slim.Unknown:
                return False
    return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work", type=Path, required=True)
    ap.add_argument("--packs", type=Path, required=True)
    ap.add_argument("--pc-scripts", type=Path)
    a = ap.parse_args()
    s = Sets(a.work)
    tmp = a.work / "check"
    if tmp.exists():
        shutil.rmtree(tmp)
    packs = {i: unpack_checked(a.packs / f"content-{i}.zip", tmp / i) for i in ("combat", "xmas")}
    stock = sha256_file(a.work / "base" / ANDROID / "manifests" / MAIN)
    check(all(p["base_manifest_sha256"] == {MAIN: stock} for p in packs.values()), "both are for this stock manifest")

    # The three ways the packs can be on.
    sets, own = {}, {}
    for name, parts in (("combat", [("combat", MAIN)]), ("xmas", [("xmas", MAIN)]),
                        ("both", [("combat", MAIN), ("xmas", MAIN), ("xmas", XMAS)])):
        m = Merged(s.base)
        own[name] = set().union(*(m.add(tmp / p, n) for p, n in parts))
        sets[name] = m.write(tmp / f"{name}.manifest")
    check(packs["xmas"].get("with") == {"combat": [XMAS]}, "xmas says its second manifest is for use with combat")

    # Bytes, against the working add-on: its main manifest with the season manifest over it.
    r = a.work / "addon" / ANDROID
    addon = {"base": (a.work / "base" / ANDROID, MAIN), "combat": (r, MAIN), "xmas": (r, XMAS)}
    of = {"combat": {k: "combat" if k in s.C else "base" for k in s.addon.rows}}
    check(set(s.addon.rows) == s.B | s.C, "the add-on keeps every stock resource")
    of["both"] = {**of["combat"], **{k: "xmas" for k in s.X}}
    posters = {k for k in s.X if k[0] == POSTERS}
    for k in posters:  # left out on purpose: they put a placeholder picture on the poster boards
        of["both"][k] = of["combat"][k]
    corrected, open_wall = s.corrected()
    for name, rows in (("xmas", corrected), ("both", {**corrected, MESH_GPU: open_wall})):
        st = Store(*sets[name])
        check(all(st.read(k) == b or thinner(st.read, lambda q: rows.get(q) or s.christmas(q), k) for k, b in rows.items()),
              f"{name}: {len(rows)} rows are xmas_fix.py's")
        xmas_check.lobby(check, name, st.read, s.base.read, s.over_stock if name == "xmas" else None)
    alone = set(Store(*sets["xmas"]).rows)
    of["xmas"] = {k: "xmas" if k in s.X and k not in posters and k[1] not in WING else "base" if k in s.B else "combat"
                  for k in alone}
    with ProcessPoolExecutor(max(1, min(8, (os.cpu_count() or 4) - 2))) as pool:
        for name in ("combat", "both", "xmas"):
            have = set(Store(*sets[name]).rows)
            check(have == set(of[name]), f"{name}: {len(have)} resources, the expected ones")
            touched = {k: v for k, v in of[name].items() if k in own[name]}
            rest = {k for k in of[name] if k not in own[name]}
            same = Store(*sets[name])
            where = s.xmas if False else s.base
            moved = [k for k in rest if k not in s.B or same.rows[k] != where.rows[k]
                     or same.frames[same.rows[k].frame] != where.frames[where.rows[k].frame]]
            check(not moved, f"{name}: {len(rest)} resources stay the stock ones, in the stock package")
            bad = compare(pool, sets[name], addon, touched)
            want = {"combat": {BANK}, "xmas": {PHYSICS, *corrected}, "both": {BANK, *corrected}}[name]
            old = {"base": s.base.read, "combat": s.addon.read, "xmas": lambda k: corrected.get(k) or s.xmas.read(k)}
            thin = {k for k in bad if k not in want and thinner(same.read, old[touched[k]], k)}
            print(f"      expected difference: {len(thin)} resources of models with fewer triangles")
            bad = set(bad) - thin
            check(set(bad) == want, f"{name}: {len(touched)} pack resources have the working add-on's bytes, except "
                  + {"combat": "PC's announcer line", "both": "PC's announcer line and the corrected Christmas rows",
                     "xmas": "the lobby collision (walls closed) and the corrected Christmas rows"}[name]
                  + (f" {sorted(set(bad) ^ want)[:3]}" if set(bad) != want else ""))
    check(all(not s.addon.package(k) for k in s.B - s.C) and all(
        s.addon.rows[k] == s.base.rows[k] for k in s.B - s.C), "the add-on has the stock rows in the stock place too")
    line = (a.work / "combat" / BANK_FILE).read_bytes()
    check(all(Store(*sets[n]).read(BANK) == line for n in ("combat", "both")), "the sound bank is combat_sound.py's")
    print(f"      expected difference: {len(posters)} poster records of the add-on's Christmas lobby are left out")
    wrong = sum(x != y for x, y in zip(Store(*sets["xmas"]).read(PHYSICS), s.xmas.read(PHYSICS)))
    walls = sum(x != y for x, y in zip(s.base.read(PHYSICS), s.addon.read(PHYSICS)))
    check(0 < wrong == walls, f"xmas: its collision differs from the add-on's in the {walls} bytes that open the walls")

    # Names that lead nowhere.
    known = s.names() | ({int(p.name[:16], 16) for p in a.pc_scripts.iterdir() if re.match(r"[0-9a-f]{16}\.", p.name)}
                         if a.pc_scripts else set())
    all_rows, by = s.B | s.C | s.X, collections.defaultdict(set)
    for k in all_rows:
        by[k[1]].add(k)
    refs = scan({p + "/" + n: (tmp / p / DATA, n, None, list(Store.open(tmp / p / DATA, n).rows))
                 for p, n in (("combat", MAIN), ("xmas", MAIN), ("xmas", XMAS))}, known)
    stock_gone = {q for k in s.B if k[0] == ARCHIVE for q in archive_cites(s.base.read(k)) if q not in s.B}
    lib = {p: libs(tmp / p) for p in packs}
    script_names = {n for n in known if n not in by}  # a script's name is only the name of a library
    for name, parts in (("combat", ["combat/" + MAIN]), ("xmas", ["xmas/" + MAIN]),
                        ("both", ["combat/" + MAIN, "xmas/" + MAIN, "xmas/" + XMAS])):
        have, st = set(of[name]), Store(*sets[name])
        seen, gone, noscript = set(), collections.Counter(), collections.Counter()
        scripts = set(s.orig) | set().union(*(lib[p.split("/")[0]] for p in parts))
        for p in reversed(parts):  # a later manifest's row hides the earlier one's
            for k, names in refs[p].items():
                if k in seen:
                    continue
                seen.add(k)
                for n in names:
                    for q in by.get(n, ()):
                        if q not in have:
                            gone[q] += 1
                    if n in script_names and n not in scripts:
                        noscript[n] += 1
        check(not gone, f"{name}: every resource its {len(seen)} rows name is there "
              + str([f"{t:016x} {n:016x}" for t, n in list(gone)[:5]] if gone else ""))
        check(not noscript, f"{name}: every script they name has a library " + str([f"{n:016x}" for n in noscript][:8] or ""))
        cites = [q for k in seen if k[0] == ARCHIVE for q in archive_cites(st.read(k)) if q not in have and q not in stock_gone]
        check(not cites, f"{name}: the level lists name nothing the stock lists do not miss too {cites[:3] or ''}")
    both = set(lib["combat"]) & set(lib["xmas"])
    check(all(sha256_file(lib["combat"][h]) == sha256_file(lib["xmas"][h]) for h in both),
          f"the {len(both)} scripts in both packs are the same files")
    native = a.work / "combat"  # combat_libs.py: these replace the working APK's
    check(all(sha256_file(f) == sha256_file(native / f.name if (native / f.name).exists() else s.working[h])
              and f.read_bytes()[:20].endswith(b"\xb7\x00")
              for p in lib.values() for h, f in p.items()), "all scripts are the working APK's or combat_libs.py's, arm64")
    vrapi = (tmp / "combat" / "lib/arm64-v8a/libvrapi.so").read_bytes()
    check(vrapi.count(KIT_R15.encode()) == MODULES and vrapi.count(TEST_R15.encode()) == 0,
          "combat's libvrapi.so knows the installer's libr15.so in every module")
    switches = {p.name for p in (native / "afk").iterdir()}
    check(switches and switches <= {p.name for p in (tmp / "combat" / "afk").iterdir()}, f"combat's {len(switches)} switches are in it")
    check(not set(lib["xmas"]) & set(s.orig), "xmas replaces none of the APK's own scripts")
    check(HUB != 0 and (PHYSICS in own["both"]), "with both, the lobby collision comes from the second Christmas manifest")

    gpu, record = symbol("CGTextureResourceAndroidGPU"), symbol("CGTextureResourceAndroid")
    for f in ("posters.zip", "posters-xmas.zip", "cosmetics.zip"):
        with zipfile.ZipFile(a.packs / f) as z:
            j, bad = json.loads(z.read("evr_cdn.json")), []
            own_size = {}  # {new texture: the picture's size its record gives}
            for e in j["entries"]:
                if int(e["type"], 16) == record and e["size"] == 248:
                    own_size[int(e["name"], 16)] = struct.unpack_from("<I", z.read("files/" + e["sha256"]), 244)[0]
            pictures = {int(e["name"], 16) for e in j["entries"] if int(e["type"], 16) == gpu}
            for e in j["entries"]:
                d, k = z.read("files/" + e["sha256"]), (int(e["type"], 16), int(e["name"], 16))
                known = s.base.rows[k].size if k in s.base.rows else None
                fits = known is None and len(d) == 248 and k[1] in pictures if k[0] == record else \
                    k[0] == gpu and len(d) == (own_size.get(k[1]) if known is None else known)
                if hashlib.sha256(d).hexdigest() != e["sha256"] or len(d) != e["size"] or e["platform"] != "quest" or not fits:
                    bad.append(e["id"])
            files = {"files/" + e["sha256"] for e in j["entries"]} | {"evr_cdn.json"}
            check(not bad and files == set(z.namelist()) and j["schema"] == (2 if any("when" in e for e in j["entries"]) else 1),
                  f"{f}: {len(j['entries'])} textures, each with its hash and the size of the Quest's own {bad or ''}")
    for q in (tmp / "combat", tmp / "xmas"):
        shutil.rmtree(q, ignore_errors=True)
    s = None
    print("all checks hold" if not failures else f"{len(failures)} checks failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
