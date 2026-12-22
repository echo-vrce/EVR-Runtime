"""sight.py: a cell's sight spreads to the cells around it, and an empty table is refused.  python runtime/tools/test_quest_sight.py"""
import struct
import sys
import tempfile
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "quest_packs"))
import numpy as np  # noqa: E402
import sight  # noqa: E402
import xmas_fix as F  # noqa: E402

N, PIECES = (5, 4, 3), 9


def write(d, seen, done):
    head = struct.pack("<8f", 0, 0, 0, 2, *N, PIECES)
    (d / "seen.bin").write_bytes(head + np.packbits(seen, axis=1, bitorder="little").tobytes() + done.astype("u1").tobytes())
    np.zeros(6 * PIECES, "<f4").tofile(d / "box.bin")


with tempfile.TemporaryDirectory() as tmp:
    d, cells = Path(tmp), N[0] * N[1] * N[2]
    at = lambda x, y, z: x + N[0] * (y + N[1] * z)  # noqa: E731
    seen, done = np.zeros((cells, PIECES), "u1"), np.ones(cells, "u1")
    seen[at(2, 1, 1), 8] = seen[at(0, 0, 0), 0] = 1
    done[at(3, 2, 2)] = 0
    write(d, seen, done)
    sight.grow(types.SimpleNamespace(dir=d, but_last=False))
    b = (d / "seen.bin").read_bytes()
    now = np.unpackbits(np.frombuffer(b, "u1", cells * 2, 32).reshape(cells, 2), axis=1, bitorder="little")[:, :PIECES]
    for z in range(N[2]):
        for y in range(N[1]):
            for x in range(N[0]):
                known = (x, y, z) != (3, 2, 2)
                assert now[at(x, y, z), 8] == (known and max(abs(x - 2), abs(y - 1), abs(z - 1)) <= 1), (x, y, z)
                assert now[at(x, y, z), 0] == (max(x, y, z) <= 1), (x, y, z)
    assert not now[:, 1:8].any()
    assert sight.table(d)[:4] == b"EVRV"
    write(d, seen, done)
    sight.grow(types.SimpleNamespace(dir=d, but_last=True))
    b = (d / "seen.bin").read_bytes()
    last = np.unpackbits(np.frombuffer(b, "u1", cells * 2, 32).reshape(cells, 2), axis=1, bitorder="little")[:, :PIECES]
    assert (last[:, 8] == seen[:, 8]).all() and (last[:, :8] == now[:, :8]).all()
    write(d, seen, done * 0)
    try:
        sight.table(d)
    except F.FixError:
        pass
    else:
        raise AssertionError("an empty table was made")
print("ok")
