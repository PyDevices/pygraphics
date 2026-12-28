# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""A line with an end point at the int extremes returns, and draws what a walk from its start would (#151).

``line`` used to loop forever once an end point was at INT_MAX (the compiled
module's counter overflowed) or took billions of steps to cross a canvas it
only touched at one corner (the pure package). The draw runs in a child
interpreter under ``timeout``, so a regression fails the test where it would
otherwise hang the run. Runs against whichever implementation ``_env`` picks,
as ``line``, as a ``blit_batch`` line record and through a ``ClippedCanvas``.
"""

import os
import sys
import unittest

try:
    import subprocess
except ImportError:  # MicroPython
    subprocess = None

import _env  # noqa: F401
import pygraphics
from pygraphics import GS8, Area, ClippedCanvas, FrameBuffer

W, H = 40, 30
TOP = 2**31 - 1
BOTTOM = -(2**31)
SECONDS = 20
LAST_AREA = [None]
EDGE = 1 << 28
HOW = ("line", "blit_batch", "clipped")

# (x0, y0, x1, y1, whether the line crosses the canvas).
EXTREMES = (
    (TOP - 1, 0, TOP, 1, False),  # the report
    (0, 0, TOP, TOP, True),
    (BOTTOM, BOTTOM, TOP, TOP, True),
    (TOP, TOP, BOTTOM, BOTTOM, True),
    (BOTTOM, 5, TOP, 20, True),
    (TOP, 20, BOTTOM, 5, True),
    (3, BOTTOM, 20, TOP, True),
    (20, TOP, 3, BOTTOM, True),
    (-30, -10, TOP, 12, False),
    (0, 0, 0, TOP, True),
    (0, BOTTOM, 0, TOP, True),
    (BOTTOM, 7, TOP, 7, True),
    (TOP, 7, BOTTOM, 7, True),
    (-1, 0, -1, TOP, False),
    (0, TOP, W, TOP, False),
)
# Lines of ordinary size, some starting far off the canvas, which must draw
# what a plain walk from the first end point draws.
ORDINARY = (
    (0, 0, 39, 29), (39, 29, 0, 0), (0, 29, 39, 0), (5, 3, 6, 25), (30, 2, 4, 3),
    (-50, -20, 90, 60), (90, 60, -50, -20), (-7, 40, 60, -11), (-1000, 4, 1000, 26),
    (12, -9000, 31, 9000), (-5000, -4999, 5000, 5000), (-4000, 17, 4001, 3), (20, 15, 20, 15),
    (8, 8, 9, 8), (-900, -300, 70, 35), (60, 41, -300, -2),
    # Just under and just over 16384 from the origin, where the compiled module changes its walk.
    (-16384, 7, 16384, 22), (-16385, 7, 16384, 22), (-16384, 7, 16385, 22), (16384, 22, -16385, 7),
    (5, -16384, 22, 16384), (5, -16385, 22, 16384), (22, 16385, 5, -16384),
    (-16384, -16384, 16384, 16384), (-16385, -16385, 16384, 16384), (-16384, 3, 16384, 3),
    (-16385, 3, 16384, 3), (9, -16385, 9, 16384),
)


def python_package():
    return pygraphics.implementation() == "pygraphics_python"


def walk(x0, y0, x1, y1, clipped=False):
    """Every canvas pixel of a plain walk from the first end point, by the rule of the code that draws it."""
    out = set()
    if python_package() and not clipped:
        # The pure package's walk: an error term of 2 * dy - dx, then the end point.
        dx, dy = abs(x1 - x0), abs(y1 - y0)
        sx, sy = (1 if x1 > x0 else -1), (1 if y1 > y0 else -1)
        steep = dy > dx
        if steep:
            x0, y0, dx, dy, sx, sy = y0, x0, dy, dx, sy, sx
        e = 2 * dy - dx
        for _ in range(dx):
            out.add((y0, x0) if steep else (x0, y0))
            while e >= 0:
                y0 += sy
                e -= 2 * dx
            x0 += sx
            e += 2 * dy
        out.add((x1, y1))
        return {(x, y) for x, y in out if 0 <= x < W and 0 <= y < H}
    # The compiled module's walk: Bresenham from the lower end on the long axis.
    steep = abs(y1 - y0) > abs(x1 - x0)
    if steep:
        x0, y0, x1, y1 = y0, x0, y1, x1
    if x0 > x1:
        x0, x1, y0, y1 = x1, x0, y1, y0
    dx, dy = x1 - x0, abs(y1 - y0)
    err = dx // 2
    for x in range(x0, x1 + 1):
        out.add((y0, x) if steep else (x, y0))
        err -= dy
        if err < 0:
            y0 += 1 if y1 > y0 else -1
            err += dx
    return {(x, y) for x, y in out if 0 <= x < W and 0 <= y < H}


def near(case, pixels):
    """Every pixel lies within one pixel of the ideal line and between its end points."""
    x0, y0, x1, y1 = case
    for x, y in pixels:
        cross = (y - y0) * (x1 - x0) - (x - x0) * (y1 - y0)
        if abs(cross) > max(abs(x1 - x0), abs(y1 - y0)):
            return False
        if not (min(x0, x1) <= x <= max(x0, x1) and min(y0, y1) <= y <= max(y0, y1)):
            return False
    return True


def draw(case, how):
    fb = FrameBuffer(bytearray(W * H), W, H, GS8)
    area = None
    if how == "blit_batch":
        fb.blit_batch([(1, case[0], case[1], case[2], case[3], 255, 0, None)])
    elif how == "clipped":
        area = ClippedCanvas(fb, Area(0, 0, W, H)).line(*case, 255)
    else:
        area = fb.line(*case, 255)
    LAST_AREA[0] = area
    return {(i % W, i // W) for i, v in enumerate(fb.buffer) if v}


def covers(pixels):
    """The area the last draw returned (if it returned one) lies within +-2**28 and holds every pixel drawn."""
    area = LAST_AREA[0]
    if area is None:
        return True
    if area.w < 1 or area.h < 1 or abs(area.x) > EDGE or abs(area.y) > EDGE or area.x + area.w > EDGE + 1 or area.y + area.h > EDGE + 1:
        return False
    return all(area.x <= x < area.x + area.w and area.y <= y < area.y + area.h for x, y in pixels)


def child():
    """Draw every case both ways and print what is wrong. Exits 1 if anything is."""
    bad = []
    for case in ORDINARY:
        for how in HOW:
            got = draw(case, how)
            if got != walk(*case, clipped=how == "clipped"):
                bad.append("%s %r drew other pixels than a plain walk" % (how, case))
            elif not covers(got):
                bad.append("%s %r returned an area that misses a pixel it drew" % (how, case))
    for *case, crosses in EXTREMES:
        for how in HOW:
            got = draw(tuple(case), how)
            if bool(got) != crosses:
                bad.append("%s %r drew %d pixels" % (how, tuple(case), len(got)))
            elif not covers(got):
                bad.append("%s %r returned an area that misses a pixel it drew, or is out of range" % (how, tuple(case)))
            elif not near(case, got):
                bad.append("%s %r drew pixels off the line" % (how, tuple(case)))
    for line in bad:
        print(line)
    print("child failed" if bad else "child ok")
    sys.exit(1 if bad else 0)


class TestLineExtremes(unittest.TestCase):
    def test_extreme_and_ordinary_lines_draw_the_walk_and_return(self):
        if sys.implementation.name == "micropython" and python_package():
            self.skipTest("the pure package draws lines with MicroPython's own framebuf there")
        # The child's sys.path starts at tests/, so name the repo root for an in-place native build.
        root = _env._TESTS[: _env._TESTS.rfind("/")]
        here = __file__.replace("\\", "/")
        if subprocess is not None:
            env = dict(os.environ, PYTHONPATH=root)
            try:
                status = subprocess.run([sys.executable, here, "--child"], env=env, timeout=SECONDS).returncode
            except subprocess.TimeoutExpired:
                self.fail("a line did not return in %d seconds" % SECONDS)
        elif hasattr(os, "system") and getattr(sys, "executable", ""):
            status = os.system('PYTHONPATH="%s" timeout %d "%s" "%s" --child' % (root, SECONDS, sys.executable, here))
        else:
            self.skipTest("needs subprocess, or os.system and sys.executable")
        self.assertEqual(status, 0, "a line died or drew other pixels; see the child's output above")


if __name__ == "__main__":
    if "--child" in sys.argv:
        child()
    else:
        unittest.main()
