# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT
"""Clip-region wrapper for draw targets."""

from . import _blend
from ._area import Area, _result
from ._blit_hooks import blit_rect_dispatch, canvas_bytes_per_pixel, crop_buffer


def intersect_rect(x, y, w, h, clip):
    """Intersect a rectangle with a clip ``Area``. Returns ``Area`` or ``None``."""
    if w <= 0 or h <= 0:
        return None
    hit = Area(x, y, w, h).clip(clip)
    if hit.w <= 0 or hit.h <= 0:
        return None
    return hit


def crop_rgb565_buffer(buf, src_w, src_x, src_y, crop_w, crop_h):
    """Extract a sub-rectangle from a top-down RGB565 buffer."""
    return crop_buffer(buf, src_w, src_x, src_y, crop_w, crop_h, 2)


class ClippedCanvas:
    """Proxy that restricts drawing on ``canvas`` to ``clip``.

    Every drawing method (pixels, lines, rectangles, circles, ellipses, arcs,
    triangles, polygons, gradients, blits and text) changes only the pixels
    inside the clip, and ``scroll`` moves only what is inside it. Other
    attributes fall through to ``canvas`` via ``__getattr__``.
    """

    def __init__(self, canvas, clip):
        """Wrap ``canvas`` so drawing is limited to ``clip``.

        Args:
            canvas: Framebuf-compatible draw target.
            clip (Area): Inclusive rectangle in canvas coordinates.
        """
        self._canvas = canvas
        self._clip = clip
        self._graphics_clip = clip

    def __getattr__(self, name):
        return getattr(self._canvas, name)

    @property
    def width(self):
        """Underlying canvas width in pixels."""
        return self._canvas.width

    @property
    def height(self):
        """Underlying canvas height in pixels."""
        return self._canvas.height

    def pixel(self, x, y, c=None):
        """Get or set a pixel if ``(x, y)`` is inside the clip.

        Args:
            x: X coordinate.
            y: Y coordinate.
            c: Color to set. If ``None``, read the existing pixel color.

        Returns:
            On set: ``Area`` of the pixel, or ``None`` if outside the clip.
            On get: pixel color, or ``None`` if outside the clip.
        """
        if not self._clip.contains(x, y):
            return None
        if c is None:
            return self._canvas.pixel(x, y)
        self._canvas.pixel(x, y, c)
        return _result(self, Area(x, y, 1, 1))

    def fill(self, c):
        """Fill the entire clip rectangle with color ``c``.

        Args:
            c: Fill color.

        Returns:
            ``Area`` of the filled clip, or ``None`` if empty.
        """
        return self.fill_rect(self._clip.x, self._clip.y, self._clip.w, self._clip.h, c)

    def fill_rect(self, x, y, w, h, c):
        """Fill the intersection of the given rectangle with the clip.

        Args:
            x: Left edge.
            y: Top edge.
            w: Width.
            h: Height.
            c: Fill color.

        Returns:
            Clipped ``Area`` that was filled, or ``None`` if no overlap.
        """
        hit = intersect_rect(x, y, w, h, self._clip)
        if hit is None:
            return None
        if hasattr(self._canvas, "fill_rect"):
            self._canvas.fill_rect(hit.x, hit.y, hit.w, hit.h, c)
        else:
            for row in range(hit.y, hit.y + hit.h):
                for col in range(hit.x, hit.x + hit.w):
                    self._canvas.pixel(col, row, c)
        return _result(self, hit)

    def hline(self, x, y, w, c):
        """Draw a horizontal line clipped to this region.

        Args:
            x: Start x.
            y: Y coordinate.
            w: Width in pixels.
            c: Color.

        Returns:
            Clipped ``Area``, or ``None`` if no overlap.
        """
        return self.fill_rect(x, y, w, 1, c)

    def vline(self, x, y, h, c):
        """Draw a vertical line clipped to this region.

        Args:
            x: X coordinate.
            y: Start y.
            h: Height in pixels.
            c: Color.

        Returns:
            Clipped ``Area``, or ``None`` if no overlap.
        """
        return self.fill_rect(x, y, 1, h, c)

    def blit_rect(self, buf, x, y, w, h):
        """Blit a packed buffer, cropping to the clip region.

        Args:
            buf: Source bytes for a ``w`` x ``h`` rectangle (canvas bpp).
            x: Destination x.
            y: Destination y.
            w: Source width.
            h: Source height.

        Returns:
            Clipped destination ``Area``, or ``None`` if no overlap.
        """
        hit = intersect_rect(x, y, w, h, self._clip)
        if hit is None:
            return None
        dx = hit.x - x
        dy = hit.y - y
        if dx or dy or hit.w != w or hit.h != h:
            bpp = canvas_bytes_per_pixel(self._canvas)
            if bpp <= 0:
                bpp = 2
            buf = crop_buffer(buf, w, dx, dy, hit.w, hit.h, bpp)
        blit_rect_dispatch(self._canvas, buf, hit.x, hit.y, hit.w, hit.h)
        return _result(self, hit)

    def blit_transparent(self, buf, x, y, w, h, key):
        """Blit a packed buffer with transparency, cropped to the clip.

        Args:
            buf: Source bytes for a ``w`` x ``h`` rectangle (canvas bpp).
            x: Destination x.
            y: Destination y.
            w: Source width.
            h: Source height.
            key: Transparent color key.

        Returns:
            Clipped destination ``Area``, or ``None`` if no overlap.
        """
        from ._shapes import blit_transparent

        hit = intersect_rect(x, y, w, h, self._clip)
        if hit is None:
            return None
        dx = hit.x - x
        dy = hit.y - y
        if dx or dy or hit.w != w or hit.h != h:
            bpp = canvas_bytes_per_pixel(self._canvas)
            if bpp <= 0:
                bpp = 2
            buf = crop_buffer(buf, w, dx, dy, hit.w, hit.h, bpp)
        return blit_transparent(self._canvas, buf, hit.x, hit.y, hit.w, hit.h, key)

    def rect(self, x, y, w, h, c, f=False):
        """Draw a rectangle clipped to this region. Returns the drawn ``Area``."""
        from . import _shapes

        return _shapes.rect(self, x, y, w, h, c, f)

    def line(self, x1, y1, x2, y2, c):
        """Draw a line clipped to this region. Returns the drawn ``Area``."""
        from . import _shapes

        return _shapes.line(self, x1, y1, x2, y2, c)

    def round_rect(self, x, y, w, h, r, c, f=False):
        """Draw a rounded rectangle clipped to this region."""
        from . import _shapes

        return _shapes.round_rect(self, x, y, w, h, r, c, f)

    def circle(self, x, y, r, c, f=False):
        """Draw a circle clipped to this region."""
        from . import _shapes

        return _shapes.circle(self, x, y, r, c, f)

    def ellipse(self, x, y, r1, r2, c, f=False, m=0b1111, w=None, h=None):
        """Draw an ellipse clipped to this region."""
        from . import _shapes

        return _shapes.ellipse(self, x, y, r1, r2, c, f, m, w, h)

    def arc(self, x, y, r, a0, a1, c):
        """Draw an arc clipped to this region."""
        from . import _shapes

        return _shapes.arc(self, x, y, r, a0, a1, c)

    def triangle(self, x0, y0, x1, y1, x2, y2, c, f=False):
        """Draw a triangle clipped to this region."""
        from . import _shapes

        return _shapes.triangle(self, x0, y0, x1, y1, x2, y2, c, f)

    def poly(self, x, y, coords, c, f=False):
        """Draw a polygon from flat coordinates, clipped to this region."""
        from . import _shapes

        return _shapes.poly(self, x, y, coords, c, f)

    def polygon(self, points, x, y, color, angle=0, center_x=0, center_y=0):
        """Draw a polygon from a point list, clipped to this region."""
        from . import _shapes

        return _shapes.polygon(self, points, x, y, color, angle, center_x, center_y)

    def gradient_rect(self, x, y, w, h, c1, c2=None, vertical=True):
        """Fill a rectangle with a gradient, clipped to this region."""
        from . import _shapes

        return _shapes.gradient_rect(self, x, y, w, h, c1, c2, vertical)

    def scroll(self, xstep, ystep):
        """Shift the clip's contents by (xstep, ystep) pixels.

        Pixels outside the clip stay as they are, and pixels shifted in from
        beyond the clip's edge keep their old value, as `FrameBuffer.scroll`
        does.

        Args:
            xstep: Pixels to move right (negative moves left).
            ystep: Pixels to move down (negative moves up).
        """
        hit = self._clip.clip(Area(0, 0, self._canvas.width, self._canvas.height))
        if hit.w <= 0 or hit.h <= 0 or (not xstep and not ystep):
            return
        if abs(xstep) >= hit.w or abs(ystep) >= hit.h:
            return
        pixel = self._canvas.pixel
        # Start at the edge the pixels move toward, so each is read before it is overwritten.
        xs = range(hit.x, hit.x + hit.w) if xstep < 0 else range(hit.x + hit.w - 1, hit.x - 1, -1)
        ys = range(hit.y, hit.y + hit.h) if ystep < 0 else range(hit.y + hit.h - 1, hit.y - 1, -1)
        for y in ys:
            sy = y - ystep
            for x in xs:
                sx = x - xstep
                if hit.x <= sx < hit.x + hit.w and hit.y <= sy < hit.y + hit.h:
                    pixel(x, y, pixel(sx, sy))

    def blit(self, source, x, y, key=-1, palette=None):
        """Copy ``source`` onto the canvas, clipped to this region."""
        from . import _shapes

        return _shapes.blit(self, source, x, y, key, palette)

    def blit_alpha(self, buf, x, y, w, h, color):
        """Blend ``color`` through an alpha mask, cropped to the clip.

        Args:
            buf: One alpha byte per pixel, ``w * h`` of them, row by row.
            x: Destination x.
            y: Destination y.
            w: Mask width.
            h: Mask height.
            color: Tint color.

        Returns:
            Clipped destination ``Area``, or ``None`` if no overlap.
        """
        hit = intersect_rect(x, y, w, h, self._clip)
        if hit is None:
            return None
        dx = hit.x - x
        dy = hit.y - y
        if dx or dy or hit.w != w or hit.h != h:
            buf = crop_buffer(buf, w, dx, dy, hit.w, hit.h, 1)
        self._canvas.blit_alpha(buf, hit.x, hit.y, hit.w, hit.h, color)
        return _result(self, hit)

    def blit_blend(self, buf, alpha, x, y, w, h, scale=1.0, scale_y=None, angle=0.0, opacity=255):
        """Blend a scaled, rotated colour buffer through its alpha buffer, cropped to the clip.

        Args:
            buf: Packed source pixels in the canvas's format, ``w * h`` of them.
            alpha: One alpha byte per source pixel, or ``None`` for opaque.
            x: X of the top-left corner of the transformed result.
            y: Y of the top-left corner of the transformed result.
            w: Source width.
            h: Source height.
            scale: Horizontal scale, and vertical too unless ``scale_y`` is given.
            scale_y: Vertical scale, or ``None`` to use ``scale``.
            angle: Counter-clockwise turn in degrees.
            opacity: Overall opacity, 0 to 255.

        Returns:
            Clipped destination ``Area``, or ``None`` if nothing is drawn.
        """
        sx_q = _blend.scale_q(scale)
        sy_q = sx_q if scale_y is None else _blend.scale_q(scale_y)
        angle_u = _blend.angle_to_u(angle)
        bpp = canvas_bytes_per_pixel(self._canvas)
        if bpp not in (1, 2, 3):
            raise ValueError("blit_blend: unsupported format")
        if opacity < 0 or opacity > 255:
            raise ValueError("blit_blend: opacity must be 0 to 255")
        p = _blend.plan(w, h, sx_q, sy_q, angle_u)
        _blend.check_buffers(bpp, buf, alpha, w, h)
        if not p[0] or not opacity:
            return None
        hit = intersect_rect(x, y, p[0], p[1], self._clip)
        if hit is None:
            return None
        if hit.x == x and hit.y == y and hit.w == p[0] and hit.h == p[1]:
            self._canvas.blit_blend(buf, alpha, x, y, w, h, scale, scale_y, angle, opacity)
        else:
            part, part_alpha = _blend.resample(p, w, h, buf, alpha, bpp, hit.x - x, hit.y - y, hit.w, hit.h)
            self._canvas.blit_blend(part, part_alpha, hit.x, hit.y, hit.w, hit.h, 1.0, None, 0.0, opacity)
        return _result(self, hit)

    def text(self, s, x, y, c=1, scale=1, inverted=False, font_data=None, height=8):
        """Draw romfont text clipped to this region.

        Glyphs are rendered via `fill_rect` on ``self``, so pixels
        outside the clip are discarded (unlike falling through to the
        underlying canvas ``text``, which draws unclipped).

        Args:
            s: Text to draw.
            x: Left edge.
            y: Top edge.
            c: Foreground color.
            scale: Glyph scale factor.
            inverted: Mirror glyphs when True.
            font_data: Optional romfont bytes / path.
            height: Romfont height (8, 14, or 16).

        Returns:
            Unclipped text ``Area`` (same contract as ``FrameBuffer.text``).
        """
        from . import _font

        return _font.text(
            self,
            s,
            x,
            y,
            c,
            scale=scale,
            inverted=inverted,
            font_data=font_data,
            height=height,
        )

    def text8(self, s, x, y, c=1, scale=1, inverted=False, font_data=None):
        """Draw 8px-high romfont text clipped to this region."""
        from . import _font

        return _font.text8(
            self, s, x, y, c, scale=scale, inverted=inverted, font_data=font_data
        )

    def text14(self, s, x, y, c=1, scale=1, inverted=False, font_data=None):
        """Draw 14px-high romfont text clipped to this region."""
        from . import _font

        return _font.text14(
            self, s, x, y, c, scale=scale, inverted=inverted, font_data=font_data
        )

    def text16(self, s, x, y, c=1, scale=1, inverted=False, font_data=None):
        """Draw 16px-high romfont text clipped to this region."""
        from . import _font

        return _font.text16(
            self, s, x, y, c, scale=scale, inverted=inverted, font_data=font_data
        )


class ClipContext:
    """Context manager that pushes a clip rectangle onto a `Draw` stack.

    Entering returns the effective (intersected) clip ``Area``. Nested
    ``with draw.clip(...)`` blocks intersect.
    """

    def __init__(self, draw, area):
        """Bind this context to ``draw`` and the clip ``area``.

        Args:
            draw (Draw): Draw instance whose clip stack is updated.
            area (Area): Clip rectangle to push on enter.
        """
        self._draw = draw
        self._area = area

    def __enter__(self):
        """Push the clip and return the effective clip ``Area``."""
        self._draw._clip_stack.append(self._area)
        return self._draw._effective_clip()

    def __exit__(self, exc_type, exc, tb):
        """Pop the clip rectangle from the draw stack."""
        self._clip_stack_pop()

    def _clip_stack_pop(self):
        self._draw._clip_stack.pop()
