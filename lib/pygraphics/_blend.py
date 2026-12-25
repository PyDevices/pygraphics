# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT

"""Blit a colour buffer through its own alpha buffer, scaled and rotated.

Everything here is integer arithmetic, the same sums ``src/gfx_framebuffer.c``
does, so the compiled module and this package land on the same pixels and the
native ``.mpy`` needs no math library. Scales are signed 16.16 numbers, and an
angle is a whole number of 1/65536 turns.
"""

from struct import pack, unpack_from

from ._trig import _SIN_Q15

_QUARTER = (0, 65536, 0, -65536)


def _check(ok, message):
    if not ok:
        raise ValueError("blit_blend: " + message)


def scale_q(scale):
    """Return a scale as a signed 16.16 integer."""
    _check(-1024 <= scale <= 1024, "size, scale or angle out of range")
    return int(scale * 65536)


def angle_to_u(angle):
    """Return a counter-clockwise angle in degrees as 1/65536 of a turn."""
    _check(-1000000 <= angle <= 1000000, "size, scale or angle out of range")
    return int(angle * 65536 / 360)


def sin_cos(u):
    """Return 16.16 ``(sin, cos)`` of ``u`` 1/65536 turns."""
    u &= 0xFFFF
    if (u & 0x3FFF) == 0:
        q = u >> 14
        return _QUARTER[q], _QUARTER[(q + 1) & 3]
    i = u >> 8
    f = u & 255
    s0 = _SIN_Q15[i]
    c0 = _SIN_Q15[(i + 64) & 255]
    s = s0 + (((_SIN_Q15[(i + 1) & 255] - s0) * f) >> 8)
    c = c0 + (((_SIN_Q15[(i + 65) & 255] - c0) * f) >> 8)
    return s * 2, c * 2


def _div(n, d):
    """``n / d`` rounded toward zero."""
    q = abs(n) // abs(d)
    return -q if (n < 0) != (d < 0) else q


def plan(w, h, sx_q, sy_q, angle_u):
    """Work out where a ``w`` x ``h`` source lands.

    Returns ``(bw, bh, fast, a, b, c, d)``: the bounding box of the result (0 x 0
    when nothing is drawn), whether the source is copied as it is, and the
    inverse map from a destination offset from the box centre, in half pixels,
    to a source offset from the source centre in 2 x 16.16 units.
    """
    _check(w >= 0 and h >= 0, "negative width or height")
    _check(w <= 32767 and h <= 32767, "size, scale or angle out of range")
    sxa = abs(sx_q)
    sya = abs(sy_q)
    _check(sxa <= (1 << 26) and sya <= (1 << 26), "size, scale or angle out of range")
    if w == 0 or h == 0 or sxa == 0 or sya == 0:
        return 0, 0, False, 0, 0, 0, 0
    s, c = sin_cos(angle_u)
    wq = w * sxa
    hq = h * sya
    bw = (((wq * abs(c) + hq * abs(s)) >> 16) + 65535) >> 16
    bh = (((wq * abs(s) + hq * abs(c)) >> 16) + 65535) >> 16
    fast = sx_q == 65536 and sy_q == 65536 and (angle_u & 0xFFFF) == 0
    return bw, bh, fast, _div(c * 65536, sx_q), _div(-s * 65536, sx_q), _div(s * 65536, sy_q), _div(c * 65536, sy_q)


def _mix(fmt_bits, s, d, a):
    out = 0
    for shift, top in fmt_bits:
        out |= ((((s >> shift) & top) * a + ((d >> shift) & top) * (255 - a) + 127) // 255) << shift
    return out


def _read(bpp, buf, k):
    if bpp == 2:
        return buf[k * 2] | (buf[k * 2 + 1] << 8)
    if bpp == 3:
        return (buf[k * 3] << 16) | (buf[k * 3 + 1] << 8) | buf[k * 3 + 2]
    return buf[k]


def sources(p, w, h, rx, ry, rw, rh):
    """Yield, for each pixel of an ``rw`` x ``rh`` part of the box starting at
    ``(rx, ry)``, the source index it samples or ``-1`` for none."""
    bw, bh, fast, a, b, c, d = p
    for j in range(rh):
        dxh = 2 * rx + 1 - bw
        dyh = 2 * (ry + j) + 1 - bh
        u2 = a * dxh + b * dyh + (w << 16)
        v2 = c * dxh + d * dyh + (h << 16)
        for _ in range(rw):
            su = u2 >> 17
            sv = v2 >> 17
            u2 += 2 * a
            v2 += 2 * c
            yield sv * w + su if 0 <= su < w and 0 <= sv < h else -1


def check_buffers(bpp, buf, alpha, w, h):
    """Raise ``ValueError`` when ``buf`` or ``alpha`` is shorter than the source."""
    _check(len(buf) >= w * h * bpp, "buffer shorter than w*h pixels")
    _check(alpha is None or len(alpha) >= w * h, "alpha shorter than w*h")


def draw(fb, bpp, bits, buf, alpha, x, y, w, h, p, opacity):
    """Blend into ``fb`` and return the clipped ``(x, y, w, h)`` it touched."""
    bw, bh, fast, a, b, c, d = p
    x0 = max(0, x)
    y0 = max(0, y)
    x1 = min(fb.width, x + bw)
    y1 = min(fb.height, y + bh)
    if x0 >= x1 or y0 >= y1:
        return 0, 0, 0, 0
    pixel = fb.pixel
    for k_row in range(y0, y1):
        if fast:
            ks = range((k_row - y) * w + (x0 - x), (k_row - y) * w + (x1 - x))
        else:
            ks = sources(p, w, h, x0 - x, k_row - y, x1 - x0, 1)
        i = x0 - 1
        for k in ks:
            i += 1
            if k < 0:
                continue
            al = 255 if alpha is None else alpha[k]
            if opacity != 255:
                al = (al * opacity + 127) // 255
            if al == 0:
                continue
            s = _read(bpp, buf, k)
            pixel(i, k_row, s if al == 255 else _mix(bits, s, pixel(i, k_row), al))
    return x0, y0, x1 - x0, y1 - y0


def resample(p, w, h, buf, alpha, bpp, rx, ry, rw, rh):
    """Sample part of the box into new ``(colour, alpha)`` buffers."""
    out = bytearray(rw * rh * bpp)
    out_alpha = bytearray(rw * rh)
    for o, k in enumerate(sources(p, w, h, rx, ry, rw, rh)):
        if k >= 0:
            out_alpha[o] = 255 if alpha is None else alpha[k]
            out[o * bpp : (o + 1) * bpp] = buf[k * bpp : (k + 1) * bpp]
    return out, out_alpha


def scale_buffer(buf, w, h, new_w, new_h, bytes_per_pixel):
    """Return ``buf`` resized by nearest pixel, as a new ``bytearray``."""
    bpp = bytes_per_pixel
    error = None
    if not 1 <= bpp <= 4:
        error = "bytes_per_pixel must be 1 to 4"
    elif min(w, h, new_w, new_h) < 0:
        error = "negative width or height"
    elif max(w, h, new_w, new_h) > 32767 or new_w * new_h * bpp > 0x7FFFFFFF:
        error = "size out of range"
    elif len(buf) < w * h * bpp:
        error = "buffer shorter than w*h pixels"
    elif new_w and new_h and not (w and h):
        error = "empty source"
    if error:
        raise ValueError("scale_buffer: " + error)
    row_len = new_w * bpp
    out = bytearray(row_len * new_h)
    if not out:
        return out
    src = memoryview(buf)
    dst = memoryview(out)
    cols = [x * w // new_w for x in range(new_w)]
    # Whole 2- and 4-byte pixels go through struct; 3 bytes go one at a time.
    code = "H" if bpp == 2 else "I" if bpp == 4 else None
    if bpp == 3:
        cols = [c * 3 + k for c in cols for k in range(3)]
    last = -1
    row = b""
    for y in range(new_h):
        sy = y * h // new_h
        if sy != last:
            last = sy
            if code:
                pixels = unpack_from("<%d%s" % (w, code), buf, sy * w * bpp)
                row = pack("<%d%s" % (new_w, code), *[pixels[c] for c in cols])
            else:
                line = src[sy * w * bpp : (sy + 1) * w * bpp]
                row = bytes([line[c] for c in cols])
        dst[y * row_len : (y + 1) * row_len] = row
    return out
