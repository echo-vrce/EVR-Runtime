"""Puts evr-runtime-quest.zip together (docs: README.md): our libraries, the byte table, patch.json.

  python make_kit.py --libs <quest/build.sh's output> --table <make_table.py's output> --version 0.10.11 --channel beta --out <folder>
"""
import argparse
import hashlib
import json
import pathlib
import re
import sys
import zipfile

LIB = "lib/arm64-v8a/"
OURS = ("libevr_loader.so", "libevr_runtime.so", "libvrapi.so", "libevr_vrapi.so", "libopenxr_loader.so", "libovrplatformloader.so")
NAME = "evr-runtime-quest.zip"
HERE = pathlib.Path(__file__).resolve().parent


def sha(b):
    return hashlib.sha256(b).hexdigest()


def main():
    a = argparse.ArgumentParser()
    for n in ("libs", "table", "version", "channel", "out"):
        a.add_argument("--" + n, required=True)
    a = a.parse_args()
    if a.channel not in ("stable", "beta"):
        sys.exit("channel: stable or beta")
    table = json.loads(pathlib.Path(a.table).read_text())
    if table["format"] != 1:
        sys.exit("unknown table format")
    known = (HERE / "../../runtime/quest/game/libr15_builds.h").read_text()
    game = next((b for b in table["bytes"] if b["path"] == LIB + "libr15.so"), None)
    if game is None or not re.search(r'"[0-9a-f]{32}"', known):
        sys.exit("the table does not change libr15.so")
    members, add, replace = {}, [], []
    for n in OURS:
        data = (pathlib.Path(a.libs) / n).read_bytes()
        members[LIB + n] = data
        (replace if n in table["libraries"] else add).append({"path": LIB + n, "sha256": sha(data), "from": LIB + n})
    # No file of the game in the kit: only the libraries named above, each with our own build's marks.
    for path, data in members.items():
        if data[:4] != b"\x7fELF" or len(data) > 32 << 20:
            sys.exit(f"{path}: not one of our libraries")
    patch = {
        "format": 1, "version": a.version, "channel": a.channel, "package": "com.readyatdawn.r15",
        "add": add, "replace": replace, "bytes": table["bytes"],
        "manifest": {
            # OPENXR*: Khronos' loader asks the headset for its OpenXR runtime with them. HAND_TRACKING: the shim's.
            "add_permissions": ["org.khronos.openxr.permission.OPENXR", "org.khronos.openxr.permission.OPENXR_SYSTEM",
                                "com.oculus.permission.HAND_TRACKING"],
            "add_features": [{"name": "oculus.software.handtracking", "required": False}],
        },
    }
    members["patch.json"] = json.dumps(patch, indent=1).encode() + b"\n"
    licences = HERE / "../vrapi/shim/LICENSE"
    members["LICENSES/EchoFrame.txt"] = licences.read_bytes()
    members["LICENSES/EVR-Runtime.txt"] = (HERE / "../../LICENSE").read_bytes()
    members["LICENSES/EVR-Runtime-NOTICE.txt"] = (HERE / "../../NOTICE").read_bytes()
    out = pathlib.Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out / NAME, "w", zipfile.ZIP_DEFLATED) as z:
        for n in sorted(members):
            i = zipfile.ZipInfo(n, (1980, 1, 1, 0, 0, 0))
            i.compress_type, i.external_attr = zipfile.ZIP_DEFLATED, 0o644 << 16
            z.writestr(i, members[n])
    digest = sha((out / NAME).read_bytes())
    (out / (NAME + ".sha256")).write_text(f"{digest}  {NAME}\n", newline="\n")
    print(f"{NAME}: {len(members)} files, {(out / NAME).stat().st_size} bytes, add {len(add)}, replace {len(replace)}, "
          f"bytes {len(table['bytes'])}, sha256 {digest}")


main()
