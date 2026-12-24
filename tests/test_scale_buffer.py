# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""Tests for ``scale_buffer``: a nearest-pixel resize of a packed pixel buffer.

Runs against the pure-Python package and, with PYGRAPHICS_TEST_NATIVE=1, the
compiled module. Both are held to the reference below.
"""

import random
import unittest

import _env  # noqa: F401
import pygraphics
from pygraphics import scale_buffer


def reference(buf, w, h, nw, nh, bpp):
    """Each pixel copied from (x * w // nw, y * h // nh), one at a time."""
    out = bytearray()
    for y in range(nh):
        for x in range(nw):
            k = ((y * h) // nh * w + (x * w) // nw) * bpp
            out += buf[k : k + bpp]
    return out


def noise(n, seed):
    rng = random.Random(seed)
    return bytes(rng.getrandbits(8) for _ in range(n))


SIZES = (
    ((1, 1), (1, 1)),
    ((1, 1), (7, 5)),
    ((7, 5), (1, 1)),
    ((13, 9), (13, 9)),
    ((10, 10), (9, 9)),
    ((9, 9), (10, 10)),
    ((31, 17), (64, 3)),
    ((5, 40), (23, 11)),
    ((800, 3), (720, 2)),
    ((3, 480), (2, 432)),
)


class ScaleBufferTest(unittest.TestCase):
    def test_every_size_and_depth_matches_the_reference(self):
        for seed, ((w, h), (nw, nh)) in enumerate(SIZES):
            for bpp in (1, 2, 3, 4):
                with self.subTest(w=w, h=h, nw=nw, nh=nh, bpp=bpp):
                    buf = noise(w * h * bpp, seed)
                    out = scale_buffer(buf, w, h, nw, nh, bpp)
                    self.assertIsInstance(out, bytearray)
                    self.assertEqual(out, reference(buf, w, h, nw, nh, bpp))

    def test_takes_bytearray_and_memoryview_and_leaves_the_source(self):
        buf = noise(8 * 6 * 2, 1)
        want = reference(buf, 8, 6, 11, 4, 2)
        for source in (bytearray(buf), memoryview(bytearray(buf)), memoryview(b"\x00" + buf)[1:]):
            before = bytes(source)
            self.assertEqual(scale_buffer(source, 8, 6, 11, 4, 2), want)
            self.assertEqual(bytes(source), before)

    def test_longer_buffer_uses_only_the_first_pixels(self):
        buf = noise(4 * 4 + 9, 2)
        self.assertEqual(scale_buffer(buf, 4, 4, 6, 6, 1), reference(buf, 4, 4, 6, 6, 1))

    def test_empty_result(self):
        for nw, nh in ((0, 4), (4, 0), (0, 0)):
            self.assertEqual(scale_buffer(bytes(16), 4, 4, nw, nh, 1), bytearray())

    def test_bad_arguments_raise(self):
        cases = (
            (bytes(16), 4, 4, 2, 2, 0),
            (bytes(16), 4, 4, 2, 2, 5),
            (bytes(16), -4, 4, 2, 2, 1),
            (bytes(16), 4, 4, -2, 2, 1),
            (bytes(16), 32768, 0, 0, 0, 1),
            (bytes(16), 4, 4, 32768, 1, 1),
            (bytes(16), 4, 4, 32767, 32767, 4),
            (bytes(15), 4, 4, 2, 2, 1),
            (bytes(31), 4, 4, 2, 2, 2),
            (b"", 0, 4, 2, 2, 1),
        )
        for args in cases:
            with self.subTest(args=args[1:], length=len(args[0])), self.assertRaises(ValueError):
                scale_buffer(*args)

    def test_is_exported(self):
        self.assertIn("scale_buffer", dir(pygraphics))


if __name__ == "__main__":
    unittest.main()
