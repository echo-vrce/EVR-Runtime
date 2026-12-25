"""sight.py: a cell's sight spreads to the cells around it, an empty table is refused, and what counts as a wall of combat's
rooms.  python runtime/tools/test_quest_sight.py"""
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

    # More different rows than a table may have: neighbours become one, and no cell loses anything it sees.
    seen = np.random.default_rng(2).integers(0, 2, (cells, PIECES)).astype("u1")
    write(d, seen, done)
    was, sight.MOST_ROWS = sight.MOST_ROWS, 12
    try:
        t = sight.table(d)
    finally:
        sight.MOST_ROWS = was
    rows, index = struct.unpack_from("<I", t, 40)[0], np.frombuffer(t, "<u2", cells, 44 + 24 * PIECES)
    many = np.unpackbits(np.frombuffer(t, "u1", rows * 2, 44 + 24 * PIECES + 2 * cells).reshape(rows, 2), axis=1, bitorder="little")
    assert rows == 12 and index[at(3, 2, 2)] == 0xFFFF
    for i in np.flatnonzero(done):
        assert (many[index[i], :PIECES] >= seen[i]).all(), i


def model(first, far):
    """A model of 3 meshes with a draw each (solid, not solid, another detail's), as combat_walls reads it. first: mesh, meshes"""
    raw = bytearray(1000 + 152 * 3 + 112 * 3 + 24)
    for i in range(3):
        struct.pack_into("<2I", raw, 1000 + 152 * i + 52, i, 1)  # mesh i: draw i
        struct.pack_into("<I", raw, 1456 + 112 * i + 40, 1 if i == 1 else 0)  # its material
        struct.pack_into("<2I", raw, 1456 + 112 * i + 76, 3, 3)  # the second of its two triangles
    struct.pack_into("<2Q", raw, 1792, 70, 71)
    rows = [struct.pack("<2I4f", *first, 0, 0, 10, 10), struct.pack("<2I4f", 2, 1, 10, 10, far, far)]
    struct.pack_into("<Q", raw, 0x2B8, 48)
    return bytes(raw) + b"".join(rows) + bytes(8)


corner = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0]], float)
stands = {1: (100, 1), 2: (100, 2 * F.HIDDEN), 3: (300, 0.5), 4: (300, 0.2), 5: (99, 1)}  # piece: how far its model is drawn, its size
at = {e: (0, 0, 0, 1, 10 * e, 0, 0, size, size, size) for e, (_, size) in stands.items()}
fakes = {"placed_models": lambda raw: {e: e for e in stands}, "Actors": lambda raw: types.SimpleNamespace(get=at.get),
         "_tables": lambda raw: [(1000, 3, 456), (1456, 3, 336), None, None, None, (1700, 0, 92)],
         "model_meshes": lambda raw: [0, 1, 2],
         "triangles": lambda gpu, i: np.array([corner + 1000, corner + [0, 0, i]])}
kept = {n: getattr(F, n) for n in fakes}
was = sight.blocks.solid
try:
    for n, f in fakes.items():
        setattr(F, n, f)
    sight.blocks.solid = lambda read: lambda m: m == 70
    room = struct.pack("<4I", 0, 0, 1, 0)[:12] + np.arange(10, dtype="<f4").tobytes()
    walls, look = sight.combat_walls(lambda k: model((0, 2), stands[k[1]][0]) if k[0] == F.MODEL else room if k[0] == sight.CELLS[0] else b"")
finally:
    sight.blocks.solid = was
    for n, f in kept.items():
        setattr(F, n, f)
assert (look == np.arange(10)).all()
assert len(walls) == 2, len(walls)  # not the hidden piece, nor the two that end within the lobby
assert (walls[0] == corner + [10, 0, 0]).all() and (walls[1] == corner / 2 + [30, 0, 0]).all()  # one solid triangle, the nearest detail, in place
print("ok")
