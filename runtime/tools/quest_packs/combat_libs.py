"""Makes the native part of EchoCombat for the Quest that is not in the add-on, into <work>/combat for build_content.py:

  libvrapi.so               EchoCombat's own code, from the working combat APK. It works only with the libr15.so builds whose md5
                            it knows; the test build's md5 becomes the installer's, as text and in the compiled comparisons: what
                            the EchoCombat sources' r15_pins.py does before a build. The two libr15.so differ in developer
                            patches and texts.
  libe0fdfda9a944e8ff.so    the equipment station, compiled from the EchoCombat sources with PC's layout since 2.0.10: no
                            empty box after the last item, the guns' grid half a cell lower, a short last row centred
                            (PC: tools/fix_station_layout.py, runtime/src/combat/veilnet.cpp StationView)
  afk/*.on, *.off           the switches the working APK turns on through assets/afk_default_on.txt; without them most of
                            EchoCombat stays off

    python -I combat_libs.py --work <work> --working <combat apk> --sources <echoquest-combat> --ndk <NDK r27c>

Needs prepare.py's work folder. Made from the game's files and other people's code: never commit or upload the output from here.
"""
import argparse
import hashlib
import re
import shutil
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

LIB = "lib/arm64-v8a/"
VRAPI = "ef3a8330"                                     # md5 of the working APK's libvrapi.so (start)
TEST_R15, KIT_R15 = "2b58d424ad2be76fb2cc1b9a50004a77", "56e443c07bf78aae3aa2a454f71f5387"  # game/libr15_builds.h
MODULES = 13                                           # each has its own list of known libr15.so
STATION = "e0fdfda9a944e8ff"
STATION_MD5 = "0837eff641d2b74871b5ca0f1a2b7a05"       # what the unchanged source gives, and the working APK holds
CELLS = """      if(n && *(int*)(fd + 4) >= n){ nx = 100000.0f; ny = 100000.0f; } } }"""
# n is the items and one "next slot" box; type 0 is the guns; four columns. +y is down on this canvas, as on PC.
LAYOUT = """      int items = n - 1, cell = *(int*)(fd + 4), last = (items - 1) & ~3;
      if(n > 0 && cell >= items){ nx = 100000.0f; ny = 100000.0f; }
      else if(n > 0){
        if(ti == 0) ny += 0.5f * sp;
        if(cell >= last) nx += (float)(4 - (items - last)) * 0.5f * sp; } } }"""


def md5(b):
    return hashlib.md5(b).hexdigest()


def compared(code, old, new):
    """The compiler turned strcmp with `old` into 64-bit constants: a movz and three movk each, mixed with other code."""
    words = list(struct.unpack(f"<{len(code) // 4}I", code[:len(code) // 4 * 4]))
    swap = {old[i:i + 8]: (i // 8, new[i:i + 8]) for i in range(0, 32, 8)}
    seen, reg = [0] * 4, {}
    for at, w in enumerate(words):
        kind, half, rd = w >> 23, w >> 21 & 3, w & 31
        if kind == 0x1A5:    # movz x
            reg[rd] = {half: at}
        elif kind == 0x1E5 and rd in reg:  # movk x
            reg[rd][half] = at
            if len(reg[rd]) < 4:
                continue
            value = b"".join(struct.pack("<H", words[reg[rd][h]] >> 5 & 0xFFFF) for h in range(4))
            if value in swap:
                part, to = swap[value]
                seen[part] += 1
                for h in range(4):
                    i = reg[rd][h]
                    words[i] = words[i] & ~(0xFFFF << 5) | struct.unpack_from("<H", to, h * 2)[0] << 5
    if seen != [MODULES] * 4:
        sys.exit(f"libvrapi.so compares with the test build {seen} times, not {MODULES}")
    return struct.pack(f"<{len(words)}I", *words) + code[len(words) * 4:]


def text_section(data):
    table, = struct.unpack_from("<Q", data, 40)
    count, names = struct.unpack_from("<HH", data, 60)
    rows = [struct.unpack_from("<IIQQQQ", data, table + i * 64) for i in range(count)]
    for r in rows:
        at = rows[names][4] + r[0]
        if data[at:at + 6] == b".text\0":
            return r[4], r[4] + r[5]
    sys.exit("libvrapi.so has no .text")


def libvrapi(data):
    if not md5(data).startswith(VRAPI):
        sys.exit(f"libvrapi.so is {md5(data)}, not the known {VRAPI}...")
    old, new = TEST_R15.encode(), KIT_R15.encode()
    if data.count(old) != MODULES or data.count(new):
        sys.exit(f"libvrapi.so names the test build {data.count(old)} times, not {MODULES}")
    a, b = text_section(data)
    return (data[:a] + compared(data[a:b], old, new) + data[b:]).replace(old, new)


def compile_station(a, source, out, tmp):
    lib = a.sources / "libsrc" / STATION
    cpp = tmp / f"{STATION}.cpp"
    cpp.write_bytes(source)
    clang = a.ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe"
    # the line of the sources' tools/src/build_libs.py
    subprocess.run([str(clang), "--target=aarch64-linux-android21", "-shared", "-fPIC", "-O2", "-nostdlib++",
                    f"-I{a.sources / 'tools' / 'scripts'}", "-Wl,--gc-sections", "-Wl,--allow-shlib-undefined", str(cpp),
                    str(lib / f"{STATION}.donor.s"), f"-L{tmp}", "-l:libr15.so", "-o", str(out)], check=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for n in ("work", "working", "sources", "ndk"):
        ap.add_argument("--" + n, type=Path, required=True)
    a = ap.parse_args()
    out, tmp = a.work / "combat", a.work / "combat.tmp"
    for d in (out, tmp):
        if d.exists():
            shutil.rmtree(d)
        d.mkdir()
    (out / "afk").mkdir()
    with zipfile.ZipFile(a.working) as z:
        (out / "libvrapi.so").write_bytes(libvrapi(z.read(LIB + "libvrapi.so")))
        (tmp / "libr15.so").write_bytes(z.read(LIB + "libr15.so"))
        names = [n.strip() for n in z.read("assets/afk_default_on.txt").decode().splitlines()]
    names = [n for n in names if n and n[0] != "#"]
    if not names or any(not re.fullmatch(r"[a-z0-9]+\.(on|off)", n) for n in names):
        sys.exit("afk_default_on.txt holds something else than switch names")
    for n in names:
        (out / "afk" / n).write_bytes(b"")

    source = (a.sources / "libsrc" / STATION / f"{STATION}.cpp").read_bytes()
    so = out / f"lib{STATION}.so"
    compile_station(a, source, so, tmp)
    if md5(so.read_bytes()) != STATION_MD5:
        sys.exit(f"the unchanged station script compiles to {md5(so.read_bytes())}, not the known {STATION_MD5}")
    if source.count(CELLS.encode()) != 1:
        sys.exit("the station script's cell code is not the known one")
    compile_station(a, source.replace(CELLS.encode(), LAYOUT.encode()), so, tmp)
    shutil.rmtree(tmp)
    print(f"libvrapi.so knows the installer's libr15.so in {MODULES} modules; station script {md5(so.read_bytes())[:8]}; "
          f"{len(names)} switches")


if __name__ == "__main__":
    main()
