"""Nothing of the game in a Quest release:  python -I guard.py <rel>/quest [evr-runtime-quest.zip]
Every file must be one of our libraries by name, an arm64 ELF with the mark of our build, and small; the update may also
have the release's own update art (runtime/tools/make_news_texture.py), known by name and exact size. Exit 1 otherwise."""
import pathlib
import sys
import zipfile

LIBS = {"evr-runtime.so", "libevr_loader.so"}
NEWS, NEWS_SIZE = "news/ui_mnu_news_latest.astc", 699104
KIT = {"lib/arm64-v8a/" + n for n in ("libevr_loader.so", "libevr_runtime.so", "libvrapi.so", "libevr_vrapi.so",
                                      "libopenxr_loader.so", "libovrplatformloader.so")}
KIT_TEXT = {"patch.json", "LICENSES/EchoFrame.txt", "LICENSES/EVR-Runtime.txt", "LICENSES/EVR-Runtime-NOTICE.txt"}
# What only our own build of a library carries: Meta's or the game's library under the same name has none of it.
MARK = {"evr-runtime.so": b"[EVR", "libevr_runtime.so": b"[EVR", "libevr_loader.so": b"EvrLoaderEnter", "libvrapi.so": b"libevr_loader.so",
        "libevr_vrapi.so": b"[EVR.VRAPI]", "libovrplatformloader.so": b"[EVR.OVR]", "libopenxr_loader.so": b"org.khronos.openxr"}
bad = []


def library(name, data):
    if data[:5] != b"\x7fELF\x02" or data[18:20] != b"\xb7\x00" or len(data) > 32 << 20:
        bad.append(f"{name}: not an arm64 library of ours")
    if MARK[name.rsplit("/", 1)[-1]] not in data:
        bad.append(f"{name}: not our build of it")


root = pathlib.Path(sys.argv[1])
files = [p for p in root.rglob("*") if p.is_file()]
for p in files:
    n = p.relative_to(root).as_posix()
    if n in LIBS:
        library(n, p.read_bytes())
    elif n != NEWS:
        bad.append(f"{n}: unexpected file")
    elif p.stat().st_size != NEWS_SIZE:
        bad.append(f"{n}: not the size of the update art")
if not LIBS <= {p.relative_to(root).as_posix() for p in files}:
    bad.append("the update needs exactly " + ", ".join(sorted(LIBS)))
if len(sys.argv) > 2:
    z = zipfile.ZipFile(sys.argv[2])
    for i in z.infolist():
        if i.filename in KIT:
            library(i.filename, z.read(i))
        elif i.filename not in KIT_TEXT or i.file_size > 1 << 20:
            bad.append(f"kit {i.filename}: unexpected file")
print("\n".join("::error::" + b for b in bad) or "guard: only our own files")
sys.exit(1 if bad else 0)
