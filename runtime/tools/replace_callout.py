"""Puts another recording of the announcer's CIRCUIT BREAKER into a finished Echo Combat pack, PC or Quest.

    python -I runtime/tools/replace_callout.py <pack.zip> <line.wav> <new pack.zip>

The pack: runtime/combatpack/echocombat-pack.zip (PC) or the CDN's content-combat.zip (Quest). The line has to be as long as the
one it replaces, 16-bit mono 48 kHz, 49,233 samples: then only samples change, not one size or place in the sound bank.
The bank's compressed block, what follows it in the package, the manifest and the pack's checksums are updated; everything else
is copied, and the result is read back and compared. A Quest pack is made from the game's files: never commit it.
"""
import argparse
import hashlib
import json
import struct
import sys
import wave
import zipfile
from pathlib import Path

import zstandard

sys.path.insert(0, str(Path(__file__).resolve().parent / "quest_packs"))  # python -I leaves it out
from radstore import MAIN, pack_manifest, unpack_manifest  # noqa: E402

BANK, MEDIA = 0x03F1464DB1FE49B5, 3952609482  # the same in both packs
sha = lambda b: hashlib.sha256(b).hexdigest()  # noqa: E731


def line_at(bank):
    """(start, size) of the line's samples in the bank resource"""
    at = bank.index(b"BKHD")
    end, part = at + struct.unpack_from("<Q", bank)[0], {}
    while at < end:
        n, = struct.unpack_from("<I", bank, at + 4)
        part[bank[at:at + 4]] = (at + 8, n)
        at += 8 + n
    p, n = part[b"DIDX"]
    (off, size), = [struct.unpack_from("<II", bank, i + 4) for i in range(p, p + n, 12)
                    if struct.unpack_from("<I", bank, i)[0] == MEDIA]
    wem = bank[part[b"DATA"][0] + off:][:size]
    tag, channels, rate = struct.unpack_from("<HHI", wem, wem.index(b"fmt ") + 8)
    data = wem.index(b"data") + 8
    if (tag, channels, rate) != (0xFFFE, 1, 48000) or data + struct.unpack_from("<I", wem, data - 4)[0] != size:
        raise ValueError("the pack's line is not the known kind")
    return part[b"DATA"][0] + off + data, size - data


def find_bank(m):
    """(index of its frame record, offset, size) of the bank in the unpacked manifest"""
    n, = struct.unpack_from("<Q", m, 0x38)
    rows = [struct.unpack_from("<QQIII", m, 0xC0 + 32 * i) for i in range(n)]
    (_, _, frame, off, size), = [r for r in rows if r[1] == BANK]
    return 0xC0 + 72 * n + 16 * frame, off, size


def swap(manifest, package_of, samples):
    """(new manifest file, package index, new package)"""
    m = bytearray(unpack_manifest(manifest))
    rec, off, size = find_bank(m)
    pk, at, packed, whole = struct.unpack_from("<4I", m, rec)
    package = package_of(pk)
    block = bytearray(zstandard.ZstdDecompressor().decompress(package[at:at + packed], max_output_size=whole))
    start, length = line_at(bytes(block[off:off + size]))
    if len(samples) != length:
        raise ValueError(f"the line must be {length // 2} samples long, not {len(samples) // 2}")
    block[off + start:off + start + length] = samples
    new = zstandard.ZstdCompressor(level=19).compress(bytes(block))
    n, = struct.unpack_from("<Q", m, 0x38)
    for i in range(0xC0 + 72 * n, len(m), 16):  # what lies behind it, and the package's end record
        p, o = struct.unpack_from("<2I", m, i)
        if p == pk and o > at:
            struct.pack_into("<I", m, i + 4, o + len(new) - packed)
    struct.pack_into("<I", m, rec + 8, len(new))
    return pack_manifest(bytes(m)), pk, package[:at] + new + package[at + packed:]


def frames(m, package_of):
    """Every block of the pack's own packages, unpacked: (frame number, bytes)"""
    n, nf = struct.unpack_from("<Q", m, 0x38)[0], struct.unpack_from("<Q", m, 0xB8)[0]
    for i in range(nf):
        pk, at, packed, size = struct.unpack_from("<4I", m, 0xC0 + 72 * n + 16 * i)
        package = package_of(pk) if size else None
        if package is not None:
            yield i, zstandard.ZstdDecompressor().decompress(package[at:at + packed], max_output_size=size)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("pack", "line", "out"):
        ap.add_argument(name, type=Path)
    a = ap.parse_args()
    if a.out.exists():
        sys.exit(f"{a.out} is there already")
    with wave.open(str(a.line)) as w:
        if (w.getnchannels(), w.getsampwidth(), w.getframerate()) != (1, 2, 48000):
            sys.exit("the line must be 16-bit mono 48 kHz")
        samples = w.readframes(w.getnframes())
    with zipfile.ZipFile(a.pack) as z:
        index, = [n for n in z.namelist() if n.rsplit("/", 1)[-1] in ("pack.json", "content.json")]
        root = index.rpartition("/")[0]
        root += "/" if root else ""
        where, = [n[:-len(MAIN)] for n in z.namelist() if n.endswith(f"/manifests/{MAIN}")]
        packages = where[:-len("manifests/")] + f"packages/{MAIN}_"
        old = {}

        def package_of(i):
            if i not in old:
                old[i] = z.read(packages + str(i)) if packages + str(i) in z.namelist() else None
            return old[i]

        was = z.read(where + MAIN)
        manifest, pk, package = swap(was, package_of, samples)
        new = {where + MAIN: manifest, packages + str(pk): package}
        text = z.read(index).decode()
        listed = json.loads(text)["files"]
        for name, data in new.items():
            had = listed[name[len(root):]]
            size = had["size"] if isinstance(had, dict) else None
            had = had["sha256"] if size is not None else had
            if had != sha(z.read(name)) or text.count(had) != 1:
                sys.exit(f"{name} is not what {index} says")
            text = text.replace(had, sha(data))
            if size is not None:  # "sha256": ..., "size": ...
                at = text.index(str(size), text.index(sha(data)))
                text = text[:at] + str(len(data)) + text[at + len(str(size)):]
        new[index] = text.encode()

        # Read back: one block differs, and in it only the line.
        before, after = unpack_manifest(was), unpack_manifest(manifest)
        _, off, size = find_bank(before)
        changed = []
        for (i, x), (_, y) in zip(frames(before, package_of), frames(after, lambda i: package if i == pk else package_of(i)),
                                  strict=True):
            if x != y:
                start, length = line_at(x[off:off + size])
                start += off
                changed.append(i)
                if x[:start] != y[:start] or x[start + length:] != y[start + length:] or y[start:start + length] != samples:
                    sys.exit("more than the line changed")
        if len(changed) > 1:
            sys.exit("more than one block changed")
        with zipfile.ZipFile(a.out, "w") as o:
            for zi in z.infolist():
                data = new.get(zi.filename)
                o.writestr(zi, z.read(zi) if data is None else data, compress_type=zi.compress_type,
                           compresslevel=9 if zi.compress_type == zipfile.ZIP_DEFLATED else None)
    with zipfile.ZipFile(a.out) as z:
        for name, had in json.loads(z.read(index))["files"].items():
            data = z.read(root + name)
            if (had if isinstance(had, str) else had["sha256"]) != sha(data) or (isinstance(had, dict) and had["size"] != len(data)):
                sys.exit(f"{name}: wrong checksum")
    print(f"{a.out}: the line is in, {len(changed)} block changed, checksums hold\nsha256 {sha(a.out.read_bytes())}")


if __name__ == "__main__":
    main()
