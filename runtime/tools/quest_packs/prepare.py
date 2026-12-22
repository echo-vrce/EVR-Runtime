"""Unpacks the inputs into a work folder, each into its own empty folder: base/ (the game data every player has),
addon/ (the working combat and Christmas data), apk_orig/ (the store APK), apk_work/ (the working combat APK).

    python -I prepare.py --work <empty folder> --base _data.zip --addon <add-on zip> --orig <store apk> --working <apk>

The inputs are only read. Nothing in the work folder may go to git. About 5 GB; delete it afterwards.
"""
import argparse
import sys
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def unpack(job):
    src, out = job
    if out.exists() and any(out.iterdir()):
        return f"{out} is not empty, left as it is"
    out.mkdir(parents=True, exist_ok=True)
    root = out.resolve()
    with zipfile.ZipFile(src) as z:
        for i in z.infolist():
            if not (root / i.filename).resolve().is_relative_to(root):
                sys.exit(f"{src}: {i.filename} leaves the folder")
        z.extractall(root)
    return f"{src} -> {out}"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work", type=Path, required=True)
    for n in ("base", "addon", "orig", "working"):
        ap.add_argument("--" + n, type=Path, required=True)
    a = ap.parse_args()
    jobs = [(a.base, a.work / "base"), (a.addon, a.work / "addon"),
            (a.orig, a.work / "apk_orig"), (a.working, a.work / "apk_work")]
    with ThreadPoolExecutor(4) as e:
        for line in e.map(unpack, jobs):
            print(line)


if __name__ == "__main__":
    main()
