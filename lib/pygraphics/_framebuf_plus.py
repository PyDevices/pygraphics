# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT

"""Extended ``FrameBuffer`` with shape helpers, text, and image I/O.

Format constants match MicroPython ``framebuf`` where applicable:

* ``MONO_VLSB``, ``MONO_HLSB``, ``MONO_HMSB`` — 1-bit
* ``GS2_HMSB``, ``GS4_HMSB``, ``GS8`` — greyscale
* ``RGB565`` — 16-bit color
* ``RGB888`` — 24-bit color (pygraphics extension; value ``16``, above ``framebuf``'s numbers)
"""

import sys

from . import _blend, _font, _shapes
from ._area import Area
from ._blit_hooks import canvas_bytes_per_pixel, clip_blit_bounds


def _base_framebuf():
    """The framebuf module to build on.

    MicroPython's built-in C ``framebuf`` comes first there: the pure-Python
    ``pygraphics.framebuf`` installed beside this file draws the same pixels
    far slower, and an install that ships it must not shadow the C one.
    Elsewhere (CPython, CircuitPython, PyScript) the pure-Python copy comes
    first, then a ``framebuf`` on the path.
    """
    if sys.implementation.name == "micropython":
        try:
            import framebuf

            return framebuf
        except ImportError:
            pass
    try:
        from . import framebuf

        return framebuf
    except ImportError:
        import framebuf

        return framebuf


_framebuf = _base_framebuf()
GS2_HMSB = _framebuf.GS2_HMSB
GS4_HMSB = _framebuf.GS4_HMSB
GS8 = _framebuf.GS8
MONO_HLSB = _framebuf.MONO_HLSB
MONO_HMSB = _framebuf.MONO_HMSB
MONO_VLSB = _framebuf.MONO_VLSB
RGB565 = _framebuf.RGB565
_FrameBuffer = _framebuf.FrameBuffer

# PyDevices extension — not in MicroPython framebuf
RGB888 = 16

# Bytes per pixel and (shift, top value) channels for blit_blend.
_BLEND = {
    RGB565: (2, ((11, 0x1F), (5, 0x3F), (0, 0x1F))),
    RGB888: (3, ((16, 0xFF), (8, 0xFF), (0, 0xFF))),
    GS8: (1, ((0, 0xFF),)),
}


def _format_name(fmt):
    """Name a format constant for an error message."""
    for name, value in (
        ("MONO_VLSB", MONO_VLSB),
        ("MONO_HLSB", MONO_HLSB),
        ("MONO_HMSB", MONO_HMSB),
        ("GS2_HMSB", GS2_HMSB),
        ("GS4_HMSB", GS4_HMSB),
    ):
        if fmt == value:
            return name
    return "format %d" % fmt


class _RGB888Format:
    depth = 24

    @staticmethod
    def set_pixel(framebuf, x, y, color):
        index = (y * framebuf._stride + x) * 3
        framebuf._buffer[index : index + 3] = bytes(
            ((color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF)
        )

    @staticmethod
    def get_pixel(framebuf, x, y):
        index = (y * framebuf._stride + x) * 3
        r, g, b = framebuf._buffer[index : index + 3]
        return (r << 16) | (g << 8) | b

    @staticmethod
    def fill(framebuf, color):
        rgb = bytes(((color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF))
        for i in range(0, len(framebuf._buffer), 3):
            framebuf._buffer[i : i + 3] = rgb

    @staticmethod
    def fill_rect(framebuf, x, y, width, height, color):
        rgb = bytes(((color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF))
        stride = framebuf._stride
        for _y in range(y, y + height):
            row = _y * stride
            for _x in range(x, x + width):
                index = (row + _x) * 3
                framebuf._buffer[index : index + 3] = rgb


class FrameBuffer(_FrameBuffer):
    """
    Framebuffer surface for drawing either to the display itself or to an
    off-screen buffer.

    This class preserves the standard ``framebuf`` API while adding helpers for
    shapes, text, and image I/O. Each draw operation returns an `Area`
    describing the pixels that changed, which is ideal for dirty-rectangle
    updates and for compositing a pre-rendered scene before pushing it to the
    display.

    Typical usage is to create a ``bytearray`` large enough for the target size,
    draw a frame with `fill`, `fill_rect`, `circle`, or
    `text8`, then copy that buffer to a display driver or use the returned
    ``Area`` to refresh only the changed region. A program that never reads
    the areas can pass ``areas=False``, and drawing then returns ``None``.

    Args:
        buffer (bytearray): Framebuffer buffer.
        width (int): Width in pixels.
        height (int): Height in pixels.
        format (int): Framebuffer format constant such as ``RGB565`` or ``RGB888``.
    """

    def __init__(self, buffer, width, height, format, *args, areas=True, **kwargs):
        """Create a framebuffer wrapping ``buffer``.

        Args:
            buffer (bytearray): Pixel storage (writable).
            width (int): Width in pixels.
            height (int): Height in pixels.
            format (int): Pixel format constant (``RGB565``, ``RGB888``, etc.).
            *args (Any): Forwarded to the base ``framebuf.FrameBuffer`` (e.g. stride).
            areas (bool): False makes every drawing call on this framebuffer
                return ``None`` instead of a new `Area`, through its own methods,
                a `Draw` on it, or the module functions. On MicroPython that
                drawing then allocates nothing, so a program that draws every
                frame and never reads the areas makes no garbage.
            **kwargs (Any): Forwarded to the base constructor (e.g. ``stride=``).

        Raises:
            ValueError: If ``format`` is not a supported constant.
        """
        self._areas = bool(areas)
        self._rgb888 = format == RGB888
        # True while rows are packed edge to edge, which row-copy blits rely on.
        self._plain_stride = not args and kwargs.get("stride") is None
        # RGB888 is a PyDevices extension; base framebuf never implements it.
        # Initialize the C extmod base as RGB565 so MicroPython does not fall back
        # to make_new with an invalid format.  Pixel ops use _RGB888Format below.
        if self._rgb888:
            super().__init__(buffer, width, height, RGB565)
        else:
            super().__init__(buffer, width, height, format, *args, **kwargs)
        self._width = width
        self._height = height
        self._fb_format = format
        self._buffer = buffer
        if self._rgb888:
            stride = args[0] if args else kwargs.get("stride")
            self._stride = stride if stride is not None else width
            self._color_depth = 24
        elif format in (MONO_VLSB, MONO_HLSB, MONO_HMSB):
            self._color_depth = 1
        elif format == RGB565:
            self._color_depth = 16
        elif format == GS2_HMSB:
            self._color_depth = 2
        elif format == GS4_HMSB:
            self._color_depth = 4
        elif format == GS8:
            self._color_depth = 8
        else:
            raise ValueError("invalid format")

    @property
    def color_depth(self):
        """Bits per pixel for the current format (1, 2, 4, 8, 16, or 24)."""
        return self._color_depth

    @property
    def areas(self):
        """False when drawing calls return ``None`` instead of an `Area` (set by the constructor)."""
        return self._areas

    @property
    def width(self):
        """Framebuffer width in pixels."""
        return self._width

    @property
    def height(self):
        """Framebuffer height in pixels."""
        return self._height

    @property
    def buffer(self):
        """Underlying pixel buffer passed to the constructor."""
        return self._buffer

    @property
    def format(self):
        """Pixel format constant (``RGB565``, ``RGB888``, ``MONO_HLSB``, …)."""
        return self._fb_format

    def fill_rect(self, x, y, w, h, c):
        """
        Fill a rectangle with a solid color.

        This is the usual primitive for clearing a region, drawing panels, or
        staging a background before more detailed shapes or text are drawn.

        Args:
            x (int): X coordinate of the top-left corner.
            y (int): Y coordinate of the top-left corner.
            w (int): Width in pixels.
            h (int): Height in pixels.
            c (int): Color to write.

        Returns:
            Area: Bounding box of the filled rectangle.
        """
        if self._rgb888:
            _RGB888Format.fill_rect(self, x, y, w, h, c)
            return Area(x, y, w, h) if self._areas else None
        super().fill_rect(x, y, w, h, c)
        return Area(x, y, w, h) if self._areas else None

    def pixel(self, x, y, c=None):
        """
        Draw a single pixel at the given location and color.

        Args:
            x (int): x coordinate
            y (int): y coordinate
            c (int): color (default: None)

        Returns:
            (Area): Bounding box of the pixel
        """
        if self._rgb888:
            if c is None:
                return _RGB888Format.get_pixel(self, x, y)
            _RGB888Format.set_pixel(self, x, y, c)
            return Area(x, y, 1, 1) if self._areas else None
        if c is None:
            return super().pixel(x, y)
        super().pixel(x, y, c)
        return Area(x, y, 1, 1) if self._areas else None

    def fill(self, c):
        """
        Fill the buffer with the given color.

        Args:
            c (int): color

        Returns:
            (Area): Bounding box of the filled buffer
        """
        if self._rgb888:
            _RGB888Format.fill(self, c)
            return Area(0, 0, self.width, self.height) if self._areas else None
        super().fill(c)
        return Area(0, 0, self.width, self.height) if self._areas else None

    def ellipse(self, x, y, rx, ry, c, f=False, m=0b1111):
        """
        Draw an ellipse at the given location, radii and color.

        Args:
            x (int): Center x coordinate
            y (int): Center y coordinate
            rx (int): X radius
            ry (int): Y radius
            c (int): color
            f (bool): Fill the ellipse (default: False)
            m (int): Bitmask to determine which quadrants to draw (default: 0b1111)

        Returns:
            (Area): Bounding box of the ellipse
        """
        super().ellipse(x, y, rx, ry, c, f, m)
        return Area(x - rx, y - ry, 2 * rx, 2 * ry) if self._areas else None

    def hline(self, x, y, w, c):
        """
        Draw a horizontal line at the given location, width and color.

        Args:
            x (int): x coordinate
            y (int): y coordinate
            w (int): Width in pixels
            c (int): color

        Returns:
            (Area): Bounding box of the horizontal line
        """
        super().hline(x, y, w, c)
        return Area(x, y, w, 1) if self._areas else None

    def line(self, x1, y1, x2, y2, c):
        """
        Draw a line between the given start and end points and color.

        Args:
            x1 (int): Start x coordinate
            y1 (int): Start y coordinate
            x2 (int): End x coordinate
            y2 (int): End y coordinate
            c (int): color

        Returns:
            (Area): Bounding box of the line
        """
        super().line(x1, y1, x2, y2, c)
        return Area(min(x1, x2), min(y1, y2), abs(x2 - x1) + 1, abs(y2 - y1) + 1) if self._areas else None

    def poly(self, x, y, coords, c, f=False):
        """
        Draw a polygon at the given location, coordinates and color.

        Args:
            x (int): x coordinate
            y (int): y coordinate
            coords (array): Array of x, y coordinate tuples
            c (int): color
            f (bool): Fill the polygon (default: False)

        Raises:
            MemoryError: In the compiled module, a filled polygon of more than 256 vertices needs one int of
                scratch memory per vertex, and there wasn't enough. Nothing is drawn. A polygon of any
                size fills; 256 vertices or fewer allocates nothing.

        Returns:
            (Area): Bounding box of the polygon
        """
        super().poly(x, y, coords, c, f)
        # Calculate the bounding box of the polygon
        # Convert the coords to a list of x, y tuples if it is not already
        if isinstance(coords, list):
            vertices = coords
        elif isinstance(coords, tuple):
            vertices = list(coords)
        else:
            # Check that the coords array has an even number of elements
            if len(coords) % 2 != 0:
                raise ValueError("coords must have an even number of elements")
            vertices = [(coords[i], coords[i + 1]) for i in range(0, len(coords), 2)]
        # Find the min and max x and y values
        min_x = min([v[0] for v in vertices])
        min_y = min([v[1] for v in vertices])
        max_x = max([v[0] for v in vertices])
        max_y = max([v[1] for v in vertices])
        return Area(min_x, min_y, max_x - min_x + 1, max_y - min_y + 1) if self._areas else None

    def rect(self, x, y, w, h, c, f=False):
        """
        Draw a rectangle at the given location, size and color.

        Args:
            x (int): Top left corner x coordinate
            y (int): Top left corner y coordinate
            w (int): Width in pixels
            h (int): Height in pixels
            c (int): color
            f (bool): Fill the rectangle (default: False)

        Returns:
            (Area): Bounding box of the rectangle
        """
        super().rect(x, y, w, h, c, f)
        return Area(x, y, w, h) if self._areas else None

    def vline(self, x, y, h, c):
        """
        Draw a vertical line at the given location, height and color.

        Args:
            x (int): x coordinate
            y (int): y coordinate
            h (int): Height in pixels
            c (int): color

        Returns:
            (Area): Bounding box of the vertical line
        """
        super().vline(x, y, h, c)
        return Area(x, y, 1, h) if self._areas else None

    def text(self, s, x, y, c=1, scale=1, inverted=False, font_data=None, height=8):
        """
        Draw text at the given location, using the given font and color.

        Args:
            s (str): Text to draw
            x (int): x coordinate
            y (int): y coordinate
            c (int): color
            scale (int): Scale factor (default: 1)
            inverted (bool): Invert the text (default: False)
            font_data (str): Path to the font file (default: None)
            height (int): Height of the font (default: 8)

        Returns:
            (Area): Bounding box of the text
        """
        return _font.text(
            self, s, x, y, c, scale=scale, inverted=inverted, font_data=font_data, height=height
        )

    def blit(self, source, x, y, key=-1, palette=None):
        """
        Blit the given buffer at the given location.

        Args:
            source (FrameBuffer): FrameBuffer to blit
            x (int): x coordinate
            y (int): y coordinate
            key (int): Color key (default: -1)
            palette (FrameBuffer): Palette (default: None)

        Returns:
            (Area): Bounding box of the blitted buffer
        """
        clipped = clip_blit_bounds(self, source, x, y)
        if clipped is None:
            return None
        x0, y0, w, h, src_x, src_y = clipped
        if (
            key == -1
            and palette is None
            and isinstance(source, FrameBuffer)
            and source._fb_format == self._fb_format
            and source._plain_stride
            and self._plain_stride
            and source._buffer is not self._buffer
        ):
            bpp = canvas_bytes_per_pixel(self)
            if bpp > 0:
                # Same format, no key, no palette: copy whole rows, as the
                # compiled module does, instead of going through the pixel loop.
                # A memoryview slice copies nothing: a bytearray slice would
                # allocate a copy of the source first, the size of a screen.
                src_buf = memoryview(source._buffer)
                dst_buf = self._buffer
                row = w * bpp
                if w == self._width and w == source._width:
                    start = y0 * row
                    dst_buf[start : start + row * h] = src_buf[src_y * row : (src_y + h) * row]
                else:
                    for r in range(h):
                        d = ((y0 + r) * self._width + x0) * bpp
                        s = ((src_y + r) * source._width + src_x) * bpp
                        dst_buf[d : d + row] = src_buf[s : s + row]
                return Area(x0, y0, w, h) if self._areas else None
        super().blit(source, x, y, key, palette)
        return Area(x0, y0, w, h) if self._areas else None

    ########### Additional methods

    def arc(self, x, y, r, a0, a1, c):
        """
        Arc drawing function.  Will draw a single pixel wide arc with a radius r
        centered at x, y from a0 to a1.

        Args:
            x (int): X-coordinate of the arc's center.
            y (int): Y-coordinate of the arc's center.
            r (int): Radius of the arc.
            a0 (float): Starting angle in degrees.
            a1 (float): Ending angle in degrees.
            c (int): color.

        Returns:
            (Area): The bounding box of the arc.
        """
        return _shapes.arc(self, x, y, r, a0, a1, c)

    def blit_rect(self, buf, x, y, w, h):
        """
        Blit a rectangular area from a buffer to the canvas.  Uses the canvas's blit_rect method if available,
        otherwise writes directly to the buffer.

        Args:
            buf (memoryview): Buffer to blit. Must already be byte-swapped if necessary.
            x (int): X-coordinate to blit to.
            y (int): Y-coordinate to blit to.
            w (int): Width of the area to blit.
            h (int): Height of the area to blit.

        Returns:
            (Area): The bounding box of the blitted area.
        """
        return _shapes.blit_rect(self, buf, x, y, w, h)

    def blit_transparent(self, buf, x, y, w, h, key):
        """
        Blit a buffer with transparency.

        Args:
            buf (memoryview): Buffer to blit.
            x (int): X-coordinate to blit to.
            y (int): Y-coordinate to blit to.
            w (int): Width of the area to blit.
            h (int): Height of the area to blit.
            key (int): Key value for transparency.

        Returns:
            (Area): The bounding box of the blitted area.
        """
        return _shapes.blit_transparent(self, buf, x, y, w, h, key)

    def blit_alpha(self, buf, x, y, w, h, color):
        """
        Blend a color over the framebuffer through an 8-bit alpha mask.

        ``buf`` holds ``w * h`` alpha values, one byte each, row by row. Each
        pixel becomes ``(color * a + old * (255 - a) + 127) // 255`` per channel
        (5, 6 and 5 bits for ``RGB565``, 8 each for ``RGB888``, one for ``GS8``),
        so 0 leaves the pixel alone and 255 writes ``color``. The mask is read in
        place and never copied, so a ``memoryview`` over a frozen ``bytes``
        literal stays in flash. Parts outside the framebuffer are clipped.

        Args:
            buf (bytes): Alpha mask: ``bytes``, ``bytearray`` or ``memoryview``.
            x (int): X-coordinate of the mask's top-left corner.
            y (int): Y-coordinate of the mask's top-left corner.
            w (int): Mask width in pixels.
            h (int): Mask height in pixels.
            color (int): Tint, as ``pixel`` takes it for this format.

        Returns:
            (Area): The bounding box of the mask.

        Raises:
            ValueError: If the format is not ``RGB565``, ``RGB888`` or ``GS8``,
                if ``w`` or ``h`` is negative, or if ``buf`` is shorter than
                ``w * h``.
        """
        fmt = self._fb_format
        if fmt not in (RGB565, RGB888, GS8):
            raise ValueError("blit_alpha: unsupported format %s" % _format_name(fmt))
        if w < 0 or h < 0:
            raise ValueError("blit_alpha: negative width or height")
        if len(buf) < w * h:
            raise ValueError("blit_alpha: buffer shorter than w*h")
        x0 = max(0, x)
        y0 = max(0, y)
        x1 = min(self._width, x + w)
        y1 = min(self._height, y + h)
        if fmt == RGB565:
            cc = ((color >> 11) & 0x1F, (color >> 5) & 0x3F, color & 0x1F)
        elif fmt == RGB888:
            cc = ((color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF)
        else:
            cc = (color & 0xFF,)
        for j in range(y0, y1):
            row = (j - y) * w - x
            for i in range(x0, x1):
                a = buf[row + i]
                if a == 0:
                    continue
                d = self.pixel(i, j)
                if fmt == RGB565:
                    out = (
                        (((cc[0] * a + ((d >> 11) & 0x1F) * (255 - a) + 127) // 255) << 11)
                        | (((cc[1] * a + ((d >> 5) & 0x3F) * (255 - a) + 127) // 255) << 5)
                        | ((cc[2] * a + (d & 0x1F) * (255 - a) + 127) // 255)
                    )
                elif fmt == RGB888:
                    out = (
                        (((cc[0] * a + ((d >> 16) & 0xFF) * (255 - a) + 127) // 255) << 16)
                        | (((cc[1] * a + ((d >> 8) & 0xFF) * (255 - a) + 127) // 255) << 8)
                        | ((cc[2] * a + (d & 0xFF) * (255 - a) + 127) // 255)
                    )
                else:
                    out = (cc[0] * a + (d & 0xFF) * (255 - a) + 127) // 255
                self.pixel(i, j, out)
        return Area(x, y, w, h) if self._areas else None

    def blit_batch(self, commands):
        """Draw sprites, shapes and masks in order, clipping each to the framebuffer.

        Pass a list or tuple of (buf, alpha, x, y, w, h) sprite records, each
        optionally ending with opacity (0 to 255). A record can also be a list.
        The buffers follow the same rules as `blit_blend`. An eight-field record
        (kind, x, y, w, h, color, fill, mask) draws a shape in device pixels:
        kind 1 is a line to (w, h), 2 a rectangle, 3 a circle of radius w and 4
        a coverage mask as in `blit_alpha`. Use 0 for an unused integer and None
        for an unused mask. No areas are returned. If a record fails, earlier
        draws remain visible.
        """
        if not isinstance(commands, (list, tuple)):
            raise TypeError("blit_batch: expected list or tuple")
        for row in commands:
            if not isinstance(row, (list, tuple)):
                raise TypeError("blit_batch: expected list or tuple")
            if len(row) == 8:
                kind, x, y, w, h, color, fill, mask = row
                if kind == 1:
                    self.line(x, y, w, h, color)
                elif kind == 2:
                    self.rect(x, y, w, h, color, fill)
                elif kind == 3:
                    self.circle(x, y, w, color, fill)
                elif kind == 4 and 0 <= w <= 32767 and 0 <= h <= 32767:
                    self.blit_alpha(mask, x, y, w, h, color)
                else:
                    raise ValueError("blit_batch: invalid primitive or mask")
                continue
            if len(row) not in (6, 7):
                raise ValueError("blit_batch: expected 6, 7 or 8 fields")
            self.blit_blend(row[0], row[1], row[2], row[3], row[4], row[5],
                            opacity=row[6] if len(row) == 7 else 255)

    def blit_blend(self, buf, alpha, x, y, w, h, scale=1.0, scale_y=None, angle=0.0, opacity=255):
        """
        Blend a colour buffer over the framebuffer through its own alpha buffer,
        scaled and rotated.

        ``buf`` holds ``w * h`` pixels packed in this framebuffer's format and
        ``alpha`` one byte per pixel, both row by row. The picture is scaled
        about its centre, then turned counter-clockwise by ``angle``, and the
        top-left corner of the box that holds the result lands on ``(x, y)``.
        Each destination pixel takes the nearest source pixel. A pixel with
        alpha ``a`` becomes ``(src * a + old * (255 - a) + 127) // 255`` per
        channel, as in `blit_alpha`. ``opacity`` first scales every ``a`` to
        ``(a * opacity + 127) // 255``. Parts outside the framebuffer are
        clipped.

        Args:
            buf (bytes): Packed source pixels: ``bytes``, ``bytearray`` or ``memoryview``.
            alpha (bytes): One alpha byte per source pixel, or ``None`` for opaque.
            x (int): X-coordinate of the top-left corner of the result.
            y (int): Y-coordinate of the top-left corner of the result.
            w (int): Source width in pixels.
            h (int): Source height in pixels.
            scale (float): Horizontal scale, and vertical too unless ``scale_y``
                is given. A negative scale flips; 0 draws nothing.
            scale_y (float): Vertical scale, or ``None`` to use ``scale``.
            angle (float): Counter-clockwise turn in degrees.
            opacity (int): Overall opacity, 0 to 255.

        Returns:
            (Area): The part of the result inside the framebuffer, or an empty
                `Area` when nothing is drawn.

        Raises:
            ValueError: If the format is not ``RGB565``, ``RGB888`` or ``GS8``,
                if ``w`` or ``h`` is negative, if ``buf`` or ``alpha`` is
                shorter than ``w * h`` pixels, if ``opacity`` is outside 0 to 255,
                or if the size, scale or angle is out of range.
        """
        sx_q = _blend.scale_q(scale)
        sy_q = sx_q if scale_y is None else _blend.scale_q(scale_y)
        angle_u = _blend.angle_to_u(angle)
        fmt = self._fb_format
        if fmt not in _BLEND:
            raise ValueError("blit_blend: unsupported format %s" % _format_name(fmt))
        if opacity < 0 or opacity > 255:
            raise ValueError("blit_blend: opacity must be 0 to 255")
        p = _blend.plan(w, h, sx_q, sy_q, angle_u)
        bpp, bits = _BLEND[fmt]
        _blend.check_buffers(bpp, buf, alpha, w, h)
        rect = (0, 0, 0, 0)
        if p[0] and opacity:
            rect = _blend.draw(self, bpp, bits, buf, alpha, x, y, w, h, p, opacity)
        return Area(*rect) if self._areas else None

    def circle(self, x0, y0, r, c, f=False):
        """
        Circle drawing function.  Will draw a single pixel wide circle
        centered at x0, y0 and the specified r.

        Args:
            x0 (int): Center x coordinate
            y0 (int): Center y coordinate
            r (int): Radius
            c (int): Color
            f (bool): Fill the circle (default: False)

        Returns:
            (Area): The bounding box of the circle.
        """
        return _shapes.circle(self, x0, y0, r, c, f)

    def gradient_rect(self, x, y, w, h, c1, c2=None, vertical=True):
        """
        Fill a rectangle with a gradient.

        Args:
            x (int): X-coordinate of the top-left corner of the rectangle.
            y (int): Y-coordinate of the top-left corner of the rectangle.
            w (int): Width of the rectangle.
            h (int): Height of the rectangle.
            c1 (int): 565 encoded color for the top or left edge.
            c2 (int): 565 encoded color for the bottom or right edge.  If None or the same as c1,
                        fill_rect will be called instead.
            vertical (bool): If True, the gradient will be vertical.  If False, the gradient will be horizontal.

        Returns:
            (Area): The bounding box of the filled area.
        """
        return _shapes.gradient_rect(self, x, y, w, h, c1, c2, vertical)

    def polygon(self, points, x, y, color, angle=0, center_x=0, center_y=0):
        """
        Draw a polygon on the canvas.

        Args:
            points (list): List of points to draw.
            x (int): X-coordinate of the polygon's position.
            y (int): Y-coordinate of the polygon's position.
            color (int): color.
            angle (float): Rotation angle in radians (default: 0).
            center_x (int): X-coordinate of the rotation center (default: 0).
            center_y (int): Y-coordinate of the rotation center (default: 0).

        Raises:
            ValueError: If the polygon has less than 3 points.

        Returns:
            (Area): The bounding box of the polygon.
        """
        return _shapes.polygon(self, points, x, y, color, angle, center_x, center_y)

    def round_rect(self, x0, y0, w, h, r, c, f=False):
        """
        Rounded rectangle drawing function.  Will draw a single pixel wide rounded rectangle starting at
        x0, y0 and extending w, h pixels with the specified radius.

        Args:
            x0 (int): X-coordinate of the top-left corner of the rectangle.
            y0 (int): Y-coordinate of the top-left corner of the rectangle.
            w (int): Width of the rectangle.
            h (int): Height of the rectangle.
            r (int): Radius of the corners.
            c (int): color.
            f (bool): Fill the rectangle (default: False).

        Returns:
            (Area): The bounding box of the rectangle.
        """
        return _shapes.round_rect(self, x0, y0, w, h, r, c, f)

    def triangle(self, x0, y0, x1, y1, x2, y2, c, f=False):
        """
        Triangle drawing function.  Draws a single pixel wide triangle with vertices at
        (x0, y0), (x1, y1), and (x2, y2).

        Args:
            x0 (int): X-coordinate of the first vertex.
            y0 (int): Y-coordinate of the first vertex.
            x1 (int): X-coordinate of the second vertex.
            y1 (int): Y-coordinate of the second vertex.
            x2 (int): X-coordinate of the third vertex.
            y2 (int): Y-coordinate of the third vertex.
            c (int): color.
            f (bool): Fill the triangle (default: False).

        Returns:
            (Area): The bounding box of the triangle.
        """
        return _shapes.triangle(self, x0, y0, x1, y1, x2, y2, c, f)

    def text8(self, s, x, y, c=1, scale=1, inverted=False, font_data=None):
        """
        Place text on the canvas with an 8 pixel high font.
        Breaks on ``\\n`` to next line.  Does not break on line going off canvas.

        Args:
            s (str): The text to draw.
            x (int): The x position to start drawing the text.
            y (int): The y position to start drawing the text.
            c (int): The color to draw the text in.  Default is 1.
            scale (int): The scale factor to draw the text at.  Default is 1.
            inverted (bool): If True, draw the text inverted.  Default is False.
            font_data (str): The path to the font file to use.  Default is None.

        Returns:
            Area: The area that was drawn to.
        """
        return _font.text8(self, s, x, y, c, scale, inverted, font_data)

    def text14(self, s, x, y, c=1, scale=1, inverted=False, font_data=None):
        """
        Place text on the canvas with a 14 pixel high font.
        Breaks on ``\\n`` to next line.  Does not break on line going off canvas.

        Args:
            s (str): The text to draw.
            x (int): The x position to start drawing the text.
            y (int): The y position to start drawing the text.
            c (int): The color to draw the text in.  Default is 1.
            scale (int): The scale factor to draw the text at.  Default is 1.
            inverted (bool): If True, draw the text inverted.  Default is False.
            font_data (str): The path to the font file to use.  Default is None.

        Returns:
            Area: The area that was drawn to.
        """
        return _font.text14(self, s, x, y, c, scale, inverted, font_data)

    def text16(self, s, x, y, c=1, scale=1, inverted=False, font_data=None):
        """
        Place text on the canvas with a 16 pixel high font.
        Breaks on ``\\n`` to next line.  Does not break on line going off canvas.

        Args:
            s (str): The text to draw.
            x (int): The x position to start drawing the text.
            y (int): The y position to start drawing the text.
            c (int): The color to draw the text in.  Default is 1.
            scale (int): The scale factor to draw the text at.  Default is 1.
            inverted (bool): If True, draw the text inverted.  Default is False.
            font_data (str): The path to the font file to use.  Default is None.

        Returns:
            Area: The area that was drawn to.
        """
        return _font.text16(self, s, x, y, c, scale, inverted, font_data)

    def scroll(self, xstep, ystep):
        """Scroll buffer contents. Returns the full buffer bounds."""
        super().scroll(xstep, ystep)
        return Area(0, 0, self.width, self.height) if self._areas else None

    def save(self, filename=None):
        """
        Save the framebuffer to a file or a binary stream.  A path's extension must match the
        format, otherwise the extension will be appended to it.

        Saves 1-bit formats as PBM, 2-bit formats as PGM with max value 3, 4-bit formats as PGM with max value 15,
        8-bit formats as PGM with max value 255, 16-bit formats as BMP, and RGB888 as PNG. A path ending in
        ``.png`` saves PNG, through ``pngio``.

        Args:
            filename (str): Path to save to, or a binary stream to write to

        Returns:
            The path written, or None for a stream.
        """
        from ._files import save_image

        return save_image(self, filename)

    def export(self, filename):
        """Export this framebuffer as an importable ``.py`` bitmap module.

        See `pygraphics._files.export_framebuffer`. Ships ``BITMAP`` as a
        ``bytearray`` for zero-copy `from_bitmap` on MicroPython.
        """
        from ._files import export_framebuffer

        return export_framebuffer(self, filename)

    @staticmethod
    def from_file(filename):
        """
        Load a framebuffer from a PBM, PGM, RGB565 BMP or PNG image.

        Args:
            filename (str): A path, the file's bytes, or a binary stream to read

        Returns:
            FrameBuffer: Image loaded as a framebuffer.
        """
        from ._files import load_image

        return load_image(filename)

    @staticmethod
    def from_bitmap(buffer, width, height, format):
        """Build a ``FrameBuffer`` from a bitmap buffer (export-module style).

        If ``buffer`` is already a writable ``bytearray`` (or a writable
        ``memoryview``), it is used without copying. Legacy ``bytes`` /
        ``memoryview(bytes)`` modules get one ``bytearray`` copy so MicroPython
        can own a writable pixel buffer.
        """
        if isinstance(buffer, bytearray):
            buf = buffer
        elif isinstance(buffer, memoryview):
            writable = False
            try:
                underlying = buffer.obj  # CPython
                writable = isinstance(underlying, bytearray)
            except AttributeError:
                # MicroPython: probe whether the view accepts assignment.
                try:
                    if len(buffer):
                        tmp = buffer[0]
                        buffer[0] = tmp
                    writable = True
                except (TypeError, AttributeError):
                    writable = False
            buf = buffer if writable else bytearray(buffer)
        else:
            buf = bytearray(buffer)
        return FrameBuffer(buf, width, height, format)

    @staticmethod
    def from_module(mod):
        """Load from a module with ``WIDTH``, ``HEIGHT``, ``FORMAT``, ``BITMAP``."""
        return FrameBuffer.from_bitmap(mod.BITMAP, mod.WIDTH, mod.HEIGHT, mod.FORMAT)
