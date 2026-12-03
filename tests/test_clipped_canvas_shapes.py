# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""Every drawing call on a ClippedCanvas stays inside its clip.

Each case draws a shape that crosses the clip's edge and checks that no pixel
outside the clip changed and that something inside it did. It runs against the
pure-Python package and, with PYGRAPHICS_TEST_NATIVE=1, the compiled module.
"""

import unittest
from array import array

import _env  # noqa: F401
from pygraphics import RGB565, Area, ClippedCanvas, FrameBuffer

SIZE = 40
CLIP = Area(10, 10, 20, 20)
BACKGROUND = 0x1234
INK = 0xFFFF


def make_fb():
    fb = FrameBuffer(bytearray(SIZE * SIZE * 2), SIZE, SIZE, RGB565)
    fb.fill(BACKGROUND)
    return fb


def sprite():
    src = FrameBuffer(bytearray(30 * 30 * 2), 30, 30, RGB565)
    src.fill(INK)
    return src


def sprite_with_key():
    # A 2-pixel border of the key colour around ink, so a keyed blit has holes.
    src = sprite()
    src.rect(0, 0, 30, 30, BACKGROUND)
    return src


def raw_rgb565(w, h):
    return bytes([INK & 0xFF, INK >> 8]) * (w * h)


# name -> function drawing on a ClippedCanvas, a shape bigger than CLIP and
# centred on it, so every edge of the clip is crossed.
CASES = {
    "pixel": lambda cc: [cc.pixel(x, 20, INK) for x in range(5, 35)],
    "fill": lambda cc: cc.fill(INK),
    "fill_rect": lambda cc: cc.fill_rect(5, 5, 30, 30, INK),
    "hline": lambda cc: cc.hline(2, 20, 36, INK),
    "vline": lambda cc: cc.vline(20, 2, 36, INK),
    "line": lambda cc: cc.line(3, 4, 37, 33, INK),
    "line_horizontal": lambda cc: cc.line(2, 20, 37, 20, INK),
    "rect_outline": lambda cc: cc.rect(5, 15, 30, 10, INK),
    "rect_filled": lambda cc: cc.rect(5, 5, 30, 30, INK, True),
    "round_rect_outline": lambda cc: cc.round_rect(5, 14, 30, 12, 4, INK),
    "round_rect_filled": lambda cc: cc.round_rect(5, 5, 30, 30, 8, INK, True),
    "circle_outline": lambda cc: cc.circle(20, 20, 14, INK),
    "circle_filled": lambda cc: cc.circle(20, 20, 14, INK, True),
    "ellipse_outline": lambda cc: cc.ellipse(20, 20, 16, 12, INK),
    "ellipse_filled": lambda cc: cc.ellipse(20, 20, 16, 12, INK, True),
    "arc": lambda cc: cc.arc(20, 20, 12, 0, 360, INK),
    "triangle_outline": lambda cc: cc.triangle(3, 36, 37, 36, 20, 3, INK),
    "triangle_filled": lambda cc: cc.triangle(3, 36, 37, 36, 20, 3, INK, True),
    "poly_outline": lambda cc: cc.poly(0, 0, array("h", [4, 20, 20, 4, 36, 20, 20, 36]), INK),
    "poly_filled": lambda cc: cc.poly(0, 0, array("h", [4, 20, 20, 4, 36, 20, 20, 36]), INK, True),
    "polygon": lambda cc: cc.polygon([(-16, 0), (0, -16), (16, 0), (0, 16)], 20, 20, INK),
    "gradient_rect": lambda cc: cc.gradient_rect(4, 4, 32, 32, 0xF800, 0x001F),
    "blit": lambda cc: cc.blit(sprite(), 5, 5),
    "blit_key": lambda cc: cc.blit(sprite_with_key(), 5, 5, BACKGROUND),
    "blit_rect": lambda cc: cc.blit_rect(raw_rgb565(30, 30), 5, 5, 30, 30),
    "blit_transparent": lambda cc: cc.blit_transparent(raw_rgb565(30, 30), 5, 5, 30, 30, 0x0001),
    "blit_alpha": lambda cc: cc.blit_alpha(bytes([255]) * 900, 5, 5, 30, 30, INK),
    "text": lambda cc: cc.text("Wide text", 2, 16, INK, 2),
    "text8": lambda cc: cc.text8("Wide text", 2, 16, INK, 2),
    "text14": lambda cc: cc.text14("Wide text", 2, 12, INK, 2),
    "text16": lambda cc: cc.text16("Wide text", 2, 12, INK, 2),
}


class TestClippedCanvasShapes(unittest.TestCase):
    def check(self, name):
        fb = make_fb()
        cc = ClippedCanvas(fb, CLIP)
        CASES[name](cc)
        outside = []
        inside = 0
        for y in range(SIZE):
            for x in range(SIZE):
                changed = fb.pixel(x, y) != BACKGROUND
                if CLIP.contains(x, y):
                    inside += changed
                elif changed:
                    outside.append((x, y))
        self.assertEqual(outside[:5], [], "%s drew outside the clip" % name)
        self.assertGreater(inside, 0, "%s drew nothing inside the clip" % name)


def _add(name):
    def test(self):
        self.check(name)

    setattr(TestClippedCanvasShapes, "test_" + name, test)


for _name in CASES:
    _add(_name)


if __name__ == "__main__":
    unittest.main()
