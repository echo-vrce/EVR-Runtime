"""Makes the byte table of a kit: how to turn the libraries of one Echo VR APK into the ones EVR-Runtime needs.

  python -I make_table.py --base <echo.apk> --reference <the working test build's apk> --out <table.json>

Both APKs hold Echo's files: they stay on the machine that runs this. The table holds only offsets with the old and the new
bytes, and hashes. Run it once per base APK; make_kit.py puts the table into the kit.

The patched libraries are the reference's, except (KEEP_BASE, TEXTS below): what only developers need is left as in the
base, and the addresses and folders are the public ones. So every base gives the SAME patched files, and the runtime knows
libr15.so by one md5 (runtime/quest/game/libr15_builds.h).
"""
import argparse
import hashlib
import json
import re
import sys
import zipfile

LIB = "lib/arm64-v8a/"
PROFILE = "assets/sourcedb/rad15/json/r14/defaultserverprofile.json"
MEDIA = b"/sdcard/Android/media/com.readyatdawn.r15"

# (offset, length): the reference's bytes are for developers only.
KEEP_BASE = {
    "libr15.so": [(0x12fe9a4, 4), (0x12bab80, 4), (0x12b1034, 24),  # the /session API in the lobby
                  (0x23349d8, 4), (0x234655c, 196)],                # every player as a peer, offline
}
# offset -> the text there, NUL included; `room` = bytes the reference used, the rest is cleared.
TEXTS = {
    "libr15.so": [
        (0x2bae9b8, b"ws://g.echovrce.com:80/login"),
        (0x2baeca2, b"ws://g.echovrce.com:80/config"),
        (0x2baecf7, b"ws://g.echovrce.com:80/transaction"),
        (0x2baa029, b"http://g.echovrce.com:80/api"),
        (0x320ae50, b"ws://g.echovrce.com:80/login?evr_standalone-testBuildComment-v4.20.69-ansible-20260827T171501Z"),
        (0x2b2f6ff, MEDIA + b"/files"),
        (0x2b2f86b, MEDIA + b"/files"),
        (0x31c3e84, MEDIA + b"/files/_data/5932408047/rad15/android/manifests"),
        (0x31c557a, MEDIA + b"/files/_data/5932408047/rad15/android/packages"),
        (0x3244552, MEDIA),
    ],
    "libpnsradmatchmaking.so": [(0x530bf9, b"ws://g.echovrce.com:80/matching")],
}
LIBRARIES = ("libr15.so", "libpnsovr.so", "libpnsrad.so", "libpnsradmatchmaking.so")
FORBIDDEN = [rb"(?<![\d.])(?:10|127|169\.254|172\.(?:1[6-9]|2\d|3[01])|192\.168)(?:\.\d{1,3}){2,3}(?![\d.])", rb"readyatdawn\.afk"]
ALLOWED = {b"127.0.0.1"}
GAP = 8  # runs closer than this become one


def sha(b):
    return hashlib.sha256(b).hexdigest()


def text_at(data, at):
    return data[at:data.index(0, at)]


def target_library(name, base, reference):
    if len(base) != len(reference):
        sys.exit(f"{name}: {len(base)} bytes, the reference has {len(reference)}: another build of the game")
    out = bytearray(reference)
    for at, n in KEEP_BASE.get(name, []):
        out[at:at + n] = base[at:at + n]
    for at, text in TEXTS.get(name, []):
        was = text_at(reference, at)
        # A text may only take the place of the one that was there, or of the zeros behind it.
        room = max(len(was), len(text))
        if any(reference[at + len(was):at + room + 1]):
            sys.exit(f"{name}: the text at 0x{at:x} has no room")
        out[at:at + room + 1] = text + bytes(room + 1 - len(text))
    return bytes(out)


def target_profile(base):
    """combat's levels can be entered only with `purchasedcombat`: the line goes in, the spaces it needs come out of the
    indentation of the lines after it (a JSON reader sees no difference). None: it is there already."""
    if b'"purchasedcombat"' in base:
        return None
    m = re.match(rb'\{\r?\n(\s+)"_version": 4,', base)
    if not m:
        sys.exit("defaultserverprofile.json does not start as expected")
    line = b'"purchasedcombat": 1,'
    head, rest = base[:m.end()] + line, base[m.end():]
    need, out, i = len(line), bytearray(), 0
    while need:
        nl = rest.find(b"\n", i)
        if nl < 0:
            sys.exit("defaultserverprofile.json has no room")
        end = nl + 1
        while rest[end:end + 1] == b" ":
            end += 1
        drop = min(need, end - nl - 1)
        out += rest[i:nl + 1] + rest[nl + 1 + drop:end]
        need, i = need - drop, end
    new = bytes(head + out + rest[i:])
    want = json.loads(base)
    want["purchasedcombat"] = 1
    assert len(new) == len(base) and json.loads(new) == want
    return new


def runs(old, new):
    out, step = [], 4096
    for page in range(0, len(old), step):
        if old[page:page + step] == new[page:page + step]:
            continue
        for i in range(page, min(page + step, len(old))):
            if old[i] == new[i]:
                continue
            if out and i - out[-1][1] <= GAP:
                out[-1][1] = i + 1
            else:
                out.append([i, i + 1])
    return [{"offset": a, "old": old[a:b].hex(), "new": new[a:b].hex()} for a, b in out]


def check_clean(name, data, base):
    """Nothing private and no folder of the test build in what goes out. An address the base has too is the game's own."""
    known = {m.group() for p in FORBIDDEN for m in re.finditer(p, base)} | ALLOWED
    for p in FORBIDDEN:
        for m in re.finditer(p, data):
            if m.group() not in known:
                sys.exit(f"{name}: something that must not ship at 0x{m.start():x} (not shown)")


def main():
    a = argparse.ArgumentParser()
    for n in ("base", "reference", "out"):
        a.add_argument("--" + n, required=True)
    a = a.parse_args()
    base, ref = zipfile.ZipFile(a.base), zipfile.ZipFile(a.reference)
    table = {"format": 1, "base_apk_sha256": sha(open(a.base, "rb").read()),
             "libraries": sorted(n[len(LIB):] for n in base.namelist() if n.startswith(LIB) and not re.fullmatch(r"lib[0-9a-f]{16}\.so", n[len(LIB):])),
             "bytes": []}
    work = [(LIB + n, lambda old, n=n: target_library(n, old, ref.read(LIB + n))) for n in LIBRARIES]
    work.append((PROFILE, target_profile))
    for path, make in work:
        old = base.read(path)
        new = make(old)
        if new is None or new == old:
            print(f"{path}: as it is")
            continue
        name = path.rsplit("/", 1)[1]
        check_clean(name, new, old)
        entry = {"path": path, "size": len(old), "sha256_before": [sha(old)], "sha256_after": sha(new), "runs": runs(old, new)}
        check = bytearray(old)
        for r in entry["runs"]:
            b = bytes.fromhex(r["new"])
            check[r["offset"]:r["offset"] + len(b)] = b
        assert bytes(check) == new
        table["bytes"].append(entry)
        print(f"{path}: {len(entry['runs'])} runs, {sum(len(r['new']) // 2 for r in entry['runs'])} bytes, md5 {hashlib.md5(new).hexdigest()}")
    with open(a.out, "w", newline="\n") as f:
        json.dump(table, f, indent=1)


main()
