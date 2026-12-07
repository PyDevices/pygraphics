#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""A canvas that isn't a FrameBuffer works the same in every build.

Covers ``pygraphics.blit`` onto a ClippedCanvas or a duck-typed canvas, the
``_areas`` switch on a duck-typed canvas, and ``ClippedCanvas.scroll`` moving
only the clipped area.

Runs under unittest discovery and on its own under MicroPython:
``micropython tests/test_canvas_edges.py``.
"""

import _env  # noqa: F401  (must precede the pygraphics import)
import pygraphics
from pygraphics import RGB565, Area, ClippedCanvas, FrameBuffer

SIZE = 32


class Duck:
    """A canvas with no FrameBuffer base: size, pixel, fill_rect and blit_rect."""

    def __init__(self, areas=None):
        self.fb = FrameBuffer(bytearray(SIZE * SIZE * 2), SIZE, SIZE, RGB565)
        self.width = SIZE
        self.height = SIZE
        if areas is not None:
            self._areas = areas

    def pixel(self, x, y, c=None):
        if c is None:
            return self.fb.pixel(x, y)
        self.fb.pixel(x, y, c)

    def fill_rect(self, x, y, w, h, c):
        self.fb.fill_rect(x, y, w, h, c)

    def blit_rect(self, buf, x, y, w, h):
        self.fb.blit_rect(buf, x, y, w, h)


def source():
    src = FrameBuffer(bytearray(8 * 8 * 2), 8, 8, RGB565)
    for y in range(8):
        for x in range(8):
            src.pixel(x, y, 0x1000 + y * 8 + x)
    return src


def grid():
    fb = FrameBuffer(bytearray(SIZE * SIZE * 2), SIZE, SIZE, RGB565)
    for y in range(SIZE):
        for x in range(SIZE):
            fb.pixel(x, y, 1 + y * SIZE + x)
    return fb


def pixels(fb):
    return [fb.pixel(x, y) for y in range(SIZE) for x in range(SIZE)]


# Module-level blit takes a ClippedCanvas, and draws only inside its clip.
fb = FrameBuffer(bytearray(SIZE * SIZE * 2), SIZE, SIZE, RGB565)
clip = ClippedCanvas(fb, Area(0, 0, 5, 5))
pygraphics.blit(clip, source(), 2, 2)
expect = FrameBuffer(bytearray(SIZE * SIZE * 2), SIZE, SIZE, RGB565)
expect.blit(source(), 2, 2)
for y in range(SIZE):
    for x in range(SIZE):
        want = expect.pixel(x, y) if x < 5 and y < 5 else 0
        assert fb.pixel(x, y) == want, ("clipped blit", x, y)

# ... and a duck-typed canvas, with the same pixels as a FrameBuffer.
duck = Duck()
pygraphics.blit(duck, source(), 3, 4)
direct = FrameBuffer(bytearray(SIZE * SIZE * 2), SIZE, SIZE, RGB565)
pygraphics.blit(direct, source(), 3, 4)
assert pixels(duck.fb) == pixels(direct), "duck blit"

# A duck-typed canvas that turns areas off gets None back; otherwise an Area.
assert isinstance(pygraphics.rect(Duck(), 0, 0, 4, 4, 1), Area)
assert isinstance(pygraphics.rect(Duck(areas=True), 0, 0, 4, 4, 1), Area)
quiet = Duck(areas=False)
assert pygraphics.rect(quiet, 0, 0, 4, 4, 1) is None
assert pygraphics.fill_rect(quiet, 0, 0, 4, 4, 1) is None
assert pygraphics.line(quiet, 0, 0, 9, 9, 1) is None
assert pygraphics.circle(quiet, 10, 10, 4, 1) is None
assert pygraphics.blit(quiet, source(), 3, 4) is None
assert pygraphics.text8(quiet, "a", 0, 0, 1) is None
assert quiet.fb.pixel(0, 0) == 1, "areas off still draws"

# ClippedCanvas.scroll moves the clip's contents and nothing outside it.
CLIP = Area(8, 6, 14, 12)
for dx, dy in ((3, 0), (-3, 0), (0, 2), (0, -2), (3, -2), (-4, 5), (20, 1), (0, 0)):
    fb = grid()
    before = pixels(fb)
    ClippedCanvas(fb, CLIP).scroll(dx, dy)
    for y in range(SIZE):
        for x in range(SIZE):
            want = before[y * SIZE + x]
            inside = CLIP.x <= x < CLIP.x + CLIP.w and CLIP.y <= y < CLIP.y + CLIP.h
            sx, sy = x - dx, y - dy
            if inside and CLIP.x <= sx < CLIP.x + CLIP.w and CLIP.y <= sy < CLIP.y + CLIP.h:
                want = before[sy * SIZE + sx]
            assert fb.pixel(x, y) == want, ("scroll", dx, dy, x, y)

# A clip that hangs off the canvas scrolls only the part that is on it.
fb = grid()
before = pixels(fb)
ClippedCanvas(fb, Area(SIZE - 6, SIZE - 6, 20, 20)).scroll(-2, -2)
for y in range(SIZE):
    for x in range(SIZE):
        if x < SIZE - 6 or y < SIZE - 6:
            assert fb.pixel(x, y) == before[y * SIZE + x], ("off-canvas clip", x, y)
assert fb.pixel(SIZE - 6, SIZE - 6) == before[(SIZE - 4) * SIZE + SIZE - 4]

print("test_canvas_edges: ok")
