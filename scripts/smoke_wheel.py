# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""Check that the installed wheel draws into a framebuffer."""

import platform

import pygraphics
from pygraphics import RGB565, FrameBuffer


def main():
    backend = pygraphics.framebuf_backend()
    assert backend == "native", backend

    fb = FrameBuffer(bytearray(16 * 16 * 2), 16, 16, RGB565)
    fb.fill(0)
    fb.fill_rect(1, 1, 3, 3, 0xF800)
    fb.line(1, 6, 5, 6, 0x07E0)
    pygraphics.text8(fb, "A", 8, 8, 0xFFFF)

    pixels = (fb.pixel(2, 2), fb.pixel(3, 6), fb.pixel(11, 8), fb.pixel(7, 7))
    assert pixels == (0xF800, 0x07E0, 0xFFFF, 0), pixels
    values = ", ".join(f"{pixel:#06x}" for pixel in pixels)
    print(f"Python {platform.python_version()} {platform.machine()}: "
          f"pygraphics {backend}, rectangle/line/text/background pixels {values}")


if __name__ == "__main__":
    main()
