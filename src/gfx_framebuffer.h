/*
 * Framebuffer pixel format operations.
 * SPDX-License-Identifier: MIT
 */
#ifndef GFX_FRAMEBUFFER_H
#define GFX_FRAMEBUFFER_H

#include <stddef.h>
#include <stdint.h>

#include "gfx_core.h"

typedef struct gfx_fb {
    void *buf;
    uint16_t width;
    uint16_t height;
    uint16_t stride;
    uint8_t format;
} gfx_fb_t;

int gfx_fb_validate_buffer(size_t buf_len, int width, int height, int format, int *stride_io);
int gfx_fb_color_depth(int format);

void gfx_fb_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col);
uint32_t gfx_fb_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y);
void gfx_fb_setpixel_checked(const gfx_fb_t *fb, int x, int y, int col, int mask);
void gfx_fb_fill_rect_raw(const gfx_fb_t *fb, int x, int y, int w, int h, uint32_t col);
gfx_area_t gfx_fb_fill_rect(const gfx_fb_t *fb, int x, int y, int w, int h, uint32_t col);
gfx_area_t gfx_fb_fill(const gfx_fb_t *fb, uint32_t col);

void gfx_fb_canvas_init(gfx_canvas_t *canvas, const gfx_fb_t *fb);
void gfx_fb_scroll(gfx_fb_t *fb, int xstep, int ystep);

/* Results of gfx_fb_blit_alpha. */
#define GFX_ALPHA_OK 0
#define GFX_ALPHA_BAD_FORMAT (-1)
#define GFX_ALPHA_BAD_SIZE (-2)
#define GFX_ALPHA_SHORT_BUFFER (-3)

/* Blend ``color`` over the framebuffer through an 8-bit alpha mask of w*h
 * bytes (row-major, stride w), clipped to the framebuffer. The mask is only
 * read, never copied. ``color`` is a pixel value in the framebuffer's own
 * format. Returns one of GFX_ALPHA_*. */
int gfx_fb_blit_alpha(const gfx_fb_t *fb, const uint8_t *alpha, size_t alpha_len, int x, int y, int w, int h, int color);

/* Results of gfx_fb_blit_blend and gfx_blend_plan. */
#define GFX_BLEND_OK 0
#define GFX_BLEND_BAD_FORMAT (-1)
#define GFX_BLEND_BAD_SIZE (-2)
#define GFX_BLEND_SHORT_BUFFER (-3)
#define GFX_BLEND_SHORT_ALPHA (-4)
#define GFX_BLEND_BAD_OPACITY (-5)
#define GFX_BLEND_TOO_LARGE (-6)

/* Where a w x h source lands once it is scaled and rotated. Every number is
 * an integer, so the native .mpy needs no floating point and C and Python
 * agree to the pixel. ``bw`` x ``bh`` is the bounding box of the result (0 x 0
 * when nothing is drawn). ``a``..``d`` map a destination offset from the box
 * centre, in half pixels, to a source offset from the source centre in
 * 2 x 16.16 units: u = a*dx + b*dy, v = c*dx + d*dy. */
typedef struct {
    int w, h;
    int bw, bh;
    int fast; /* unscaled and unrotated: copy rows */
    int64_t a, b, c, d;
} gfx_blend_plan_t;

/* ``scale_x_q`` and ``scale_y_q`` are signed 16.16 scales, ``angle_u`` is the
 * counter-clockwise angle in 1/65536 of a turn. */
int gfx_blend_plan(gfx_blend_plan_t *plan, int w, int h, int scale_x_q, int scale_y_q, int angle_u);

/* Blend a packed colour buffer of w*h pixels in the framebuffer's format
 * through an optional w*h byte alpha buffer (NULL is opaque), scaled and
 * rotated about its centre. The result's bounding box has its top-left at
 * (x, y). ``opacity`` is 0..255. ``area`` gets the clipped box written. */
int gfx_fb_blit_blend(const gfx_fb_t *fb, const uint8_t *buf, size_t buf_len, const uint8_t *alpha, size_t alpha_len,
    int x, int y, int w, int h, int scale_x_q, int scale_y_q, int angle_u, int opacity, gfx_area_t *area);

/* A batch may reuse a small sprite many times. Keep its nonempty row
 * extents on the stack only while replaying the commands. */
typedef struct {
    const uint8_t *mask;
    uint8_t width, height, left[64], right[64];
} gfx_mask_bounds_t;

typedef struct {
    gfx_mask_bounds_t entries[4];
    unsigned used;
} gfx_batch_t;

int gfx_fb_blit_command(gfx_batch_t *batch, const gfx_fb_t *fb, const uint8_t *buf, size_t buf_len,
    const uint8_t *alpha, size_t alpha_len, int x, int y, int w, int h, int opacity);

/* Sample the w x h source into the rw x rh part of the plan's box that starts
 * at (rx, ry): ``out_buf`` gets rw*rh*bpp colour bytes and ``out_alpha`` rw*rh
 * alpha bytes, 0 where the source doesn't reach. */
void gfx_blend_resample(const gfx_blend_plan_t *plan, const uint8_t *buf, int bpp, const uint8_t *alpha,
    int rx, int ry, int rw, int rh, uint8_t *out_buf, uint8_t *out_alpha);

/* Nearest-pixel resize of a packed w x h buffer of ``bpp`` bytes a pixel to
 * new_w x new_h: pixel (x, y) is source pixel (x * w / new_w, y * h / new_h),
 * rounded down. gfx_scale_check returns NULL and the output's size in bytes,
 * or what is wrong with the arguments; call it before gfx_scale_nearest. */
const char *gfx_scale_check(size_t buf_len, int w, int h, int new_w, int new_h, int bpp, size_t *out_len);
void gfx_scale_nearest(const uint8_t *buf, int w, int h, uint8_t *out, int new_w, int new_h, int bpp);

/* Fast path when ``canvas`` was built by ``gfx_fb_canvas_init``. Returns 1 on success. */
int gfx_canvas_try_fb_blit_rect(const gfx_canvas_t *canvas, const void *buf, int x, int y, int w, int h, int bpp);
int gfx_canvas_try_fb_blit_fb(const gfx_canvas_t *canvas, const gfx_fb_t *source, int x, int y, int sx, int sy, int w, int h);

#endif
