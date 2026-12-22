"""python -m unittest runtime/tools/test_quest_profile.py"""
import contextlib
import io
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import quest_profile as q  # noqa: E402

OLD = """H format=1 start=2026-01-01 10:00:00
S t=5.0 place=menu1 frames=90 ms=1000 period=11111 late=0 cpu=5000
V t=5.5 fps=45 hz=90 app=3.5 temp=41.0
M t=5.6 free=1800
S t=9.0 place=lobby1 frames=30 ms=1000 period=11111 late=30 lost.shader-compile=600000 lost.game-cpu=66000 pipes=40
F t=9.1 ms=140.0 cause=shader-compile cpu=9000 pipe=1000 pipe2=120000
E t=9.2 what=player-join ms=0
"""
NEW = """S t=10.0 place=lobby1 frames=60 ms=1000 period=11111 late=20 lost.gpu=300000 pipes=2
F t=10.1 ms=30.0 cause=gpu
nonsense
S t=11.0 place=lobby1 frames=9"""


class Test(unittest.TestCase):
    def run_on(self, *args):
        with tempfile.TemporaryDirectory() as d:
            for n, t in (("frames.1.log", OLD), ("frames.log", NEW), ("runtime.log", "S t=1 place=x frames=1\n")):
                with open(os.path.join(d, n), "w") as f:
                    f.write(t)
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(q.main([d, *args]), 0)
            return out.getvalue()

    def test_ranking_oldest_file_first(self):
        t = self.run_on()
        self.assertLess(t.index("shader-compile"), t.index("gpu "))
        self.assertIn("180 frames in 3 s, 50 late, 1.0 s lost", t)
        self.assertIn("lobby1: 2 s, 45.0 FPS on average, worst second 30 FPS", t)
        self.assertIn("42 shader pipelines made; app GPU 3.5 ms", t)
        self.assertIn("player-join x1", t)
        self.assertIn("140 ms at 9.1 s: shader-compile (game CPU 9 ms, pipelines 1 + 120 ms", t)

    def test_json(self):
        import json
        j = json.loads(self.run_on("--json"))
        self.assertEqual(j["ranked_ms"][0], ["shader-compile", 600.0])

    def test_nothing_there(self):
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(q.main([d]), 1)


if __name__ == "__main__":
    unittest.main()
