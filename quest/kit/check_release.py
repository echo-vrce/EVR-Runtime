"""The last check before anything is published: the two halves of a release are there, whole and of one version.

  python -I check_release.py <upload folder> --version 0.10.11 --channel beta [--release-keys keys/pinned.txt]

Looks only at what would be uploaded. Every release needs a PC build and a Quest build in one signed manifest, each file
as listed (size, SHA-256), the kit's own entry in it, the Quest loader and the installer's kit with the same number, and no other Quest file.
--release-keys: also that the players' loader pins the RELEASE key and not the DEV one. Exit 1 when anything is wrong."""
import argparse
import hashlib
import json
import pathlib
import sys
import zipfile

KIT = "evr-runtime-quest.zip"
QUEST = {"evr-runtime.so", "libevr_loader.so"}
NEWS = "news/ui_mnu_news_latest.astc"
a = argparse.ArgumentParser()
a.add_argument("upload")
a.add_argument("--version", required=True)
a.add_argument("--channel", required=True)
a.add_argument("--release-keys")
a = a.parse_args()
up = pathlib.Path(a.upload)
bad = []


def check(ok, what):
    if not ok:
        bad.append(what)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def loader(b, where):
    check(b"evr-loader-quest " + a.version.encode() + b"\0" in b, f"{where}: not the loader of version {a.version}")
    if a.release_keys:
        keys = [x.split() for x in pathlib.Path(a.release_keys).read_text().splitlines() if x.strip() and x[0] != "#"]
        for label, key in keys:
            check((key.encode() in b) == (label != "DEV"), f"{where}: pinned keys: {label}")


def main():
    man = json.loads(json.loads((up / "manifest.signed.json").read_text())["manifest"])
    check(man["version"] == a.version, f"the manifest says {man['version']}, not {a.version}")
    check(man["channel"] == a.channel, f"the manifest is for {man['channel']}, not {a.channel}")
    check(man["changelog"]["notes"], "no changelog: the UPDATES pop-up would have nothing to say")
    builds = {b["platform"]: {f["path"]: f for f in b["files"]} for b in man["builds"]}
    check(sorted(builds) == ["pc", "quest"], f"a release needs a PC and a Quest build, this one has: {sorted(builds)}")
    pc, quest = builds.get("pc", {}), builds.get("quest", {})
    check("evr-runtime.dll" in pc, "PC: no evr-runtime.dll")
    check(set(quest) - {NEWS} == QUEST, f"Quest: needs exactly {sorted(QUEST)}, has {sorted(quest)}")
    check((NEWS in quest) == ("news/ui_mnu_news_latest.dds" in pc), "update art: on one platform only")
    listed = set()
    for plat, files in builds.items():
        for f in files.values():
            name = f["url"].rsplit("/", 1)[-1]
            listed.add(name)
            p = up / name
            check(name == f"{plat}__" + f["path"].replace("/", "__"), f"{f['path']}: strange address")
            check(p.is_file() and p.stat().st_size == f["size"] and sha(p.read_bytes()) == f["sha256"], f"{name}: not as listed")
    for p in up.iterdir():
        if "quest" in p.name.lower() and p.name not in listed | {KIT, KIT + ".sha256"}:
            bad.append(f"{p.name}: unexpected file")
    if (up / "quest__libevr_loader.so").is_file():
        loader((up / "quest__libevr_loader.so").read_bytes(), "Quest loader")

    if not (up / KIT).is_file():
        return bad.append(f"no {KIT}: nobody could install this version")
    raw = (up / KIT).read_bytes()
    check((up / (KIT + ".sha256")).read_text().split() == [sha(raw), KIT], f"{KIT}.sha256 does not fit")
    entry = man.get("kit") or {}
    check(entry, "the manifest has no kit: the installer would refuse this version")
    if entry:
        check(entry["url"].endswith("/" + KIT), f"{KIT}: strange address")
        check((entry["size"], entry["sha256"]) == (len(raw), sha(raw)), f"{KIT}: not as signed")
    z = zipfile.ZipFile(up / KIT)
    patch = json.loads(z.read("patch.json"))
    check(patch["version"] == a.version, f"the kit says {patch['version']}, not {a.version}")
    check(patch["channel"] == a.channel, f"the kit is for {patch['channel']}, not {a.channel}")
    for n in ("LICENSES/EVR-Runtime.txt", "LICENSES/EVR-Runtime-NOTICE.txt"):
        check(n in z.namelist(), f"the kit has no {n}")
    lib = "lib/arm64-v8a/"
    loader(z.read(lib + "libevr_loader.so"), "the kit's loader")
    for name, path in (("libevr_loader.so", "libevr_loader.so"), ("libevr_runtime.so", "evr-runtime.so")):
        check(path in quest and sha(z.read(lib + name)) == quest[path]["sha256"], f"kit and update differ: {name}")


try:
    main()
except Exception as e:  # a file missing or unreadable is as wrong as a bad one
    bad.append(f"{type(e).__name__}: {e}")
print("\n".join("::error::" + b for b in bad) or f"release {a.version} ({a.channel}): PC and Quest, one version")
sys.exit(1 if bad else 0)
