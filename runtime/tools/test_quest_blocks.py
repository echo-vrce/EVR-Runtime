"""python -m unittest runtime/tools/test_quest_blocks.py: the triangles' new order holds the same triangles, block by block."""
import sys
import unittest
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent / "quest_packs"))
import blocks  # noqa: E402


class Blocks(unittest.TestCase):
    def test_sizes_are_those_of_the_groups(self):
        rng = np.random.default_rng(3)
        for n in (1, 255, 256, 257, 511, 513, 1000, 7986, 31536):
            c = rng.random((n, 3)) * (30, 2, 40)
            g = blocks.grouped(c, np.arange(n))
            self.assertEqual([len(x) for x in g], blocks.sizes(n))
            self.assertEqual(sorted(np.concatenate(g).tolist()), list(range(n)))
            self.assertLessEqual(max(blocks.sizes(n)), blocks.BLOCK)

    def test_groups_are_near_together(self):
        c = np.random.default_rng(5).random((8192, 3)) * (30, 2, 40)
        for g in blocks.grouped(c, np.arange(8192)):
            self.assertLess(float(np.prod((c[g].max(0) - c[g].min(0))[[0, 2]])), 80)

    def test_a_levels_own_draws(self):
        """Both versions' triangles in every block, in the order they have; a sky and a name used twice stay out"""
        many = 1000
        tri = np.random.default_rng(7).random((many, 3, 3))
        meshes = {0: tri, 1: tri + 5, 2: tri * 1000, 3: tri}
        raw = b"".join(int(n).to_bytes(8, "little") + bytes(144) for n in (11, 12, 13, 12))

        class Draws:
            mesh = 0

            def __init__(self, r, gpu, model):
                self.raw = r
                self.rows = [(0, 0, 0, 0, 0, 1500), (0, 0, 0, 0, 1500, 1500)] + [(i, 0, 0, 0, 0, 3000) for i in (1, 2, 3)]
        kept = blocks.Draws, blocks.F.meshes, blocks.F.triangles
        try:
            blocks.Draws, blocks.F.meshes, blocks.F.triangles = Draws, lambda r: [0, 1, 2, 3], lambda gpu, i: meshes[i] + gpu
            out = blocks.level_draws([(raw, 0), (raw, 1)])
            self.assertRaises(blocks.F.FixError, blocks.level_draws, [(raw, 0), (raw + b"x", 1)])
        finally:
            blocks.Draws, blocks.F.meshes, blocks.F.triangles = kept
        self.assertEqual([k for k, _ in out], [(11, 0, 1500), (11, 1500, 1500)])
        for part, (_, parts) in enumerate(out):
            self.assertEqual([len(p[0]) for p in parts], blocks.sizes(500))
            for v in (0, 1):
                self.assertTrue((np.concatenate([p[v] for p in parts]) == tri[part * 500:][:500] + v).all())


if __name__ == "__main__":
    unittest.main()
