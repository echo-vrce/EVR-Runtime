"""Checks a kit the way the installer reads it, against a base APK, without the installer:
  python -I check_kit.py <evr-runtime-quest.zip> <echo.apk>
Every hash and every old byte must fit; the patched libr15.so must be one the runtime knows; no Echo file is in the kit."""
import hashlib
import json
import pathlib
import re
import sys
import zipfile

LIB = "lib/arm64-v8a/"
kit, apk = zipfile.ZipFile(sys.argv[1]), zipfile.ZipFile(sys.argv[2])
patch = json.loads(kit.read("patch.json"))
sha = lambda b: hashlib.sha256(b).hexdigest()
bad = []


def check(ok, what):
    if not ok:
        bad.append(what)


names = set(apk.namelist())
game = {sha(apk.read(n)) for n in names if n.startswith("lib/")}
used = {"patch.json"} | {n for n in kit.namelist() if n.startswith("LICENSES/")}
for kind in ("add", "replace"):
    for f in patch[kind]:
        data = kit.read(f["from"])
        used.add(f["from"])
        check(sha(data) == f["sha256"], f"{f['path']}: hash")
        check((f["path"] in names) == (kind == "replace"), f"{f['path']}: wrongly under {kind}")
        check(sha(data) not in game, f"{f['path']}: a file of the game")
check(set(kit.namelist()) == used, f"files nobody uses: {sorted(set(kit.namelist()) - used)}")
known = (pathlib.Path(__file__).resolve().parent / "../../runtime/quest/game/libr15_builds.h").read_text()
for b in patch["bytes"]:
    data = bytearray(apk.read(b["path"]))
    check(len(data) == b["size"] and sha(data) in b["sha256_before"], f"{b['path']}: not this base")
    end = 0
    for r in b["runs"]:
        old, new = bytes.fromhex(r["old"]), bytes.fromhex(r["new"])
        check(r["offset"] >= end and len(old) == len(new) and data[r["offset"]:r["offset"] + len(old)] == old, f"{b['path']}: run at {r['offset']:#x}")
        data[r["offset"]:r["offset"] + len(new)] = new
        end = r["offset"] + len(new)
    check(sha(data) == b["sha256_after"], f"{b['path']}: result")
    if b["path"] == LIB + "libr15.so":
        check(f'"{hashlib.md5(data).hexdigest()}"' in known, "libr15.so: the runtime does not know the patched file (libr15_builds.h)")
print("\n".join(bad) if bad else f"kit {patch['version']} ({patch['channel']}) fits this APK: {len(patch['bytes'])} files patched, "
      f"{len(patch['add'])} added, {len(patch['replace'])} replaced")
sys.exit(1 if bad else 0)
