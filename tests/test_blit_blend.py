# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""Tests for ``blit_blend``: a colour buffer through its own alpha buffer, scaled and rotated.

Runs against the pure-Python package and, with PYGRAPHICS_TEST_NATIVE=1, the
compiled module. In native mode the last class also loads the pure-Python
package beside it and checks the two draw the same pixels.
"""

import math
import random
import struct
import sys
import unittest

import _env  # noqa: F401
import pygraphics
from pygraphics import (
    GS8,
    MONO_VLSB,
    RGB565,
    RGB888,
    Area,
    ClippedCanvas,
    FrameBuffer,
)

BPP = {RGB565: 2, RGB888: 3, GS8: 1}
BACKGROUND = {RGB565: 0x1234, RGB888: 0x336699, GS8: 0x40}
CHANNELS = {
    RGB565: ((11, 0x1F), (5, 0x3F), (0, 0x1F)),
    RGB888: ((16, 0xFF), (8, 0xFF), (0, 0xFF)),
    GS8: ((0, 0xFF),),
}
FORMATS = (RGB565, RGB888, GS8)


def mix(fmt, src, old, a):
    """The blend, written out channel by channel."""
    out = 0
    for shift, top in CHANNELS[fmt]:
        out |= ((((src >> shift) & top) * a + ((old >> shift) & top) * (255 - a) + 127) // 255) << shift
    return out


def effective(a, opacity):
    return a if opacity == 255 else (a * opacity + 127) // 255


def colour(fmt, k):
    """A distinct source colour for pixel number k."""
    if fmt == RGB565:
        return (k * 2713 + 1) & 0xFFFF
    if fmt == RGB888:
        return (k * 1234567 + 0x010203) & 0xFFFFFF
    return (k * 37 + 3) & 0xFF


def pack(fmt, colours):
    out = bytearray()
    for c in colours:
        if fmt == RGB565:
            out += bytes((c & 0xFF, c >> 8))
        elif fmt == RGB888:
            out += bytes((c >> 16, (c >> 8) & 0xFF, c & 0xFF))
        else:
            out.append(c)
    return bytes(out)


def source(fmt, w, h):
    """w*h distinct colours as rows, and the packed bytes."""
    rows = [[colour(fmt, y * w + x) for x in range(w)] for y in range(h)]
    return rows, pack(fmt, [c for row in rows for c in row])


def make(fmt, w, h, fill=None, module=pygraphics):
    fb = module.FrameBuffer(bytearray(w * h * BPP[fmt]), w, h, fmt)
    fb.fill(BACKGROUND[fmt] if fill is None else fill)
    return fb


def pixels(fb):
    return [[fb.pixel(x, y) for x in range(fb.width)] for y in range(fb.height)]


def rot_ccw(rows, turns):
    for _ in range(turns % 4):
        h, w = len(rows), len(rows[0])
        rows = [[rows[j][w - 1 - i] for j in range(h)] for i in range(w)]
    return rows


class TestUnscaled(unittest.TestCase):
    def test_alpha_none_copies_the_pixels(self):
        for fmt in FORMATS:
            rows, buf = source(fmt, 5, 4)
            fb = make(fmt, 9, 8)
            area = fb.blit_blend(buf, None, 2, 3, 5, 4)
            self.assertEqual(area, Area(2, 3, 5, 4), fmt)
            for y in range(4):
                for x in range(5):
                    self.assertEqual(fb.pixel(2 + x, 3 + y), rows[y][x], (fmt, x, y))
            self.assertEqual(fb.pixel(1, 3), BACKGROUND[fmt])
            self.assertEqual(fb.pixel(7, 3), BACKGROUND[fmt])

    def test_every_alpha_matches_the_formula(self):
        for fmt in FORMATS:
            rows, buf = source(fmt, 256, 1)
            alpha = bytes(range(256))
            fb = make(fmt, 256, 1)
            fb.blit_blend(buf, alpha, 0, 0, 256, 1)
            for a in range(256):
                self.assertEqual(fb.pixel(a, 0), mix(fmt, rows[0][a], BACKGROUND[fmt], a), (fmt, a))

    def test_alpha_0_128_255(self):
        for fmt in FORMATS:
            rows, buf = source(fmt, 3, 1)
            fb = make(fmt, 3, 1)
            fb.blit_blend(buf, bytes((0, 128, 255)), 0, 0, 3, 1)
            self.assertEqual(fb.pixel(0, 0), BACKGROUND[fmt])
            self.assertEqual(fb.pixel(1, 0), mix(fmt, rows[0][1], BACKGROUND[fmt], 128))
            self.assertEqual(fb.pixel(2, 0), rows[0][2])

    def test_opacity_scales_every_alpha(self):
        for fmt in FORMATS:
            rows, buf = source(fmt, 4, 1)
            alpha = bytes((0, 100, 200, 255))
            for opacity in (0, 1, 77, 128, 254, 255):
                fb = make(fmt, 4, 1)
                area = fb.blit_blend(buf, alpha, 0, 0, 4, 1, opacity=opacity)
                for x in range(4):
                    a = effective(alpha[x], opacity)
                    self.assertEqual(fb.pixel(x, 0), mix(fmt, rows[0][x], BACKGROUND[fmt], a), (fmt, opacity, x))
                if opacity == 0:
                    self.assertEqual(area, Area(0, 0, 0, 0))

    def test_opacity_without_alpha(self):
        rows, buf = source(GS8, 2, 1)
        fb = make(GS8, 2, 1)
        fb.blit_blend(buf, None, 0, 0, 2, 1, opacity=100)
        self.assertEqual(fb.pixel(1, 0), mix(GS8, rows[0][1], BACKGROUND[GS8], 100))

    def test_rgb565_source_is_little_endian(self):
        fb = make(RGB565, 1, 1, 0)
        fb.blit_blend(b"\x00\xf8", None, 0, 0, 1, 1)
        self.assertEqual(fb.pixel(0, 0), 0xF800)

    def test_rgb888_source_is_r_g_b(self):
        fb = make(RGB888, 1, 1, 0)
        fb.blit_blend(b"\x10\x20\x30", None, 0, 0, 1, 1)
        self.assertEqual(fb.pixel(0, 0), 0x102030)

    def test_empty_source_returns_an_empty_area(self):
        fb = make(GS8, 4, 4)
        before = bytes(fb.buffer)
        for w, h in ((0, 0), (0, 3), (3, 0)):
            self.assertEqual(fb.blit_blend(b"", None, 1, 1, w, h), Area(0, 0, 0, 0))
        self.assertEqual(bytes(fb.buffer), before)

    def test_accepts_any_buffer_type(self):
        rows, buf = source(GS8, 3, 1)
        for kind in (bytes, bytearray, memoryview):
            fb = make(GS8, 3, 1)
            fb.blit_blend(kind(buf), kind(b"\xff\xff\xff"), 0, 0, 3, 1)
            self.assertEqual([fb.pixel(x, 0) for x in range(3)], rows[0])

    def test_strided_framebuffer(self):
        rows, buf = source(RGB565, 4, 2)
        fb = FrameBuffer(bytearray(6 * 2 * 2), 4, 2, RGB565, 6)
        fb.fill(0)
        fb.blit_blend(buf, None, 0, 0, 4, 2)
        self.assertEqual(pixels(fb), rows)

    def test_areas_off_returns_none(self):
        fb = FrameBuffer(bytearray(16), 4, 4, GS8, areas=False)
        self.assertIsNone(fb.blit_blend(b"\xff" * 4, None, 0, 0, 2, 2))

    def test_scale_one_and_angle_zero_spelled_out_is_the_same(self):
        rows, buf = source(RGB565, 5, 4)
        a = make(RGB565, 9, 8)
        b = make(RGB565, 9, 8)
        a.blit_blend(buf, None, 1, 1, 5, 4)
        b.blit_blend(buf, None, 1, 1, 5, 4, scale=1.0, scale_y=1.0, angle=0.0, opacity=255)
        self.assertEqual(bytes(a.buffer), bytes(b.buffer))
        b = make(RGB565, 9, 8)
        b.blit_blend(buf, None, 1, 1, 5, 4, 1, 1, 360)
        self.assertEqual(bytes(a.buffer), bytes(b.buffer))


class TestExactTransforms(unittest.TestCase):
    W = 5
    H = 3

    def draw(self, fmt, **kw):
        rows, buf = source(fmt, self.W, self.H)
        fb = make(fmt, 14, 14)
        area = fb.blit_blend(buf, None, 1, 2, self.W, self.H, **kw)
        return rows, fb, area

    def cut(self, fb, w, h):
        return [[fb.pixel(1 + x, 2 + y) for x in range(w)] for y in range(h)]

    def test_quarter_turns_are_exact(self):
        for fmt in FORMATS:
            for turns, angle in ((0, 0), (1, 90), (2, 180), (3, 270), (1, -270), (3, -90), (0, 360), (1, 450)):
                rows, fb, area = self.draw(fmt, angle=angle)
                want = rot_ccw(rows, turns)
                self.assertEqual(area, Area(1, 2, len(want[0]), len(want)), (fmt, angle))
                self.assertEqual(self.cut(fb, len(want[0]), len(want)), want, (fmt, angle))

    def test_quarter_turns_survive_a_30_bit_float(self):
        # CircuitPython's OBJ_REPR_C floats drop the 2 low mantissa bits of every
        # result. Feed the pure-Python conversion numbers that do the same; the
        # native module converts in C, where plain floats are all there is to test.

        def f30(x):
            bits = struct.unpack("<I", struct.pack("<f", x))[0] & ~3
            return struct.unpack("<f", struct.pack("<I", bits))[0]

        class Float30(float):
            def __mul__(self, other):
                return Float30(f30(float.__mul__(self, other)))

            __rmul__ = __mul__

            def __truediv__(self, other):
                return Float30(f30(float.__truediv__(self, other)))

        pure = hasattr(pygraphics, "_blend")
        if not pure:
            Float30 = float  # noqa: N806
        else:
            self.assertEqual(int(Float30(90) * f30(65536 / 360)), 16383)  # the old order misses
        for turns, angle in ((1, 90), (2, 180), (3, 270), (0, 360), (3, -90)):
            if pure:
                self.assertEqual(pygraphics._blend.angle_to_u(Float30(angle)), angle * 65536 // 360, angle)
            for fmt in FORMATS:
                rows, fb, area = self.draw(fmt, angle=Float30(angle))
                want = rot_ccw(rows, turns)
                self.assertEqual(area, Area(1, 2, len(want[0]), len(want)), (fmt, angle))
                self.assertEqual(self.cut(fb, len(want[0]), len(want)), want, (fmt, angle))

    def test_flips(self):
        for fmt in FORMATS:
            rows, fb, area = self.draw(fmt, scale=-1.0, scale_y=1.0)
            self.assertEqual(self.cut(fb, self.W, self.H), [row[::-1] for row in rows])
            rows, fb, area = self.draw(fmt, scale=1.0, scale_y=-1.0)
            self.assertEqual(self.cut(fb, self.W, self.H), rows[::-1])
            # With no scale_y, a negative scale flips both ways.
            rows, fb, area = self.draw(fmt, scale=-1.0)
            self.assertEqual(self.cut(fb, self.W, self.H), rot_ccw(rows, 2))

    def test_flip_then_turn(self):
        rows, fb, area = self.draw(RGB565, scale=-1.0, scale_y=1.0, angle=90)
        want = rot_ccw([row[::-1] for row in rows], 1)
        self.assertEqual(self.cut(fb, self.H, self.W), want)

    def test_whole_scales_repeat_pixels(self):
        for fmt in FORMATS:
            rows, fb, area = self.draw(fmt, scale=2)
            want = [[rows[y // 2][x // 2] for x in range(2 * self.W)] for y in range(2 * self.H)]
            self.assertEqual(area, Area(1, 2, 2 * self.W, 2 * self.H))
            self.assertEqual(self.cut(fb, 2 * self.W, 2 * self.H), want)

    def test_scale_y_alone(self):
        rows, fb, area = self.draw(GS8, scale_y=3.0)
        want = [[rows[y // 3][x] for x in range(self.W)] for y in range(3 * self.H)]
        self.assertEqual(area, Area(1, 2, self.W, 3 * self.H))
        self.assertEqual(self.cut(fb, self.W, 3 * self.H), want)

    def test_scale_x_and_y_differ(self):
        rows, fb, area = self.draw(GS8, scale=2.0, scale_y=0.5 * 2)
        self.assertEqual(area, Area(1, 2, 2 * self.W, self.H))

    def test_half_scale_picks_every_other_pixel(self):
        rows, buf = source(GS8, 8, 6)
        fb = make(GS8, 8, 8)
        area = fb.blit_blend(buf, None, 0, 0, 8, 6, scale=0.5)
        self.assertEqual(area, Area(0, 0, 4, 3))
        for y in range(3):
            for x in range(4):
                self.assertEqual(fb.pixel(x, y), rows[2 * y + 1][2 * x + 1])

    def test_zero_scale_draws_nothing(self):
        rows, buf = source(GS8, 3, 3)
        for kw in ({"scale": 0.0}, {"scale_y": 0.0}, {"scale": 0.0, "angle": 33}):
            fb = make(GS8, 6, 6)
            before = bytes(fb.buffer)
            self.assertEqual(fb.blit_blend(buf, None, 1, 1, 3, 3, **kw), Area(0, 0, 0, 0))
            self.assertEqual(bytes(fb.buffer), before)

    def test_alpha_turns_with_the_colour(self):
        rows, buf = source(GS8, 3, 2)
        alpha = bytes((255, 0, 128, 0, 255, 64))
        arows = [[255, 0, 128], [0, 255, 64]]
        fb = make(GS8, 6, 6)
        fb.blit_blend(buf, alpha, 0, 0, 3, 2, angle=90)
        want_c = rot_ccw(rows, 1)
        want_a = rot_ccw(arows, 1)
        for y in range(3):
            for x in range(2):
                self.assertEqual(fb.pixel(x, y), mix(GS8, want_c[y][x], BACKGROUND[GS8], want_a[y][x]), (x, y))


class TestArbitraryAngles(unittest.TestCase):
    def bbox(self, w, h, sx, sy, angle):
        t = math.radians(angle)
        c, s = abs(math.cos(t)), abs(math.sin(t))
        return math.ceil(w * sx * c + h * sy * s), math.ceil(w * sx * s + h * sy * c)

    def test_bounding_box_matches_the_formula(self):
        for angle in (30, 45, -37, 135, 200, 1000):
            for w, h, sx, sy in ((10, 6, 1.0, 1.0), (7, 9, 2.0, 1.5), (12, 5, -1.5, 0.75)):
                _, buf = source(GS8, w, h)
                fb = make(GS8, 100, 100)
                area = fb.blit_blend(buf, None, 0, 0, w, h, scale=sx, scale_y=sy, angle=angle)
                bw, bh = self.bbox(w, h, abs(sx), abs(sy), angle)
                self.assertLessEqual(abs(area.w - bw), 1, (angle, w, h, area, bw))
                self.assertLessEqual(abs(area.h - bh), 1, (angle, w, h, area, bh))

    def test_area_is_the_box_placed_at_x_y(self):
        _, buf = source(GS8, 10, 6)
        fb = make(GS8, 60, 60)
        area = fb.blit_blend(buf, None, 7, 9, 10, 6, angle=30)
        self.assertEqual((area.x, area.y), (7, 9))

    def test_solid_picture_keeps_its_area_and_centre(self):
        for angle in (30, 45, -37):
            fb = make(GS8, 60, 60, 0)
            fb.blit_blend(b"\xff" * (20 * 10), None, 10, 10, 20, 10, angle=angle)
            drawn = [(x, y) for y in range(60) for x in range(60) if fb.pixel(x, y)]
            self.assertLess(abs(len(drawn) - 200), 30, (angle, len(drawn)))
            cx = sum(x for x, _ in drawn) / len(drawn)
            cy = sum(y for _, y in drawn) / len(drawn)
            t = math.radians(angle)
            bw = math.ceil(20 * abs(math.cos(t)) + 10 * abs(math.sin(t)))
            bh = math.ceil(20 * abs(math.sin(t)) + 10 * abs(math.cos(t)))
            self.assertLess(abs(cx + 0.5 - (10 + bw / 2)), 1.0, (angle, cx))
            self.assertLess(abs(cy + 0.5 - (10 + bh / 2)), 1.0, (angle, cy))

    def test_positive_angle_turns_counter_clockwise(self):
        # A bright column on the right edge swings up for a positive angle, down for a negative one.
        w, h = 20, 8
        buf = bytes(255 if x >= w - 3 else 0 for y in range(h) for x in range(w))
        alpha = buf
        for angle, up in ((30, True), (-37, False), (60, True)):
            fb = make(GS8, 60, 60, 0)
            fb.blit_blend(bytes((200,)) * (w * h), alpha, 10, 10, w, h, angle=angle)
            points = [(x, y) for y in range(60) for x in range(60) if fb.pixel(x, y)]
            self.assertTrue(points)
            area_cy = 10 + (w * abs(math.sin(math.radians(angle))) + h * math.cos(math.radians(angle))) / 2
            mean_y = sum(y for _, y in points) / len(points)
            if up:
                self.assertLess(mean_y, area_cy, angle)
            else:
                self.assertGreater(mean_y, area_cy, angle)

    def test_transparent_corners_stay_untouched(self):
        # Opaque everywhere: the corners of the bounding box lie outside the turned picture.
        for fmt in FORMATS:
            _, buf = source(fmt, 12, 12)
            fb = make(fmt, 30, 30)
            area = fb.blit_blend(buf, None, 3, 3, 12, 12, angle=45)
            for cx, cy in ((3, 3), (3 + area.w - 1, 3), (3, 3 + area.h - 1), (3 + area.w - 1, 3 + area.h - 1)):
                self.assertEqual(fb.pixel(cx, cy), BACKGROUND[fmt], (fmt, cx, cy))

    def test_arbitrary_angle_blends_through_alpha(self):
        fmt = RGB888
        _, buf = source(fmt, 9, 9)
        alpha = bytes(((x * 29 + y * 17) & 0xFF) for y in range(9) for x in range(9))
        fb = make(fmt, 24, 24)
        before = pixels(fb)
        fb.blit_blend(buf, alpha, 2, 2, 9, 9, angle=30, opacity=200)
        after = pixels(fb)
        changed = sum(1 for y in range(24) for x in range(24) if before[y][x] != after[y][x])
        self.assertGreater(changed, 20)
        # Each changed pixel is the blend of some source pixel at some effective alpha.
        possible = {
            mix(fmt, colour(fmt, k), BACKGROUND[fmt], effective(alpha[k], 200)) for k in range(81)
        }
        for y in range(24):
            for x in range(24):
                if before[y][x] != after[y][x]:
                    self.assertIn(after[y][x], possible, (x, y))

    def test_all_formats_and_a_huge_angle_agree_with_the_reduced_one(self):
        for fmt in FORMATS:
            _, buf = source(fmt, 7, 5)
            a = make(fmt, 20, 20)
            b = make(fmt, 20, 20)
            a.blit_blend(buf, None, 2, 2, 7, 5, angle=30)
            b.blit_blend(buf, None, 2, 2, 7, 5, angle=30 + 360 * 5)
            self.assertEqual(bytes(a.buffer), bytes(b.buffer))


class TestClipping(unittest.TestCase):
    """Drawing near an edge equals drawing on a bigger framebuffer and cropping."""

    SIZE = 16
    PAD = 20

    def reference(self, fmt, buf, alpha, x, y, w, h, **kw):
        big = make(fmt, self.SIZE + 2 * self.PAD, self.SIZE + 2 * self.PAD)
        big.blit_blend(buf, alpha, x + self.PAD, y + self.PAD, w, h, **kw)
        return [[big.pixel(self.PAD + i, self.PAD + j) for i in range(self.SIZE)] for j in range(self.SIZE)]

    def test_all_four_edges_and_corners(self):
        w, h = 9, 7
        alpha = bytes(((i * 53) & 0xFF) | 1 for i in range(w * h))
        for fmt in FORMATS:
            _, buf = source(fmt, w, h)
            for kw in ({}, {"angle": 30}, {"scale": 1.5, "angle": -37}, {"angle": 90, "opacity": 180}):
                for x, y in ((-5, 4), (12, 4), (4, -4), (4, 11), (-5, -4), (13, 12), (-30, 3), (3, 40)):
                    fb = make(fmt, self.SIZE, self.SIZE)
                    area = fb.blit_blend(buf, alpha, x, y, w, h, **kw)
                    self.assertEqual(pixels(fb), self.reference(fmt, buf, alpha, x, y, w, h, **kw), (fmt, kw, x, y))
                    if area.w:
                        self.assertTrue(area.x >= 0 and area.x + area.w <= self.SIZE, area)
                        self.assertTrue(area.y >= 0 and area.y + area.h <= self.SIZE, area)

    def test_returns_the_clipped_area(self):
        _, buf = source(GS8, 10, 10)
        fb = make(GS8, 16, 16)
        self.assertEqual(fb.blit_blend(buf, None, -4, 12, 10, 10), Area(0, 12, 6, 4))
        self.assertEqual(fb.blit_blend(buf, None, 12, -3, 10, 10), Area(12, 0, 4, 7))

    def test_completely_outside_returns_an_empty_area(self):
        _, buf = source(GS8, 4, 4)
        fb = make(GS8, 8, 8)
        before = bytes(fb.buffer)
        for x, y in ((-4, 0), (8, 0), (0, -4), (0, 8), (-100, -100), (100, 100)):
            self.assertEqual(fb.blit_blend(buf, None, x, y, 4, 4), Area(0, 0, 0, 0), (x, y))
        self.assertEqual(bytes(fb.buffer), before)


class TestClippedCanvas(unittest.TestCase):
    SIZE = 40
    CLIP = Area(10, 10, 20, 20)

    def setUp(self):
        self.fmt = RGB565

    def run_case(self, x, y, w, h, alpha=True, **kw):
        _, buf = source(self.fmt, w, h)
        al = bytes(((i * 41) & 0xFF) | 2 for i in range(w * h)) if alpha else None
        plain = make(self.fmt, self.SIZE, self.SIZE)
        plain.blit_blend(buf, al, x, y, w, h, **kw)
        fb = make(self.fmt, self.SIZE, self.SIZE)
        before = pixels(fb)
        result = ClippedCanvas(fb, self.CLIP).blit_blend(buf, al, x, y, w, h, **kw)
        return before, pixels(plain), pixels(fb), result

    def check(self, *args, **kw):
        before, plain, got, result = self.run_case(*args, **kw)
        c = self.CLIP
        for yy in range(self.SIZE):
            for xx in range(self.SIZE):
                inside = c.x <= xx < c.x + c.w and c.y <= yy < c.y + c.h
                want = plain[yy][xx] if inside else before[yy][xx]
                self.assertEqual(got[yy][xx], want, (args, kw, xx, yy))
        return result

    def test_unscaled_across_every_edge(self):
        for x, y in ((0, 0), (5, 18), (24, 5), (18, 24), (8, 8), (12, 12)):
            self.assertIsNotNone(self.check(x, y, 14, 14), (x, y))

    def test_transformed_across_every_edge(self):
        for kw in ({"angle": 30}, {"scale": 2.0}, {"scale": -1.5, "scale_y": 0.7, "angle": 77}, {"angle": 90, "opacity": 150}):
            for x, y in ((0, 0), (5, 18), (24, 5), (18, 24), (-4, -4), (12, 12)):
                self.check(x, y, 12, 9, **kw)

    def test_a_picture_inside_the_clip_is_drawn_whole(self):
        result = self.check(14, 14, 6, 5, angle=0)
        self.assertEqual(result, Area(14, 14, 6, 5))
        result = self.check(12, 12, 6, 5, angle=90)
        self.assertEqual(result, Area(12, 12, 5, 6))

    def test_returns_the_clipped_area(self):
        result = self.check(4, 4, 12, 12)
        self.assertEqual(result, Area(10, 10, 6, 6))

    def test_alpha_none(self):
        self.check(6, 6, 12, 12, alpha=False, angle=45)

    def test_no_overlap_draws_nothing(self):
        fb = make(self.fmt, self.SIZE, self.SIZE)
        before = bytes(fb.buffer)
        _, buf = source(self.fmt, 4, 4)
        cc = ClippedCanvas(fb, self.CLIP)
        self.assertIsNone(cc.blit_blend(buf, None, 0, 0, 4, 4))
        self.assertIsNone(cc.blit_blend(buf, None, 32, 32, 4, 4, angle=30))
        self.assertIsNone(cc.blit_blend(buf, None, 14, 14, 4, 4, scale=0.0))
        self.assertIsNone(cc.blit_blend(buf, None, 14, 14, 4, 4, opacity=0))
        self.assertEqual(bytes(fb.buffer), before)

    def test_errors_match_the_framebuffer(self):
        fb = make(self.fmt, self.SIZE, self.SIZE)
        cc = ClippedCanvas(fb, self.CLIP)
        for args in ((b"\x00", None, 12, 12, 4, 4), (bytes(32), b"\x00", 12, 12, 4, 4), (bytes(32), None, 12, 12, -1, 4)):
            with self.assertRaises(ValueError):
                cc.blit_blend(*args)
        with self.assertRaises(ValueError):
            cc.blit_blend(bytes(32), None, 12, 12, 4, 4, opacity=256)

    def test_module_function_on_a_clipped_canvas(self):
        fb = make(self.fmt, self.SIZE, self.SIZE)
        cc = ClippedCanvas(fb, self.CLIP)
        _, buf = source(self.fmt, 12, 12)
        self.assertEqual(pygraphics.blit_blend(cc, buf, None, 4, 4, 12, 12), Area(10, 10, 6, 6))


class TestErrors(unittest.TestCase):
    def setUp(self):
        self.fb = make(RGB565, 8, 8)

    def test_unsupported_format(self):
        fb = FrameBuffer(bytearray(64), 8, 8, MONO_VLSB)
        with self.assertRaises(ValueError):
            fb.blit_blend(bytes(8), None, 0, 0, 2, 2)

    def test_negative_size(self):
        for w, h in ((-1, 2), (2, -1)):
            with self.assertRaises(ValueError):
                self.fb.blit_blend(bytes(16), None, 0, 0, w, h)

    def test_short_buffer(self):
        with self.assertRaises(ValueError):
            self.fb.blit_blend(bytes(7), None, 0, 0, 2, 2)

    def test_short_alpha(self):
        with self.assertRaises(ValueError):
            self.fb.blit_blend(bytes(8), bytes(3), 0, 0, 2, 2)

    def test_opacity_range(self):
        for opacity in (-1, 256, 1000):
            with self.assertRaises(ValueError):
                self.fb.blit_blend(bytes(8), None, 0, 0, 2, 2, opacity=opacity)

    def test_scale_and_angle_out_of_range(self):
        for kw in ({"scale": 5000.0}, {"scale_y": -5000.0}, {"angle": 1e12}, {"scale": float("nan")}, {"angle": float("inf")}):
            with self.assertRaises(ValueError):
                self.fb.blit_blend(bytes(8), None, 0, 0, 2, 2, **kw)

    def test_a_failed_call_draws_nothing(self):
        before = bytes(self.fb.buffer)
        with self.assertRaises(ValueError):
            self.fb.blit_blend(bytes(7), None, 0, 0, 2, 2)
        self.assertEqual(bytes(self.fb.buffer), before)

    def test_module_function_needs_a_canvas(self):
        with self.assertRaises(TypeError):
            pygraphics.blit_blend(object(), bytes(8), None, 0, 0, 2, 2)

    def test_module_function_matches_the_method(self):
        _, buf = source(RGB565, 4, 4)
        a = make(RGB565, 8, 8)
        b = make(RGB565, 8, 8)
        area_a = a.blit_blend(buf, None, 1, 1, 4, 4, scale=1.5, angle=30, opacity=200)
        area_b = pygraphics.blit_blend(b, buf, None, 1, 1, 4, 4, scale=1.5, angle=30, opacity=200)
        self.assertEqual(area_a, area_b)
        self.assertEqual(bytes(a.buffer), bytes(b.buffer))


@unittest.skipUnless(_env.USE_NATIVE, "needs the compiled module beside the pure-Python package")
class TestPureParity(unittest.TestCase):
    """The compiled module and the pure-Python package draw the same pixels."""

    @classmethod
    def setUpClass(cls):
        import importlib.util
        import os
        import sys

        folder = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "lib", "pygraphics")
        spec = importlib.util.spec_from_file_location(
            "pygraphics_pure", os.path.join(folder, "__init__.py"), submodule_search_locations=[folder]
        )
        cls.pure = importlib.util.module_from_spec(spec)
        sys.modules["pygraphics_pure"] = cls.pure
        spec.loader.exec_module(cls.pure)

    def test_implementations_differ(self):
        self.assertEqual(pygraphics.implementation(), "native_cmod")
        self.assertEqual(self.pure.implementation(), "pygraphics_python")

    def test_unrolled_rgb565_rows_preserve_odd_edges_and_stride(self):
        _, buf = source(RGB565, 57, 13)
        for scale in (1.2, 1.5, 720 / 301, 0.9, -1.2):
            for x in (-4, 1, 2, 60):
                result = []
                for mod in (pygraphics, self.pure):
                    dst = bytearray(b"\x34\x12" * (65 * 21))
                    fb = mod.FrameBuffer(dst, 61, 21, RGB565, 65)
                    fb.blit_blend(buf, None, x, -2, 57, 13, scale, 1.5)
                    result.append(dst)
                self.assertEqual(*result, (scale, x))

    def test_axis_scaled_rgb565_matches_the_reference(self):
        for w, h, scale in ((17, 11, 1.2), (31, 19, 720 / 301), (8, 8, 9), (19, 11, 0.9),
                            (9, 5, -2.25), (11, 8, 0.125), (12, 8, 1.0)):
            _, buf = source(RGB565, w, h)
            alpha = bytes((k * 17) % 256 for k in range(w * h))
            for mask in (None, alpha):
                for opacity in (255, 187):
                    for x, y in ((-5, -2), (1, 3)):
                        result = []
                        for mod in (pygraphics, self.pure):
                            dst = bytearray(b"\x34\x12" * (51 * 36))
                            fb = mod.FrameBuffer(dst, 43, 36, RGB565, 51)
                            fb.blit_blend(memoryview(b"x" + buf)[1:], mask, x, y, w, h,
                                          scale, scale, 0, opacity)
                            result.append(dst)
                        self.assertEqual(*result, (w, h, scale, mask is None, opacity, x, y))

    def test_opaque_copy_from_the_framebuffer_itself_matches_the_reference(self):
        # One row whose source overlaps its destination, either side of it.
        for scale in (1.0, 1.5):
            for offset in (0, 2, 6):
                for x in (0, 1, 3, 6):
                    result = []
                    for mod in (pygraphics, self.pure):
                        dst = bytearray(bytes(range(256)) * 3)
                        fb = mod.FrameBuffer(dst, 24, 16, RGB565)
                        fb.blit_blend(memoryview(dst)[offset: offset + 24], None, x, 0, 12, 1, scale)
                        result.append(dst)
                    self.assertEqual(*result, (scale, offset, x))

    def test_random_calls_agree(self):
        rng = random.Random(1234)
        for n in range(400):
            fmt = rng.choice(FORMATS)
            w, h = rng.randint(0, 14), rng.randint(0, 14)
            _, buf = source(fmt, max(w, 1), max(h, 1))
            buf = buf[: w * h * BPP[fmt]]
            alpha = bytes(rng.randrange(256) for _ in range(w * h)) if rng.random() < 0.7 else None
            kw = {}
            if rng.random() < 0.7:
                kw["scale"] = rng.choice((1.0, 0.5, 1.5, 2.0, -1.0, -0.75, 2.5, 0.3))
            if rng.random() < 0.3:
                kw["scale_y"] = rng.choice((1.0, 0.5, -2.0, 1.25))
            if rng.random() < 0.8:
                kw["angle"] = rng.choice((0, 90, 180, 270, 30, 45, -37, 61.5, 123.456, -200, 719, 1e5 / 7))
            if rng.random() < 0.4:
                kw["opacity"] = rng.randrange(256)
            x, y = rng.randint(-16, 28), rng.randint(-16, 28)
            native = make(fmt, 22, 20)
            pure = make(fmt, 22, 20, module=self.pure)
            a = native.blit_blend(buf, alpha, x, y, w, h, **kw)
            b = pure.blit_blend(buf, alpha, x, y, w, h, **kw)
            self.assertEqual((a.x, a.y, a.w, a.h), (b.x, b.y, b.w, b.h), (n, fmt, w, h, x, y, kw))
            self.assertEqual(bytes(native.buffer), bytes(pure.buffer), (n, fmt, w, h, x, y, kw))

    def test_clipped_canvas_agrees(self):
        rng = random.Random(99)
        clip = (6, 5, 11, 9)
        for n in range(150):
            fmt = rng.choice(FORMATS)
            w, h = rng.randint(1, 12), rng.randint(1, 12)
            _, buf = source(fmt, w, h)
            alpha = bytes(rng.randrange(256) for _ in range(w * h))
            kw = {"scale": rng.choice((1.0, 0.5, 1.5, -1.0)), "angle": rng.choice((0, 30, 90, -37, 211))}
            x, y = rng.randint(-6, 18), rng.randint(-6, 16)
            native = make(fmt, 22, 20)
            pure = make(fmt, 22, 20, module=self.pure)
            a = ClippedCanvas(native, Area(*clip)).blit_blend(buf, alpha, x, y, w, h, **kw)
            b = self.pure.ClippedCanvas(pure, self.pure.Area(*clip)).blit_blend(buf, alpha, x, y, w, h, **kw)
            self.assertEqual(None if a is None else (a.x, a.y, a.w, a.h), None if b is None else (b.x, b.y, b.w, b.h), (n, kw))
            self.assertEqual(bytes(native.buffer), bytes(pure.buffer), (n, fmt, w, h, x, y, kw))


class TestBatch(unittest.TestCase):
    def test_mixed_batch_matches_immediate_drawing(self):
        mask = bytes([0, 128, 255, 170] * 3)
        for fmt in FORMATS:
            _, buf = source(fmt, 4, 3)
            actual, expected = (FrameBuffer(bytearray(14 * 10 * BPP[fmt]), 10, 10, fmt, 14)
                                for _ in range(2))
            actual.blit_batch([(2, -2, 1, 13, 7, 12, 1, None), (buf, mask, 2, 3, 4, 3),
                               (1, -2, 3, 10, 4, 55, 0, None), (3, 5, 4, 3, 0, 70, 0, None),
                               (3, 4, 1, 2, 0, 91, 1, None), (2, 0, 0, 7, 6, 88, 0, None),
                               (4, -1, 2, 4, 3, 211, 0, mask), (buf, None, 5, 4, 4, 3, 127)])
            expected.rect(-2, 1, 13, 7, 12, True)
            expected.blit_blend(buf, mask, 2, 3, 4, 3)
            expected.line(-2, 3, 10, 4, 55)
            expected.circle(5, 4, 3, 70)
            expected.circle(4, 1, 2, 91, True)
            expected.rect(0, 0, 7, 6, 88)
            expected.blit_alpha(mask, -1, 2, 4, 3, 211)
            expected.blit_blend(buf, None, 5, 4, 4, 3, opacity=127)
            self.assertEqual(bytes(actual.buffer), bytes(expected.buffer))

    def test_mixed_batch_rejects_short_or_overflowing_masks_and_unknown_shapes(self):
        fb = make(RGB565, 4, 4)
        for op, w in ((4, 2), (4, 65536), (5, 1)):
            with self.assertRaises(ValueError):
                fb.blit_batch([(op, 0, 0, w, 65536 if w > 2 else 1, 77, 0, b"x")])

    def test_batch_rejects_every_kind_outside_one_to_four(self):
        # 4294967298 is 2 + 2**32: a build that truncates the kind would draw a rectangle.
        for kind in (0, 5, -1, 4294967298, 2 ** 64 + 2, 2 ** 70):
            fb = make(RGB565, 4, 4)
            before = bytes(fb.buffer)
            with self.assertRaises(ValueError, msg=kind):
                fb.blit_batch([(kind, 0, 0, 3, 3, 77, 1, None)])
            self.assertEqual(before, bytes(fb.buffer), kind)

    def test_batch_reads_the_mask_after_converting_every_field(self):
        # MicroPython reads a list record in place, so a field's __int__ can swap the
        # mask. The mask must be taken after every integer, as a 6-field record does.
        if sys.implementation.name != "micropython" or pygraphics.implementation() == "pygraphics_python":
            self.skipTest("only the MicroPython native module reads a record in place")

        class Swaps:
            def __init__(self, row, mask, value):
                self.row, self.mask, self.value = row, mask, value

            def __int__(self):
                self.row[7] = self.mask
                return self.value

        full = bytes([255]) * 4
        for field in range(1, 7):
            row = [4, 0, 0, 2, 2, 77, 0, bytes(4)]
            row[field] = Swaps(row, full, row[field])
            fb, expected = make(RGB565, 4, 4), make(RGB565, 4, 4)
            fb.blit_batch([row])
            expected.blit_alpha(full, 0, 0, 2, 2, 77)
            self.assertEqual(bytes(expected.buffer), bytes(fb.buffer), field)

    def test_batch_mask_may_be_empty_when_nothing_is_drawn(self):
        for fmt in FORMATS:
            for mask in (bytearray(), b"", memoryview(bytearray())):
                for w, h in ((0, 0), (0, 3), (3, 0)):
                    fb = make(fmt, 4, 4)
                    before = bytes(fb.buffer)
                    fb.blit_batch([(4, 1, 1, w, h, 77, 0, mask)])
                    self.assertEqual(before, bytes(fb.buffer), (fmt, w, h))
        with self.assertRaises(ValueError):
            make(RGB565, 4, 4).blit_batch([(4, 0, 0, 1, 1, 77, 0, bytearray())])

    def test_batch_mask_accepts_the_sizes_blit_alpha_accepts(self):
        for fmt in FORMATS:
            for x, y, w, h in ((-32760, 1, 32768, 1), (1, -32760, 1, 32768), (0, 0, 40000, 0)):
                mask = bytes([200]) * (w * h)
                actual, expected = make(fmt, 6, 4), make(fmt, 6, 4)
                actual.blit_batch([(4, x, y, w, h, 99, 0, mask)])
                expected.blit_alpha(mask, x, y, w, h, 99)
                self.assertEqual(bytes(expected.buffer), bytes(actual.buffer), (fmt, x, y, w, h))

    def test_order_clipping_stride_and_opacity(self):
        for fmt in FORMATS:
            _, buf = source(fmt, 4, 3)
            mask = bytes((0, 71, 255, 128)) * 3
            commands = [(buf, mask, -1, -1, 4, 3), [buf, None, 1, 1, 4, 3, 98],
                        (buf, mask, 3, 2, 4, 3, 170), (buf, mask, 5, 0, 4, 3)]
            expected = bytearray([79] * (7 * 4 * BPP[fmt]))
            actual = bytearray(expected)
            ref = FrameBuffer(expected, 5, 4, fmt, 7)
            dst = FrameBuffer(actual, 5, 4, fmt, 7)
            for row in commands:
                ref.blit_blend(*row[:6], opacity=row[6] if len(row) == 7 else 255)
            self.assertIsNone(dst.blit_batch([]))
            self.assertIsNone(dst.blit_batch(commands))
            self.assertEqual(expected, actual)

    def test_packed_lanes_match_independent_channels(self):
        rng = random.Random(74)
        for opacity in (1, 92, 254, 255):
            src = [rng.randrange(65536) for _ in range(4096)]
            old = [rng.randrange(65536) for _ in src]
            mask = bytes(range(256)) * 16
            buf = memoryview(b"!" + pack(RGB565, src))[1:]
            dst = bytearray(pack(RGB565, old))
            fb = FrameBuffer(dst, 256, 16, RGB565, areas=False)
            fb.blit_batch(((buf, mask, 0, 0, 256, 16, opacity),))
            self.assertEqual(dst, pack(RGB565, [mix(RGB565, s, d, effective(a, opacity))
                                                for s, d, a in zip(src, old, mask, strict=True)]))

    def test_runs_end_on_changes_to_either_colour_or_alpha(self):
        src = [0xFFFF] * 9 + [0xF800] * 10
        old = [0x1234] * 7 + [0x07E0] * 12
        mask = bytes([0] * 2 + [255] * 3 + [192] * 10 + [55] * 4)
        dst = bytearray(pack(RGB565, old))
        fb = FrameBuffer(dst, len(src), 1, RGB565)
        fb.blit_batch([(pack(RGB565, src), mask, 0, 0, len(src), 1)])
        self.assertEqual(dst, pack(RGB565, [mix(RGB565, s, d, a) for s, d, a in zip(src, old, mask, strict=True)]))

    def test_reused_masks_with_empty_rows_clipping_and_stride_changes(self):
        rng = random.Random(27)
        masks = []
        for _ in range(6):
            mask = bytearray(64 * 64)
            for y in range(3, 63):
                left = y * 64 + rng.randrange(20)
                mask[left:left + 22] = bytes(rng.randrange(256) for _ in range(22))
            masks.append(mask)
        src = pack(RGB565, [rng.randrange(65536) for _ in range(64 * 64)])
        expected = bytearray([17] * (101 * 80 * 2))
        actual = bytearray(expected)
        ref = FrameBuffer(expected, 97, 80, RGB565, 101)
        dst = FrameBuffer(actual, 97, 80, RGB565, 101)
        for _ in range(2):
            rows = [(src, m, x, y, w, 64, a)
                    for x, y, w, a in ((-21, -8, 64, 255), (70, 30, 64, 142),
                                        (12, 0, 43, 255), (30, 11, 64, 255))
                    for m in masks]
            for row in rows:
                ref.blit_blend(*row[:6], opacity=row[6])
            dst.blit_batch(rows)
            self.assertEqual(actual, expected)
            masks[0][:] = b"\xff" * len(masks[0])

    def test_mask_in_destination_changes_between_draws(self):
        buf = bytearray(16)
        fb = FrameBuffer(buf, 8, 1, RGB565)
        row = (b"\xff" * 8, memoryview(buf)[:4], 4, 0, 4, 1)
        fb.blit_batch([row, (b"\xff" * 4, None, 0, 0, 2, 1), row])
        self.assertEqual(buf[8:], b"\xff" * 8)

    def test_error_keeps_previous_draws(self):
        dst = make(RGB565, 2, 2)
        ok = (b"\xff\xff", None, 0, 0, 1, 1)
        for bad in [ok[:5], ok + (256,), (b"", None, 0, 0, 1, 1),
                    (ok[0], b"", 0, 0, 1, 1), ok[:4] + (32768, 1)]:
            with self.assertRaises(ValueError):
                dst.blit_batch([ok, bad])
            self.assertEqual(dst.pixel(0, 0), 65535)
        with self.assertRaises(TypeError):
            dst.blit_batch([1])


if __name__ == "__main__":
    unittest.main()
