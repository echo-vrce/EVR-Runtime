"""python -I test_quest_decimate.py <decimate.cpp, built>: the light chassis keep their shape, their holes and their pictures."""
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

EXE = None
VERTEX = np.dtype([("p", "<f4", 3), ("n", "<f4", 3), ("uv", "<f4", 2), ("importance", "<f4"), ("chart", "<u4"),
                   ("joints", "u1", 4), ("weights", "u1", 4)])
N = 21  # vertices on a side


def sheet(change=lambda v, x, y: None, keep=lambda x, y: True):
    """A sheet of 1 x 1 m in 800 triangles, facing z, on one joint; triangles whose middle `keep` refuses are left out"""
    y, x = (a.reshape(-1) / (N - 1) for a in np.mgrid[0:N, 0:N])
    v = np.zeros(N * N, VERTEX)
    v["p"][:, 0], v["p"][:, 1], v["n"][:, 2], v["uv"][:, 0], v["uv"][:, 1] = x, y, 1, x, y
    v["importance"], v["joints"][:, 0], v["weights"][:, 0] = 1, 7, 255
    change(v, x, y)
    a = (np.arange(N - 1)[:, None] * N + np.arange(N - 1)).reshape(-1)
    t = np.concatenate([np.stack([a, a + 1, a + N], 1), np.stack([a + 1, a + N + 1, a + N], 1)])
    m = np.c_[x, y][t].mean(1)
    return v, t[[keep(*p) for p in m]]


def lighter(v, t, *targets):
    with tempfile.TemporaryDirectory() as d:
        src, dst = Path(d) / "in", Path(d) / "out"
        src.write_bytes(struct.pack("<3I", len(v), len(t), len(targets)) + v.tobytes() + t.astype("<u4").tobytes()
                        + struct.pack(f"<{len(targets)}I", *targets))
        subprocess.run([EXE, str(src), str(dst)], check=True, stdout=subprocess.DEVNULL)
        b, at, out = dst.read_bytes(), 0, []
    for _ in targets:
        n, = struct.unpack_from("<I", b, at)
        out.append(np.frombuffer(b, "<u4", 3 * n, at + 8).reshape(-1, 3))
        at += 8 + 12 * n
    assert at == len(b)
    return out


def area(v, t):
    p = v["p"][t].astype(float)
    return np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])[:, 2].sum() / 2


class Decimate(unittest.TestCase):
    def test_a_flat_sheet_needs_few_triangles(self):
        v, t = sheet()
        a, b = lighter(v, t, 200, 10)
        self.assertTrue(190 <= len(a) <= 200 and len(b) <= 10)
        self.assertAlmostEqual(area(v, b), 1, 4)  # and still covers all of it

    def test_the_same_input_gives_the_same_output(self):
        v, t = sheet(lambda v, x, y: v["p"].__setitem__((slice(None), 2), 0.1 * np.sin(7 * x) * y))
        self.assertTrue(np.array_equal(lighter(v, t, 150)[0], lighter(v, t, 150)[0]))

    def test_a_hole_stays_open(self):  # Jack's eyes shine through one
        v, t = sheet(keep=lambda x, y: not (0.4 < x < 0.6 and 0.4 < y < 0.6))
        b, = lighter(v, t, 24)
        p = v["p"][b][:, :, :2].astype(float)
        c = np.array([0.5, 0.5])
        d = [np.cross(p[:, k] - c, p[:, (k + 1) % 3] - c) for k in range(3)]
        self.assertFalse(((d[0] > 1e-9) & (d[1] > 1e-9) & (d[2] > 1e-9)).any())
        self.assertAlmostEqual(area(v, b), 0.96, 2)

    def test_a_bump_that_matters_stays(self):
        def bump(v, x, y):
            v["p"][:, 2] = np.where((x == 0.5) & (y == 0.5), 0.02, 0)
        v, t = sheet(bump)
        self.assertIn(N * (N // 2) + N // 2, lighter(v, t, 40)[0])

    def test_no_triangle_lies_in_two_pieces_of_the_picture(self):
        v, t = sheet()
        right = v.copy()
        right["chart"], right["uv"] = 1, right["uv"] + 5
        m = v["p"][t].mean(1)[:, 0] > 0.5
        both = np.concatenate([v, right])
        t = np.where(m[:, None], t + len(v), t)
        for b in lighter(both, t, 100, 20):
            self.assertTrue((np.ptp(both["chart"][b].astype(int), axis=1) == 0).all())
            self.assertAlmostEqual(area(both, b), 1, 3)

    def test_what_moves_apart_is_not_joined(self):
        def joints(v, x, y):
            v["joints"][x > 0.5, 0] = 8
        v, t = sheet(joints)
        b, = lighter(v, t, 60)
        bend = v["joints"][:, 0][b]
        crossing = v["p"][b][np.ptp(bend.astype(int), axis=1) > 0]
        self.assertTrue(len(crossing) and np.ptp(crossing[:, :, 0], axis=1).max() < 0.2)


if __name__ == "__main__":
    EXE = str(Path(sys.argv.pop(1)).resolve())
    unittest.main()
