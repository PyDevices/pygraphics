/*
 * Image codec helpers.
 *
 * These functions are pure and I/O-free: they decode/encode image byte streams
 * that live entirely in memory. The actual reading and writing of files is done
 * by the bindings, through Python's own open(), so that the same codec works on every port, including bare-metal
 * targets that have no host filesystem.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef GFX_FILES_H
#define GFX_FILES_H

#include <stddef.h>
#include <stdint.h>

#include "gfx_core.h"
#include "gfx_framebuffer.h"

/* Decoded image + its backing buffer. Used by the CPython binding, which
 * owns a malloc'd pixel buffer. */
typedef struct gfx_image_fb {
    uint8_t *buffer;
    size_t buffer_len;
    int width;
    int height;
    int format;
    int owns_buffer;
} gfx_image_fb_t;

/* Result of probing an encoded image (PBM/PGM/BMP) held in memory. */
typedef struct gfx_image_info {
    int width;
    int height;
    int format;          /* one of the GFX_* framebuffer formats */
    size_t buffer_len;   /* decoded framebuffer size, in bytes */
    size_t src_offset;   /* offset of pixel data within the encoded bytes */
} gfx_image_info_t;

/* Inspect encoded image bytes (P4 PBM, P5 PGM, or BM BMP565) and fill `info`
 * without decoding pixels. Returns 0 on success, -1 if unrecognized/invalid. */
int gfx_image_probe(const uint8_t *data, size_t len, gfx_image_info_t *info);

/* Decode probed image bytes into `dst` (must be at least info->buffer_len).
 * Returns 0 on success, -1 on bounds/format error. */
int gfx_image_decode(const uint8_t *data, size_t len, const gfx_image_info_t *info,
    uint8_t *dst, size_t dst_len);

/* Compute the encoded size (and file extension without the dot) for a
 * framebuffer that would be written with gfx_image_encode(). Returns 0 on
 * success, -1 if the framebuffer format cannot be encoded. */
int gfx_image_encoded_size(const gfx_fb_t *fb, size_t *out_len, const char **out_ext);

/* Encode a framebuffer into `dst` (must be at least the size reported by
 * gfx_image_encoded_size()). Writes the encoded length to *out_len. Returns 0
 * on success, -1 on error. */
int gfx_image_encode(const gfx_fb_t *fb, uint8_t *dst, size_t dst_len, size_t *out_len);

/* PNG is pngio's: pygraphics hands it the framebuffer's pixels. These say when
 * a save is PNG and what pngio calls the pixels. */

/* pngio's format codes. */
#define GFX_PNGIO_RGB565 0
#define GFX_PNGIO_GS8 1
#define GFX_PNGIO_RGB888 2
#define GFX_PNGIO_MONO_HLSB 3

/* Whether path ends ".png", in any case. */
int gfx_image_png_named(const char *path);

/* Whether a save to `path` writes PNG: for a ".png" name or an RGB888
 * framebuffer, as the pure-Python save_image does. */
int gfx_image_png_wanted(int format, const char *path);

/* pngio's format code for a framebuffer format, or -1 when PNG can't take it. */
int gfx_image_pngio_format(int format);

/* Whether data starts with PNG's signature. */
int gfx_image_is_png(const uint8_t *data, size_t len);

/* Bytes from the start of a tight width x height framebuffer to the end of
 * its last pixel, for a format gfx_image_pngio_format takes. */
size_t gfx_image_pngio_len(int format, int width, int height);

/* Free a decoded image's buffer (the CPython binding's). */
#if GFX_ENABLE_HOST_STDIO
void gfx_image_fb_free(gfx_image_fb_t *img);
#endif

#endif
