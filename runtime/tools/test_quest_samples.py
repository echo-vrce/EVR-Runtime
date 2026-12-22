import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import quest_samples as q  # noqa: E402

BIAS, SIZE = 0x7000000000, 0x10000


class Lib:
    """main 0x1000 (frame 0x20) calls mid 0x2000 (frame 0x40) calls leaf 0x3000 (none); 0x4000 measures from another register"""
    frames = {0x1000: (0x20, 0x18), 0x2000: (0x40, 0x38), 0x3000: (0, None), 0x4000: None}

    def frame(self, rva):
        return self.frames[rva & ~0xFFF]

    def called(self, rva):
        return rva & 0xFFF in (0x104, 0x204)


def record(ms, pc, lr, words, own=1):
    return struct.pack("<4I2Q", q.MAGIC, ms, len(words), own, pc, lr) + b"".join(
        struct.pack("<Q", o // 8 << 48 | a) for o, a in words.items())


class Test(unittest.TestCase):
    def walk(self, pc, lr, words):
        return q.calls(Lib(), BIAS, pc, lr, words, SIZE)

    def test_file(self):
        raw = record(5, 1, 2, {8: BIAS + 0x1104}) + record(9, 3, 4, {})
        self.assertEqual(q.samples(raw), [(5, 1, 2, {8: BIAS + 0x1104}), (9, 3, 4, {})])
        self.assertEqual(len(q.samples(raw + record(11, 1, 2, {8: 1})[:-3])), 2)  # cut off at the end
        with self.assertRaises(ValueError):
            q.samples(b"x" * 64)

    def test_leaf_uses_lr_then_the_stack(self):
        words = {0x30: BIAS + 0x1204, 0x38: BIAS + 0x1104}  # the first is a leftover
        self.assertEqual(self.walk(BIAS + 0x3010, BIAS + 0x2104, words), [0x3010, 0x2100, 0x1100])

    def test_from_the_driver(self):
        self.assertEqual(self.walk(0x1234, 0x99, {0x100: BIAS + 0x2104, 0x140: BIAS + 0x1104}), [0x2100, 0x1100])
        self.assertEqual(self.walk(0x1234, 0x99, {}), [])

    def test_unknown_frame_goes_on_with_the_next_call(self):
        self.assertEqual(self.walk(BIAS + 0x4000, 0, {0x10: BIAS + 0x2222, 0x18: BIAS + 0x1104}), [0x4000, 0x1100])

    def test_unwind_rows(self):  # sub sp; stp x29, x30: size 32 with lr 8 below the frame's end
        rows = []
        first = q.Library._run(b"\x0c\x1f\x00", 0, 3, 1, -8, 0, None, [])
        q.Library._run(bytes([0x44, 0x0E, 0x20, 0x9E, 0x01, 0x48, 0x0E, 0x00, 0xDE]), 0, 9, 1, -8, 0x1000, first, rows)
        self.assertEqual(rows, [(0x1000, (31, 0, None)), (0x1004, (31, 32, -8)), (0x100C, (31, 0, None))])


if __name__ == "__main__":
    unittest.main()
