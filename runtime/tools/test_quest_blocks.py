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


if __name__ == "__main__":
    unittest.main()
