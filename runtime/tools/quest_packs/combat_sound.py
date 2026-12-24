"""Puts a line of PC's EchoCombat into the Quest pack's sound bank: the announcer says CIRCUIT BREAKER, as on PC since 2.0.10,
not NEUTRON. Writes <work>/combat/<type>.<name> for build_content.py. Run it after combat_libs.py (that one empties the folder).

    python -I combat_sound.py --work <work> --line runtime/combatpack/circuit_breaker.wav

A Quest bank resource: u64 size of the bank, zeros up to byte 256, the bank (BKHD, DIDX, DATA, HIRC), 8 bytes. Made from the
game's files: never commit or upload the output from here.
"""
import argparse
import struct
import sys
import wave
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
from quest_sets import Sets  # noqa: E402

BANK = (0xD9952DD5B4F69AEC, 0x03F1464DB1FE49B5)
BANK_FILE = f"{BANK[0]:016x}.{BANK[1]:016x}"  # in <work>/combat
MEDIA, SOUND = 3952609482, 0xBC9DAB4F  # the line's, the same in PC's bank
START = 256


def chunks(d):
    size, = struct.unpack_from("<Q", d)
    if START + size + 8 != len(d) or any(d[8:START]):
        raise ValueError("not a Quest bank resource")
    at, out = START, {}
    while at < START + size:
        n, = struct.unpack_from("<I", d, at + 4)
        out[bytes(d[at:at + 4])] = (at + 8, n)
        at += 8 + n
    return out


def index(d, c):
    at, n = c[b"DIDX"]
    return {m: (p, o, z) for p in range(at, at + n, 12) for m, o, z in [struct.unpack_from("<III", d, p)]}


def wem(old, wav):
    """The old line's header (16-bit PCM) with the samples of `wav`."""
    with wave.open(str(wav)) as w:
        samples = w.readframes(w.getnframes())
        form = w.getnchannels(), w.getsampwidth(), w.getframerate()
    fmt = old.index(b"fmt ") + 8
    tag, channels, rate = struct.unpack_from("<HHI", old, fmt)
    data = old.index(b"data")
    if tag != 0xFFFE or form != (channels, 2, rate) or data + 8 + struct.unpack_from("<I", old, data + 4)[0] != len(old):
        raise ValueError("the line is not PCM of the same form as the old one")
    new = bytearray(old[:data + 4] + struct.pack("<I", len(samples)) + samples)
    struct.pack_into("<I", new, 4, len(new) - 8)
    return bytes(new)


def replace(d, wav):
    c = chunks(d)
    data, total = c[b"DATA"]
    listed = index(d, c)
    _, at, size = listed[MEDIA]
    new = wem(d[data + at:data + at + size], wav)
    # What comes after it moves by a multiple of 256, so every sound keeps its alignment.
    after = min([o for _, o, _ in listed.values() if o > at], default=total)
    grow = max(0, -(-(at + len(new) - after) // 256) * 256)
    out = bytearray(d[:data + at] + new + bytes(after + grow - at - len(new)) + d[data + after:])
    for p, o, _ in listed.values():
        if o > at:
            struct.pack_into("<I", out, p + 4, o + grow)
    struct.pack_into("<I", out, listed[MEDIA][0] + 8, len(new))
    struct.pack_into("<I", out, data - 4, total + grow)
    struct.pack_into("<Q", out, 0, len(out) - START - 8)
    # The sound object: type 2, u32 size, id, codec, u8 storage, media, u32 its size.
    p = out.index(struct.pack("<I", SOUND), chunks(out)[b"HIRC"][0])
    if out[p - 5] != 2 or struct.unpack_from("<II", out, p + 9) != (MEDIA, size):
        raise ValueError("the line's sound object is not the known one")
    struct.pack_into("<I", out, p + 13, len(new))
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work", type=Path, required=True)
    ap.add_argument("--line", type=Path, required=True)
    a = ap.parse_args()
    old = Sets(a.work).addon.read(BANK)
    new = replace(old, a.line)
    was, now, cw, cn = index(old, chunks(old)), index(new, chunks(new)), chunks(old), chunks(new)
    for m, (_, o, z) in was.items():
        _, p, y = now[m]
        if m != MEDIA and old[cw[b"DATA"][0] + o:][:z] != new[cn[b"DATA"][0] + p:][:y]:
            sys.exit(f"sound {m} would change too")
    (a.work / "combat" / BANK_FILE).write_bytes(new)
    print(f"the CIRCUIT BREAKER line is in the bank ({len(old)} -> {len(new)} bytes); its other {len(was) - 1} sounds are untouched")


if __name__ == "__main__":
    main()
