"""Tests of release.sh, guard.py and check_release.py on made-up files (no build, no key, no Echo file):
  python -I quest/kit/test_release.py        run by every release before it builds"""
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
V, KIT, NEWS = "9.8.7", "evr-runtime-quest.zip", "news/ui_mnu_news_latest.astc"
MARKS = {"libevr_loader.so": b"EvrLoaderEnter evr-loader-quest 9.8.7\0", "libevr_runtime.so": b"[EVR", "libvrapi.so": b"libevr_loader.so",
         "libevr_vrapi.so": b"[EVR.VRAPI]", "libovrplatformloader.so": b"[EVR.OVR]", "libopenxr_loader.so": b"org.khronos.openxr"}
ELF = b"\x7fELF\x02" + bytes(13) + b"\xb7\x00" + bytes(40)
failed = 0


def sha(b):
    return hashlib.sha256(b).hexdigest()


def run(*a):
    r = subprocess.run([str(x) for x in a], capture_output=True, text=True, env={**os.environ, "EVR_PYTHON": pathlib.Path(sys.executable).as_posix()})
    return r.returncode, r.stdout + r.stderr


def expect(what, got, good, text=""):
    global failed
    ok = (got[0] == 0) == good and text in got[1]
    failed += not ok
    print(("ok   " if ok else "FAIL ") + what + ("" if ok else f"\n     exit {got[0]}\n{got[1]}"))


def sign(up, rel, version=V, channel="beta", platforms=("pc", "quest"), notes=("a change",), kit=True):
    """What evr-sign build writes, without a signature: check_release.py leaves that to evr-sign."""
    builds = []
    for plat in platforms:
        files = []
        for p in sorted((rel / plat).rglob("*")):
            if p.is_file():
                path = p.relative_to(rel / plat).as_posix()
                name = f"{plat}__" + path.replace("/", "__")
                shutil.copy(p, up / name)
                files.append({"path": path, "url": "https://x/" + name, "sha256": sha(p.read_bytes()), "size": p.stat().st_size})
        builds.append({"platform": plat, "files": files})
    man = {"version": version, "channel": channel, "changelog": {"title": "t", "notes": list(notes), "images": []}, "builds": builds}
    if kit:
        b = (up / KIT).read_bytes()
        man["kit"] = {"url": "https://x/" + KIT, "sha256": sha(b), "size": len(b)}
    (up / "manifest.signed.json").write_text(json.dumps({"manifest": json.dumps(man), "sigs": []}))


def case(t, before=None, news=False, table=True):
    """(release.sh's result, rel, upload)"""
    t = pathlib.Path(t)
    libs, rel, up = t / "libs", t / "rel", t / "up"
    libs.mkdir()
    (rel / "pc").mkdir(parents=True)
    (rel / "pc/evr-runtime.dll").write_bytes(b"MZ")
    for n, m in MARKS.items():
        (libs / n).write_bytes(ELF + m)
    if news:
        for p, size in (("pc/news/ui_mnu_news_latest.dds", 10), ("quest/" + NEWS, 699104)):
            (rel / p).parent.mkdir(parents=True)
            (rel / p).write_bytes(bytes(size))
    tab = t / "table.json"
    if table:
        tab.write_text(json.dumps({"format": 1, "libraries": ["libovrplatformloader.so"], "bytes": [{"path": "lib/arm64-v8a/libr15.so"}]}))
    if before:
        before(libs, rel)
    return run(shutil.which("bash"), (HERE / "release.sh").as_posix(), libs.as_posix(), tab.as_posix(), V, "beta", rel.as_posix(), up.as_posix()), rel, up


def released(what, good, text="", tamper=None, news=False, **s):
    with tempfile.TemporaryDirectory() as t:
        r, rel, up = case(t, news=news)
        if r[0]:
            return expect(what, r, good, text)
        sign(up, rel, **s)
        if tamper:
            tamper(up)
        expect(what, run(sys.executable, "-I", HERE / "check_release.py", up, "--version", V, "--channel", "beta"), good, text)


def refused(what, text, before=None, **k):
    with tempfile.TemporaryDirectory() as t:
        expect(what, case(t, before, **k)[0], False, text)


def kit(up, change):
    with zipfile.ZipFile(up / KIT) as z:
        m = {n: z.read(n) for n in z.namelist()}
    change(m)
    with zipfile.ZipFile(up / KIT, "w") as z:
        for n, b in m.items():
            z.writestr(n, b)
    (up / (KIT + ".sha256")).write_text(f"{sha((up / KIT).read_bytes())}  {KIT}\n")


def patch(key, value):
    def f(m):
        m["patch.json"] = json.dumps({**json.loads(m["patch.json"]), key: value}).encode()
    return lambda up: kit(up, f)


released("a release with both halves", True, "one version")
released("with update art", True, "one version", news=True)
refused("no byte table", "QUEST_BYTE_TABLE", table=False)
refused("a library was not built", "libvrapi.so", lambda libs, rel: (libs / "libvrapi.so").unlink())
refused("Meta's library under our name", "not our build", lambda libs, rel: (libs / "libovrplatformloader.so").write_bytes(ELF))
refused("a foreign file in the update", "unexpected file",
        lambda libs, rel: ((rel / "quest").mkdir(), (rel / "quest/libr15.so").write_bytes(ELF)))
refused("update art of another size", "not the size", lambda libs, rel: (rel / "quest" / NEWS).write_bytes(b"x"), news=True)
released("no Quest build in the manifest", False, "a PC and a Quest build", platforms=("pc",))
released("no PC build in the manifest", False, "a PC and a Quest build", platforms=("quest",))
released("the manifest has another number", False, "the manifest says 9.8.6", version="9.8.6")
released("the manifest is for another channel", False, "not beta", channel="stable")
released("the kit has another number", False, "the kit says 9.8.6", patch("version", "9.8.6"))
released("the kit is for another channel", False, "the kit is for stable", patch("channel", "stable"))
released("the kit has no licence", False, "the kit has no LICENSES/EVR-Runtime.txt", lambda up: kit(up, lambda m: m.pop("LICENSES/EVR-Runtime.txt")))
released("no changelog", False, "no changelog", notes=())
released("no kit", False, "nobody could install", lambda up: (up / KIT).unlink())
released("the kit's checksum is another file's", False, "sha256 does not fit", lambda up: (up / (KIT + ".sha256")).write_text("0 x"))
released("the kit is not in the manifest", False, "the manifest has no kit", kit=False)
released("the kit was swapped after signing, checksum file too", False, "not as signed", patch("bytes", []))
released("a library changed after signing", False, "not as listed", lambda up: (up / "quest__evr-runtime.so").write_bytes(ELF))
released("the loader of an older build", False, "not the loader of version",
         lambda up: kit(up, lambda m: m.update({"lib/arm64-v8a/libevr_loader.so": ELF + b"evr-loader-quest 9.8.6\0"})))
released("a stray Quest file", False, "unexpected file", lambda up: (up / "quest__libr15.so").write_bytes(b"x"))
released("no manifest", False, "FileNotFoundError", lambda up: (up / "manifest.signed.json").unlink())
print("FAILED: %d" % failed if failed else "all passed")
sys.exit(1 if failed else 0)
