# SPDX-FileCopyrightText: 2026 Brad Barnett
#
# SPDX-License-Identifier: MIT

"""Load and save ``FrameBuffer`` images (PBM, PGM, RGB565 BMP, and PNG through
``pngio``) and export modules."""

import io

from ._bmp565 import load_bmp565_buffer, read_bmp565_header, write_bmp565_file
from ._framebuf_plus import (
    GS2_HMSB,
    GS4_HMSB,
    GS8,
    MONO_HLSB,
    RGB565,
    RGB888,
    FrameBuffer,
)

# Framebuffer formats that ``save_image`` can write, keyed by file extension.
_SAVE_FORMATS = {
    MONO_HLSB: "pbm",
    GS2_HMSB: "pgm",
    GS4_HMSB: "pgm",
    GS8: "pgm",
    RGB565: "bmp",
    RGB888: "png",
}

# PGM's max value for each greyscale format.
_PGM_MAX = {GS2_HMSB: 3, GS4_HMSB: 15, GS8: 255}

_PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _read_source(source):
    """The whole of ``source`` as bytes, taken the way ``pngio``, ``jpegio`` and
    ``svgio`` take one: a path is opened and read, a bytes-like object is used as
    it is, and anything else is a binary stream, read to the end."""
    if isinstance(source, str):
        with open(source, "rb") as f:
            return f.read()
    if hasattr(source, "read"):
        return source.read()
    return source


def _write_target(target, data):
    """Write ``data`` to a path, or to a binary stream."""
    if isinstance(target, str):
        with open(target, "wb") as f:
            f.write(data)
    else:
        target.write(data)


def _pngio():
    try:
        import pngio
    except ImportError:
        raise ImportError(
            "PNG needs pngio: OmniPython firmware has it built in; "
            "on CPython install omnipython-desktop and Pillow (pip install pillow)"
        ) from None
    return pngio


def _header_line(data, i):
    """One PNM header line from ``data[i:]``, skipping ``#`` comments: the line
    without its newline, and where the next one starts."""
    n = len(data)
    while True:
        end = i
        while end < n and data[end] != 10:
            end += 1
        if end >= n:
            raise ValueError("Unexpected end of image header")
        line = bytes(data[i:end])
        i = end + 1
        if line and line[0] == 35:  # comment
            continue
        return line, i


def _pixels(data, i, n):
    """A writable copy of ``n`` pixel bytes from ``data[i:]``."""
    if len(data) < i + n:
        raise ValueError("Truncated image pixel data")
    return bytearray(memoryview(data)[i : i + n])


def _load_pbm(data):
    if bytes(data[:3]) != b"P4\n":
        raise ValueError("Invalid PBM file")
    dims, i = _header_line(data, 3)
    dims = dims.split()
    if len(dims) != 2:
        raise ValueError("Invalid PBM dimensions")
    width, height = int(dims[0]), int(dims[1])
    return FrameBuffer(_pixels(data, i, (width + 7) // 8 * height), width, height, MONO_HLSB)


def _load_pgm(data):
    if bytes(data[:3]) != b"P5\n":
        raise ValueError("Invalid PGM file")
    dims, i = _header_line(data, 3)
    dims = dims.split()
    if len(dims) != 2:
        raise ValueError("Invalid PGM dimensions")
    width, height = int(dims[0]), int(dims[1])
    max_value, i = _header_line(data, i)
    max_value = int(max_value)
    if max_value == 3:
        format = GS2_HMSB
        array_size = (width + 3) // 4 * height
    elif max_value == 15:
        format = GS4_HMSB
        array_size = (width + 1) // 2 * height
    elif max_value == 255:
        format = GS8
        array_size = width * height
    else:
        raise ValueError(f"Unsupported max value {max_value}")
    return FrameBuffer(_pixels(data, i, array_size), width, height, format)


def _load_bmp(data):
    f = io.BytesIO(data)
    width, height, data_offset = read_bmp565_header(f)
    buffer = load_bmp565_buffer(f, width, height, data_offset)
    return FrameBuffer(buffer, width, height, RGB565)


def _load_png(data):
    """An RGB565 ``FrameBuffer`` from a PNG's bytes, decoded by ``pngio``."""
    decoder = _pngio().PngDecoder()
    width, height = decoder.open(data)
    buffer = bytearray(width * height * 2)
    decoder.decode(buffer)
    return FrameBuffer(buffer, width, height, RGB565)


def load_image(source):
    """Load a ``FrameBuffer`` from a PBM, PGM, RGB565 BMP or PNG image.

    PNG is decoded by ``pngio`` into an RGB565 framebuffer.

    Args:
        source: A path, the file's bytes, or a binary stream to read.

    Returns:
        FrameBuffer: The loaded image.
    """
    data = _read_source(source)
    header = bytes(data[:2])
    if header == b"P4":
        return _load_pbm(data)
    if header == b"P5":
        return _load_pgm(data)
    if header == b"BM":
        return _load_bmp(data)
    if bytes(data[:8]) == _PNG_SIGNATURE:
        return _load_png(data)
    raise ValueError(f"Unsupported image (header {header!r})")


def _png_bytes(fb):
    """``fb``'s pixels as a PNG, encoded by ``pngio``. pygraphics has no PNG
    code of its own."""
    if fb.format not in (RGB565, RGB888, GS8, MONO_HLSB):
        raise ValueError(f"PNG save not supported for format {fb.format}")
    pngio = _pngio()
    if pngio.RGB565 != RGB565:
        raise ImportError("pngio is older than pygraphics: its formats aren't framebuf's numbers")
    return pngio.PngEncoder().encode(fb.buffer, fb.width, fb.height, format=fb.format)


def _encode(fb, png):
    """``fb`` as the bytes of its file: PNG when ``png``, else PBM, PGM or BMP."""
    if png:
        return _png_bytes(fb)
    if fb.format == MONO_HLSB:
        header = f"P4\n{fb.width} {fb.height}\n"
    elif fb.format in _PGM_MAX:
        header = f"P5\n{fb.width} {fb.height}\n{_PGM_MAX[fb.format]}\n"
    elif fb.format == RGB565:
        f = io.BytesIO()
        write_bmp565_file(f, fb.buffer, fb.width, fb.height)
        return f.getvalue()
    else:
        raise ValueError(f"Save not supported for format {fb.format}")
    return header.encode() + bytes(fb.buffer)


def save_image(fb, target=None):
    """Save a ``FrameBuffer`` to PBM, PGM, BMP, or PNG based on format or filename.

    MONO_HLSB → PBM, GS2/GS4/GS8 → PGM, RGB565 → BMP, RGB888 → PNG. A path
    ending in ``.png`` writes PNG for MONO_HLSB, GS8 and RGB565 too. PNG is
    encoded by ``pngio``. Other formats raise ``ValueError``.

    Args:
        fb: The framebuffer to save.
        target: A path, given the format's extension unless it already ends
            with it, or a binary stream to write to. Defaults to ``screenshot``.

    Returns:
        The path written, or None for a stream.
    """
    if target is None:
        target = "screenshot"
    if not isinstance(target, str):
        _write_target(target, _encode(fb, fb.format == RGB888))
        return None

    file_ext = target.rsplit(".", 1)[-1].lower() if "." in target else None
    png = file_ext == "png" or fb.format == RGB888
    ext = "png" if png else _SAVE_FORMATS.get(fb.format)
    if ext is None:
        raise ValueError(f"Save not supported for format {fb.format}")
    if file_ext != ext:
        target += f".{ext}"
    _write_target(target, _encode(fb, png))
    return target


def pbm_to_framebuffer(source):
    """
    Load a PBM image as a MONO_HLSB FrameBuffer.

    Args:
        source: A path, the file's bytes, or a binary stream to read.

    Returns:
        FrameBuffer: Loaded monochrome framebuffer.
    """
    return _load_pbm(_read_source(source))


def pgm_to_framebuffer(source):
    """
    Load a PGM image as a GS2_HMSB, GS4_HMSB or GS8 FrameBuffer.

    Args:
        source: A path, the file's bytes, or a binary stream to read.

    Returns:
        FrameBuffer: Loaded greyscale framebuffer (format from max value).
    """
    return _load_pgm(_read_source(source))


def bmp_to_framebuffer(source):
    """
    Load an RGB565 BMP image as a FrameBuffer.

    Args:
        source: A path, the file's bytes, or a binary stream to read.

    Returns:
        FrameBuffer: Loaded RGB565 framebuffer.
    """
    data = _read_source(source)
    if bytes(data[:2]) != b"BM":
        raise ValueError("Invalid BMP file")
    return _load_bmp(data)


def _bytes_literal_lines(data, width=16):
    lines = []
    for i in range(0, len(data), width):
        chunk = data[i : i + width]
        lit = "".join(f"\\x{b:02x}" for b in chunk)
        cont = "\\" if i + width < len(data) else ""
        lines.append(f"b'{lit}'{cont}")
    return lines


def export_framebuffer(fb, filename):
    """Export a ``FrameBuffer`` as an importable ``.py`` bitmap module.

    Format::

        WIDTH = …
        HEIGHT = …
        FORMAT = …
        BITMAP = bytearray(
        b'…'\\
        b'…'
        )

    ``BITMAP`` is a writable ``bytearray`` so MicroPython can wrap it in a
    ``FrameBuffer`` without copying. Prefer `FrameBuffer.from_bitmap` to
    load. Differs from `Font.export`, which keeps a read-only
    ``memoryview`` for glyph indexing.
    """
    if not filename.endswith(".py"):
        filename += ".py"
    data = bytes(fb.buffer)
    lines = [
        f"WIDTH = {int(fb.width)}",
        f"HEIGHT = {int(fb.height)}",
        f"FORMAT = {int(fb.format)}",
        "BITMAP = bytearray(",
    ]
    lines.extend(_bytes_literal_lines(data))
    lines.append(")")
    lines.append("")
    with open(filename, "w") as f:
        f.write("\n".join(lines) + "\n")
    return filename
