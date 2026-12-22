"""python -I test_quest_slim.py [<slim.cpp, built>]: the polygon reducer takes out what is not seen and nothing else."""
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

SOURCE = Path(__file__).resolve().parent / "quest_packs"
sys.path.insert(0, str(SOURCE))
import slim  # noqa: E402

EXE = None
N = 21  # vertices on a side


def grid(change=lambda v, x, y: None, tolerance=0.001, shared=False):
    """A sheet of 2 x 2 m in 800 triangles, facing z, its picture laid over it once"""
    v = np.zeros((N * N, slim.WIDE), "<f4")
    y, x = (a.reshape(-1).astype("<f4") / (N - 1) for a in np.mgrid[0:N, 0:N])
    v[:, 0], v[:, 1], v[:, 5], v[:, 6], v[:, 9], v[:, 10:18] = 2 * x, 2 * y, 1, 1, 1, 200
    v[:, 18], v[:, 19], v[:, 20], v[:, 21] = x, y, x, y
    change(v, x, y)
    a = (np.arange(N - 1)[:, None] * N + np.arange(N - 1)).reshape(-1)
    t = np.concatenate([np.stack([a, a + 1, a + N], 1), np.stack([a + 1, a + N + 1, a + N], 1)]).astype("<u4")
    return struct.pack("<2If", len(v), len(t), tolerance) + v.tobytes() + t.tobytes() + bytes([shared]) * len(v)


def left(*jobs):
    return [None if t is None else len(t) for t in slim.run(EXE, list(jobs))[0]]


class Slim(unittest.TestCase):
    def test_a_flat_sheet_needs_few_triangles(self):
        self.assertLess(left(grid())[0], 20)

    def test_what_shows_stays(self):
        def bump(v, x, y):
            v[:, 2] = np.where((x == 0.5) & (y == 0.5), 0.01, 0)

        def spot(v, x, y):
            v[(x == 0.5) & (y == 0.5), 10] = 100

        def light(v, x, y):
            v[(x == 0.5) & (y == 0.5), 18] += 0.02

        def picture(v, x, y):
            v[(x == 0.5) & (y == 0.5), 20] += 0.02

        def shine(v, x, y):
            v[(x == 0.5) & (y == 0.5), 3] = 0.5
        for change in (bump, spot, light, picture, shine):
            t, = slim.run(EXE, [grid(change)])[0]
            self.assertIn(N * (N // 2) + N // 2, t, change.__name__)

    def test_a_round_surface_keeps_its_shape(self):
        def round_(v, x, y):
            v[:, 2] = np.sqrt(9 - (v[:, 0] - 1) ** 2 - (v[:, 1] - 1) ** 2)
            n = np.stack([v[:, 0] - 1, v[:, 1] - 1, v[:, 2]], 1) / 3
            v[:, 3:6] = n
        fine, coarse = left(grid(round_, 0.0001), grid(round_, 0.02))
        self.assertIsNone(fine)
        self.assertLess(coarse, 400)

    def test_an_edge_other_draws_share_stays(self):
        t, = slim.run(EXE, [grid(shared=True)])[0]
        side = {i for i in range(N * N) if i % N in (0, N - 1) or i // N in (0, N - 1)}
        self.assertLessEqual(side, set(t.reshape(-1).tolist()))

    def test_the_audit_sees_a_hole(self):
        job = grid()
        with tempfile.TemporaryDirectory() as d:
            jobs, out = Path(d) / "jobs", Path(d) / "out"
            jobs.write_bytes(struct.pack("<I", 1) + job)
            out.write_bytes(struct.pack("<II3I", 1, 1, 0, N - 1, N * N - 1))  # half of the sheet
            self.assertNotEqual(subprocess.run([EXE, "audit", jobs, out], capture_output=True).returncode, 0)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        if len(sys.argv) > 1:
            EXE = sys.argv.pop(1)
        else:
            EXE = str(Path(tmp) / "slim.exe")
            subprocess.run(["g++", "-std=c++20", "-O2", str(SOURCE / "slim.cpp"), "-o", EXE], check=True)
        unittest.main(exit=False)
