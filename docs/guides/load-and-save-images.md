# Load and save images

## Save a picture

`fb.save(name)` writes a file in the type that fits the pixel format: BMP for
`RGB565`, PGM for greyscale, PBM for `MONO_HLSB`, PNG for `RGB888`. If the
name doesn't end in that type's extension, the extension is added, and the
name it wrote is returned.

```python
from pygraphics import FrameBuffer, RGB565, GS8

fb = FrameBuffer(bytearray(64 * 64 * 2), 64, 64, RGB565)
fb.fill(0x001F)
print(fb.save("sky.bmp"))        # sky.bmp

grey = FrameBuffer(bytearray(64 * 64), 64, 64, GS8)
grey.gradient_rect(0, 0, 64, 64, 0, 255)
print(grey.save("ramp"))         # ramp.pgm
```

`pygraphics.save_image(fb, name)` does the same thing as a function. The full
list of formats and file types is under [Formats](../reference/formats.md#which-file-each-format-saves-as).

A name ending in `.png` saves an `RGB565`, `GS8` or `MONO_HLSB` picture as
PNG; a `MONO_HLSB` one becomes a one-bit PNG. PNG is the `pngio` module's
work: OmniPython firmware has it built in, and on CPython it comes with the
`omnipython-desktop` package and needs Pillow. Without it, saving or loading
a PNG raises an `ImportError`.

`save()` also takes a binary stream instead of a name, and then returns
`None`. With no name to go by, it writes the type that fits the format, so
only `RGB888` writes PNG:

```python
import io

out = io.BytesIO()
grey.save(out)
print(out.getvalue()[:2])        # b'P5'
```

## Load a picture

`load_image(path)` reads a BMP, PGM, PBM or PNG file, works out which from
the file itself, and returns a `FrameBuffer`. A PNG comes back as `RGB565`,
decoded by `pngio`:

```python
import pygraphics

sky = pygraphics.load_image("sky.bmp")
print(sky.width, sky.height)      # 64 64
fb.blit(sky, 0, 0)
```

Instead of a path, `load_image` takes the file's bytes, or a binary stream
it reads to the end, the way `pngio`, `jpegio` and `svgio` do. So do
`bmp_to_framebuffer`, `pbm_to_framebuffer`, `pgm_to_framebuffer` and
`FrameBuffer.from_file`.

The whole image goes into memory. BMP files must be 16-bit RGB565, which is
what GIMP writes when you export as BMP with "R5 G6 B5" under advanced
options.

## Stream a large BMP

An image bigger than your board's free memory can still be shown in pieces.
`BMP565` opens an RGB565 BMP and lets you slice out a rectangle;
`streamed=True` reads only the rows you ask for:

```python
from pygraphics import BMP565

bg = BMP565("sky.bmp", streamed=True)
tile = bg[0:16, 0:16]             # x from 0 to 16, y from 0 to 16
display_drv.blit_rect(tile, 0, 0, 16, 16)
```

A slice is raw RGB565 bytes, ready for a display driver's `blit_rect`.
`bg(x, y, w, h)` is the same as `bg[x:x + w, y:y + h]`.

## Draw an icon in any colour

An icon stored as an 8-bit alpha mask, one byte per pixel, says how much of a
colour to lay down at each pixel: 0 leaves the screen as it is, 255 covers it
completely, and the values between give smooth edges. `fb.blit_alpha(mask, x,
y, w, h, color)` draws the mask tinted with `color`, so one mask serves every
colour:

```python
from pygraphics import FrameBuffer, RGB565

# A 4 x 4 mask: a soft-edged square.
mask = memoryview(b"\x00\x80\x80\x00\x80\xff\xff\x80\x80\xff\xff\x80\x00\x80\x80\x00")

fb = FrameBuffer(bytearray(16 * 8 * 2), 16, 8, RGB565)
fb.fill(0x0000)
fb.blit_alpha(mask, 1, 2, 4, 4, 0xF800)    # red
fb.blit_alpha(mask, 7, 2, 4, 4, 0x07E0)    # green
print(hex(fb.pixel(2, 3)))                 # 0xf800
```

`color` is a pixel value in the framebuffer's own format, the number `pixel`
takes: `0xF800` is red in `RGB565`, `0xFF0000` is red in `RGB888`. Each colour
channel is blended as `(color * a + old * (255 - a) + 127) // 255`, on the
channels as stored (5, 6 and 5 bits in `RGB565`), the same way in every
package. `blit_alpha` works on `RGB565`, `RGB888` and `GS8` and raises a
`ValueError` on any other format, or when the mask is shorter than `w * h`.
Parts of the mask outside the framebuffer are clipped.

Keep icon data that you freeze into firmware as `memoryview(b"...")`, not
`bytearray(...)`. A `bytes` literal in frozen code stays in flash, and
`blit_alpha` reads a memoryview over it in place. A `bytearray` is writable,
so importing the module copies its data into RAM, even when the module is
frozen. `blit_alpha` never copies the mask, so a frozen icon costs no RAM at
all. [blit_alpha_icons.py](https://github.com/PyDevices/pygraphics/blob/main/examples/blit_alpha_icons.py)
draws shapes from masks it builds in code.

## Resize a picture once

`scale_buffer` returns a resized copy of a packed pixel buffer, so you can size a
picture for your screen when you load it rather than on every frame. Call it for
the colours and again for the alpha plane, then draw both as below:

```python
import pygraphics

colours = bytes(range(32))  # 4 x 4 RGB565 pixels
alpha = bytes([255] * 16)
big_colours = pygraphics.scale_buffer(colours, 4, 4, 6, 6, 2)  # 2 bytes a pixel
big_alpha = pygraphics.scale_buffer(alpha, 4, 4, 6, 6, 1)  # 1 byte a pixel
```

## Draw a sprite through its own transparency

A sprite with soft edges is two buffers of the same size: the colours, packed
in the framebuffer's format, and one alpha byte per pixel. `fb.blit_alpha`
tints a mask with a single colour. `fb.blit_blend(buf, alpha, x, y, w, h)`
lays each pixel down in its own colour, so the sprite keeps its edges over any
background, and it can scale and turn the sprite as it goes:

```python
from pygraphics import FrameBuffer, RGB565

# A 4 x 2 sprite: two red pixels with soft edges, then two green ones.
colours = bytes([0x00, 0xF8, 0x00, 0xF8, 0xE0, 0x07, 0xE0, 0x07] * 2)
alpha = bytes([0x80, 0xFF, 0xFF, 0x80, 0x80, 0xFF, 0xFF, 0x80])

fb = FrameBuffer(bytearray(24 * 16 * 2), 24, 16, RGB565)
fb.fill(0x0000)
fb.blit_blend(colours, alpha, 1, 1, 4, 2)                         # as drawn
fb.blit_blend(colours, alpha, 6, 1, 4, 2, scale=2.0)              # twice the size
fb.blit_blend(colours, alpha, 14, 1, 4, 2, scale=2.0, angle=30)   # turned 30 degrees
print(fb.pixel(2, 1))                                             # 63488
```

`alpha=None` draws the sprite opaque. `scale` is the horizontal scale and, with
no `scale_y`, the vertical one too; a negative value flips that way, and 0
draws nothing. `angle` turns the sprite counter-clockwise in degrees about its
centre, the way `pygame.transform.rotate` does. The `(x, y)` you give is the
top-left corner of the box that holds the scaled and turned sprite, so the
sprite stays put in the middle of that box as the angle changes. Every
destination pixel takes the nearest source pixel, with no smoothing between
them. `opacity`, from 0 to 255, fades the whole sprite: each alpha `a` becomes
`(a * opacity + 127) // 255` before the blend, which is the one `blit_alpha`
uses.

The call returns the part of the box that landed inside the framebuffer as an
`Area`, or `Area(0, 0, 0, 0)` when nothing was drawn. On a `ClippedCanvas` it
returns `None` for nothing drawn, as the canvas's other calls do. It works on
`RGB565`, `RGB888` and `GS8`, and raises a `ValueError` for any other format,
a buffer shorter than `w * h` pixels, an `opacity` outside 0 to 255, or a scale, size or angle too large to
work out (a scale beyond 1024, a width or height beyond 32767). `scale` and
`angle` are converted from floating point once per call; after that every pixel
is worked out with whole-number arithmetic, so the compiled module, the
pure-Python package and the native `.mpy` draw the same pixels.

`FrameBuffer.blit_blend` allocates no buffers. `ClippedCanvas.blit_blend`
allocates a temporary colour buffer and alpha buffer, sized to the visible
region, when a sprite crosses the clip.

To draw many sprites at once, give `fb.blit_batch` a list of
`(buf, alpha, x, y, w, h)` records, each with an optional `opacity` on the end.
It draws them in order, clipped to the framebuffer, as if you had called
`blit_blend` for each, but with one call into the compiled module. It returns
nothing, and if a record is bad the draws before it stay visible.

A record with eight fields, `(kind, x, y, w, h, color, fill, mask)`, draws a
shape or a glyph mask between the sprites, in the same order: kind `1` is a
line from `(x, y)` to `(w, h)`, `2` a rectangle, `3` a circle of radius `w`,
and `4` a coverage mask drawn like `blit_alpha`. Pass `0` for fields a kind
doesn't use, and `None` for `mask` unless the kind is `4`.

Sprites that share an alpha buffer are cheaper still: the compiled module works
out where each row of a small alpha buffer is empty once and skips those pixels.

## Turn a picture into Python source

The pure-Python package can write a framebuffer out as a `.py` module, so an
icon can be frozen into firmware or imported like any other module:

```python
fb.export("icon.py")

import icon
again = FrameBuffer.from_module(icon)
```

`export`, `export_framebuffer`, `from_bitmap` and `from_module` are in the
pure-Python package only; the compiled package leaves them out because they
write and read Python source, which is preparation work rather than drawing.
On CPython with the compiled package, run that step with the pure package on
your path. [Platforms](../reference/platforms.md#names-only-the-pure-python-package-has)
lists them.
