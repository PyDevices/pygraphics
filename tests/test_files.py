# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""Tests for ``pygraphics`` image file I/O (save / from_file and the converters).

Covers the formats whose pure-Python read/write paths round-trip cleanly on
CPython: PBM (MONO_HLSB), PGM (grayscale), and BMP (RGB565).
"""

import io
import os
import struct
import tempfile
import unittest

import _env  # noqa: F401
from pygraphics import (
    BMP565,
    GS2_HMSB,
    GS4_HMSB,
    GS8,
    MONO_HLSB,
    MONO_VLSB,
    RGB565,
    RGB888,
    FrameBuffer,
    bmp_to_framebuffer,
    load_image,
    pbm_to_framebuffer,
    pgm_to_framebuffer,
    save_image,
)


class _TmpDirTest(unittest.TestCase):
    def setUp(self):
        self._dir = tempfile.mkdtemp(prefix="graphics_files_")

    def tearDown(self):
        import shutil

        shutil.rmtree(self._dir, ignore_errors=True)

    def _path(self, name):
        return os.path.join(self._dir, name)


class TestSaveLoadRoundTrip(_TmpDirTest):
    def test_pbm_roundtrip(self):
        fb = FrameBuffer(bytearray((16 + 7) // 8 * 8), 16, 8, MONO_HLSB)
        fb.fill(0)
        fb.fill_rect(1, 1, 3, 3, 1)
        path = self._path("img.pbm")
        fb.save(path)

        loaded = FrameBuffer.from_file(path)
        self.assertEqual(loaded.width, 16)
        self.assertEqual(loaded.height, 8)
        self.assertEqual(loaded.format, MONO_HLSB)
        self.assertEqual(bytes(loaded.buffer), bytes(fb.buffer))
        self.assertEqual(loaded.pixel(2, 2), 1)

    def test_pgm_roundtrip(self):
        # Build via per-pixel writes (GS2 fill() would convert the buffer to a
        # list, which save cannot serialise).
        fb = FrameBuffer(bytearray((16 + 3) // 4 * 8), 16, 8, GS2_HMSB)
        fb.fill_rect(1, 1, 3, 3, 3)
        path = self._path("img.pgm")
        fb.save(path)

        loaded = FrameBuffer.from_file(path)
        self.assertEqual(loaded.width, 16)
        self.assertEqual(loaded.height, 8)
        self.assertEqual(loaded.format, GS2_HMSB)
        self.assertEqual(bytes(loaded.buffer), bytes(fb.buffer))
        self.assertEqual(loaded.pixel(2, 2), 3)

    def test_save_appends_extension(self):
        fb = FrameBuffer(bytearray((8 + 7) // 8 * 8), 8, 8, MONO_HLSB)
        fb.fill(0)
        fb.save(self._path("noext"))
        self.assertTrue(os.path.exists(self._path("noext.pbm")))

    def test_rgb565_saves_bmp_signature(self):
        fb = FrameBuffer(bytearray(8 * 8 * 2), 8, 8, RGB565)
        fb.fill(0x1234)
        path = self._path("img.bmp")
        fb.save(path)
        with open(path, "rb") as f:
            self.assertEqual(f.read(2), b"BM")

    def test_gs4_roundtrip(self):
        buf = bytearray((8 + 1) // 2 * 8)
        buf[0] = 0x1E
        buf[4] = 0xF0
        fb = FrameBuffer(buf, 8, 8, GS4_HMSB)
        path = self._path("img.pgm")
        fb.save(path)
        loaded = FrameBuffer.from_file(path)
        self.assertEqual(loaded.format, GS4_HMSB)
        self.assertEqual(bytes(loaded.buffer), bytes(fb.buffer))

    def test_gs8_roundtrip(self):
        buf = bytearray(8 * 8)
        buf[10] = 200
        buf[63] = 42
        fb = FrameBuffer(buf, 8, 8, GS8)
        path = self._path("img.pgm")
        save_image(fb, path)
        loaded = load_image(path)
        self.assertEqual(loaded.format, GS8)
        self.assertEqual(bytes(loaded.buffer), bytes(fb.buffer))

    def test_rgb565_roundtrip(self):
        fb = FrameBuffer(bytearray(4 * 4 * 2), 4, 4, RGB565)
        fb.pixel(1, 2, 0xBEEF)
        path = self._path("img.bmp")
        fb.save(path)
        loaded = load_image(path)
        self.assertEqual(loaded.format, RGB565)
        self.assertEqual(loaded.pixel(1, 2), 0xBEEF)
        self.assertEqual(bytes(loaded.buffer), bytes(fb.buffer))


class TestConverters(_TmpDirTest):
    def test_pbm_to_framebuffer(self):
        path = self._path("hand.pbm")
        with open(path, "wb") as f:
            f.write(b"P4\n2 2\n")
            f.write(bytes([0b11000000, 0b00000000]))  # 1 byte per row, 2 rows
        fb = pbm_to_framebuffer(path)
        self.assertEqual((fb.width, fb.height), (2, 2))
        self.assertEqual(fb.format, MONO_HLSB)
        self.assertEqual(fb.pixel(0, 0), 1)
        self.assertEqual(fb.pixel(0, 1), 0)

    def test_pgm_to_framebuffer_gs8(self):
        path = self._path("hand.pgm")
        with open(path, "wb") as f:
            f.write(b"P5\n2 2\n255\n")
            f.write(bytes([10, 20, 30, 40]))
        fb = pgm_to_framebuffer(path)
        self.assertEqual((fb.width, fb.height), (2, 2))
        self.assertEqual(fb.format, GS8)
        self.assertEqual(fb.pixel(0, 0), 10)
        self.assertEqual(fb.pixel(1, 1), 40)

    def test_pgm_to_framebuffer_gs4(self):
        path = self._path("hand.pgm")
        with open(path, "wb") as f:
            f.write(b"P5\n2 2\n15\n")
            f.write(bytes([0x1E, 0x00]))
        fb = pgm_to_framebuffer(path)
        self.assertEqual((fb.width, fb.height), (2, 2))
        self.assertEqual(fb.format, GS4_HMSB)
        self.assertEqual(bytes(fb.buffer), b"\x1e\x00")

    def test_save_unsupported_format_raises(self):
        fb = FrameBuffer(bytearray(8), 8, 8, MONO_VLSB)
        with self.assertRaises(ValueError):
            save_image(fb, self._path("out.pbm"))

    def test_pbm_bad_magic_raises(self):
        path = self._path("bad.pbm")
        with open(path, "wb") as f:
            f.write(b"XX\n1 1\n\x00")
        with self.assertRaises(ValueError):
            pbm_to_framebuffer(path)


class TestBmp565(_TmpDirTest):
    def _write_minimal_bmp(self, path, width, height, pixels):
        """Write an RGB565 BMP fixture through the public API.

        This used to call pygraphics._bmp565.write_bmp565_file directly, which
        exists only in the pure-Python build -- so the test errored out under the
        native extension, where pygraphics is a single module rather than a
        package. BMP565.save is public and present in both, and the point of the
        test is the reader anyway.
        """
        BMP565(source=bytearray(pixels), width=width, height=height).save(path)

    def test_bmp_to_framebuffer(self):
        path = self._path("tiny.bmp")
        pixels = bytearray([0x34, 0x12, 0x78, 0x56])  # two RGB565 pixels, top row
        self._write_minimal_bmp(path, 2, 1, pixels)
        fb = bmp_to_framebuffer(path)
        self.assertEqual((fb.width, fb.height), (2, 1))
        self.assertEqual(fb.format, RGB565)
        self.assertEqual(fb.pixel(0, 0), 0x1234)
        self.assertEqual(fb.pixel(1, 0), 0x5678)

    def test_bmp565_roundtrip(self):
        path = self._path("asset.bmp")
        pixels = bytearray(4 * 2 * 2)
        for i in range(4):
            struct.pack_into("<H", pixels, i * 2, 0x1000 + i)
        bmp = BMP565(source=pixels, width=2, height=2)
        saved = bmp.save(path)
        loaded = BMP565(saved)
        self.assertEqual(loaded.width, 2)
        self.assertEqual(loaded.height, 2)
        self.assertEqual(loaded[0, 0], 0x1000)
        self.assertEqual(loaded[1, 1], 0x1003)

    def test_bmp565_matches_framebuffer_save(self):
        path_fb = self._path("fb.bmp")
        path_bmp = self._path("bmp.bmp")
        fb = FrameBuffer(bytearray(2 * 2 * 2), 2, 2, RGB565)
        fb.pixel(0, 0, 0xABCD)
        fb.pixel(1, 1, 0x1234)
        fb.save(path_fb)
        BMP565(source=bytearray(fb.buffer), width=2, height=2).save(path_bmp)
        with open(path_fb, "rb") as a, open(path_bmp, "rb") as b:
            self.assertEqual(a.read(), b.read())


def _pngio():
    try:
        import pngio  # noqa: F401  (MicroPython's built-in, or omnipython-desktop's over Pillow)

        return True
    except ImportError:
        return False


class TestPngSave(_TmpDirTest):
    """PNG is pngio's: pygraphics saves it through pngio and has no encoder."""

    def test_no_encoder_of_its_own(self):
        import pygraphics

        self.assertFalse(hasattr(pygraphics, "encode_png"))
        self.assertFalse(hasattr(pygraphics, "write_png_file"))
        self.assertFalse(hasattr(FrameBuffer(bytearray(8), 2, 2, RGB565), "to_png"))

    @unittest.skipUnless(_pngio(), "pngio isn't installed")
    def test_png_saves_through_pngio(self):
        from PIL import Image

        fb = FrameBuffer(bytearray(2 * 2 * 2), 2, 2, RGB565)
        fb.pixel(0, 0, 0xF800)
        fb.pixel(1, 0, 0x07E0)
        fb.pixel(0, 1, 0x001F)
        fb.pixel(1, 1, 0xFFFF)
        path = self._path("test.png")
        self.assertEqual(fb.save(path), path)
        im = Image.open(path).convert("RGB")
        self.assertEqual([im.getpixel(p) for p in ((0, 0), (1, 0), (0, 1), (1, 1))],
                         [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)])

    @unittest.skipUnless(_pngio(), "pngio isn't installed")
    def test_rgb888_and_gs8_and_mono(self):
        from PIL import Image

        rgb = FrameBuffer(bytearray(2 * 2 * 3), 2, 2, RGB888)
        rgb.pixel(0, 0, 0xFF0000)
        saved = save_image(rgb, self._path("rgb"))          # RGB888 is PNG whatever the name
        self.assertTrue(saved.endswith(".png"))
        self.assertEqual(Image.open(saved).convert("RGB").getpixel((0, 0)), (255, 0, 0))
        g = FrameBuffer(bytearray(2 * 2), 2, 2, GS8)
        g.pixel(1, 1, 128)
        self.assertEqual(Image.open(save_image(g, self._path("g.png"))).getpixel((1, 1)), 128)
        m = FrameBuffer(bytearray(2), 8, 2, MONO_HLSB)
        m.pixel(3, 1, 1)
        im = Image.open(save_image(m, self._path("m.png")))
        self.assertEqual((im.getpixel((3, 1)), im.getpixel((2, 1))), (255, 0))
        self.assertEqual(im.mode, "1")                     # a one-bit PNG, not widened to grey

    @unittest.skipUnless(_pngio(), "pngio isn't installed")
    def test_png_loads_through_pngio(self):
        fb = FrameBuffer(bytearray(3 * 2 * 2), 3, 2, RGB565)
        for i, v in enumerate((0xF800, 0x07E0, 0x001F, 0xFFFF, 0x1234, 0x0000)):
            fb.pixel(i % 3, i // 3, v)
        path = fb.save(self._path("load.png"))
        with open(path, "rb") as f:
            data = f.read()
        for source in (path, data, io.BytesIO(data)):
            back = load_image(source)
            self.assertEqual((back.width, back.height, back.format), (3, 2, RGB565))
            self.assertEqual(bytes(back.buffer), bytes(fb.buffer))
        self.assertEqual(bytes(FrameBuffer.from_file(path).buffer), bytes(fb.buffer))

    def test_pngio_shares_framebufs_numbers(self):
        # pygraphics hands pngio the framebuffer's own format number, so a
        # pngio that numbers its formats another way must stop the save.
        import sys
        import types

        old = types.ModuleType("pngio")
        old.RGB565, old.GS8, old.RGB888, old.MONO_HLSB = 0, 1, 2, 3
        old.PngEncoder = lambda: self.fail("an old pngio was asked to encode")
        saved = sys.modules.get("pngio")
        sys.modules["pngio"] = old
        try:
            with self.assertRaises(ImportError):
                FrameBuffer(bytearray(8), 2, 2, RGB565).save(self._path("old.png"))
        finally:
            if saved is None:
                del sys.modules["pngio"]
            else:
                sys.modules["pngio"] = saved
        if _pngio():
            import pngio

            self.assertEqual((pngio.RGB565, pngio.GS8, pngio.MONO_HLSB, pngio.RGB888),
                             (RGB565, GS8, MONO_HLSB, RGB888))


class TestSourcesAndTargets(_TmpDirTest):
    """Files are taken the way pngio, jpegio and svgio take them: a path, the
    file's bytes, or a binary stream."""

    def test_loads_take_bytes_and_streams(self):
        m = FrameBuffer(bytearray(2 * 3), 10, 3, MONO_HLSB)
        m.pixel(9, 2, 1)
        g = FrameBuffer(bytearray(4 * 2), 4, 2, GS8)
        g.pixel(3, 1, 200)
        c = FrameBuffer(bytearray(3 * 2 * 2), 3, 2, RGB565)
        c.pixel(2, 1, 0xABCD)
        for fb, load in ((m, pbm_to_framebuffer), (g, pgm_to_framebuffer), (c, bmp_to_framebuffer)):
            with open(fb.save(self._path("src")), "rb") as f:
                data = f.read()
            for kind in (bytes, bytearray, memoryview, io.BytesIO):
                for loader in (load, load_image):
                    back = loader(kind(data))
                    self.assertEqual((back.width, back.height, back.format), (fb.width, fb.height, fb.format))
                    self.assertEqual(bytes(back.buffer), bytes(fb.buffer))

    def test_saves_take_streams(self):
        g = FrameBuffer(bytearray(4 * 2), 4, 2, GS8)
        g.pixel(1, 0, 7)
        out = io.BytesIO()
        self.assertIsNone(save_image(g, out))
        with open(save_image(g, self._path("g")), "rb") as f:
            self.assertEqual(out.getvalue(), f.read())
        out = io.BytesIO()
        self.assertIsNone(g.save(out))
        self.assertEqual(out.getvalue()[:2], b"P5")

    def test_named_loaders_refuse_other_formats(self):
        g = FrameBuffer(bytearray(4), 2, 2, GS8)
        out = io.BytesIO()
        save_image(g, out)
        with self.assertRaises(ValueError):
            pbm_to_framebuffer(out.getvalue())


if __name__ == "__main__":
    unittest.main()
