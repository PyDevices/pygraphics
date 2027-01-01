/*
 * Framebuffer pixel format operations.
 * SPDX-License-Identifier: MIT
 */

#include <limits.h>
#include <string.h>

#include "gfx_framebuffer.h"
#include "gfx_trig.h"

typedef void (*setpixel_t)(const gfx_fb_t *, unsigned int, unsigned int, uint32_t);
typedef uint32_t (*getpixel_t)(const gfx_fb_t *, unsigned int, unsigned int);
typedef void (*fill_rect_t)(const gfx_fb_t *, unsigned int, unsigned int, unsigned int, unsigned int, uint32_t);

typedef struct {
    setpixel_t setpixel;
    getpixel_t getpixel;
    fill_rect_t fill_rect;
} gfx_fb_ops_t;

static void mono_horiz_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col) {
    size_t index = (x + y * fb->stride) >> 3;
    unsigned int offset = fb->format == GFX_MHMSB ? x & 0x07 : 7 - (x & 0x07);
    ((uint8_t *)fb->buf)[index] = (((uint8_t *)fb->buf)[index] & ~(0x01 << offset)) | ((col != 0) << offset);
}

static uint32_t mono_horiz_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y) {
    size_t index = (x + y * fb->stride) >> 3;
    unsigned int offset = fb->format == GFX_MHMSB ? x & 0x07 : 7 - (x & 0x07);
    return (((uint8_t *)fb->buf)[index] >> (offset)) & 0x01;
}

static void mono_horiz_fill_rect(const gfx_fb_t *fb, unsigned int x, unsigned int y, unsigned int w, unsigned int h, uint32_t col) {
    unsigned int reverse = fb->format == GFX_MHMSB;
    unsigned int advance = fb->stride >> 3;
    while (w--) {
        uint8_t *b = &((uint8_t *)fb->buf)[(x >> 3) + y * advance];
        unsigned int offset = reverse ? x & 7 : 7 - (x & 7);
        for (unsigned int hh = h; hh; --hh) {
            *b = (*b & ~(0x01 << offset)) | ((col != 0) << offset);
            b += advance;
        }
        ++x;
    }
}

static void mvlsb_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col) {
    size_t index = (y >> 3) * fb->stride + x;
    uint8_t offset = y & 0x07;
    ((uint8_t *)fb->buf)[index] = (((uint8_t *)fb->buf)[index] & ~(0x01 << offset)) | ((col != 0) << offset);
}

static uint32_t mvlsb_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y) {
    return (((uint8_t *)fb->buf)[(y >> 3) * fb->stride + x] >> (y & 0x07)) & 0x01;
}

static void mvlsb_fill_rect(const gfx_fb_t *fb, unsigned int x, unsigned int y, unsigned int w, unsigned int h, uint32_t col) {
    while (h--) {
        uint8_t *b = &((uint8_t *)fb->buf)[(y >> 3) * fb->stride + x];
        uint8_t offset = y & 0x07;
        for (unsigned int ww = w; ww; --ww) {
            *b = (*b & ~(0x01 << offset)) | ((col != 0) << offset);
            ++b;
        }
        ++y;
    }
}

static void rgb565_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col) {
    ((uint16_t *)fb->buf)[x + y * fb->stride] = (uint16_t)col;
}

static uint32_t rgb565_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y) {
    return ((uint16_t *)fb->buf)[x + y * fb->stride];
}

static void rgb565_fill_rect(const gfx_fb_t *fb, unsigned int x, unsigned int y, unsigned int w, unsigned int h, uint32_t col) {
    uint16_t *b = &((uint16_t *)fb->buf)[x + y * fb->stride];
    while (h--) {
        for (unsigned int ww = w; ww; --ww) {
            *b++ = (uint16_t)col;
        }
        b += fb->stride - w;
    }
}

static void rgb888_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col) {
    size_t index = ((size_t)y * fb->stride + x) * 3;
    uint8_t *p = (uint8_t *)fb->buf + index;
    p[0] = (uint8_t)((col >> 16) & 0xff);
    p[1] = (uint8_t)((col >> 8) & 0xff);
    p[2] = (uint8_t)(col & 0xff);
}

static uint32_t rgb888_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y) {
    size_t index = ((size_t)y * fb->stride + x) * 3;
    const uint8_t *p = (const uint8_t *)fb->buf + index;
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static void rgb888_fill_rect(const gfx_fb_t *fb, unsigned int x, unsigned int y, unsigned int w, unsigned int h, uint32_t col) {
    uint8_t rgb[3] = {
        (uint8_t)((col >> 16) & 0xff),
        (uint8_t)((col >> 8) & 0xff),
        (uint8_t)(col & 0xff),
    };
    for (unsigned int yy = y; yy < y + h; yy++) {
        uint8_t *row = (uint8_t *)fb->buf + ((size_t)yy * fb->stride + x) * 3;
        for (unsigned int xx = 0; xx < w; xx++) {
            row[xx * 3] = rgb[0];
            row[xx * 3 + 1] = rgb[1];
            row[xx * 3 + 2] = rgb[2];
        }
    }
}

static void gs2_hmsb_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col) {
    uint8_t *pixel = &((uint8_t *)fb->buf)[(x + y * fb->stride) >> 2];
    uint8_t shift = (x & 0x3) << 1;
    uint8_t mask = 0x3 << shift;
    uint8_t color = (col & 0x3) << shift;
    *pixel = color | (*pixel & (~mask));
}

static uint32_t gs2_hmsb_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y) {
    uint8_t pixel = ((uint8_t *)fb->buf)[(x + y * fb->stride) >> 2];
    uint8_t shift = (x & 0x3) << 1;
    return (pixel >> shift) & 0x3;
}

static void gs2_hmsb_fill_rect(const gfx_fb_t *fb, unsigned int x, unsigned int y, unsigned int w, unsigned int h, uint32_t col) {
    for (unsigned int xx = x; xx < x + w; xx++) {
        for (unsigned int yy = y; yy < y + h; yy++) {
            gs2_hmsb_setpixel(fb, xx, yy, col);
        }
    }
}

static void gs4_hmsb_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col) {
    uint8_t *pixel = &((uint8_t *)fb->buf)[(x + y * fb->stride) >> 1];
    if (x % 2) {
        *pixel = ((uint8_t)col & 0x0f) | (*pixel & 0xf0);
    } else {
        *pixel = ((uint8_t)col << 4) | (*pixel & 0x0f);
    }
}

static uint32_t gs4_hmsb_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y) {
    if (x % 2) {
        return ((uint8_t *)fb->buf)[(x + y * fb->stride) >> 1] & 0x0f;
    }
    return ((uint8_t *)fb->buf)[(x + y * fb->stride) >> 1] >> 4;
}

static void gs4_hmsb_fill_rect(const gfx_fb_t *fb, unsigned int x, unsigned int y, unsigned int w, unsigned int h, uint32_t col) {
    col &= 0x0f;
    uint8_t *pixel_pair = &((uint8_t *)fb->buf)[(x + y * fb->stride) >> 1];
    uint8_t col_shifted_left = (uint8_t)(col << 4);
    uint8_t col_pixel_pair = col_shifted_left | (uint8_t)col;
    unsigned int pixel_count_till_next_line = (fb->stride - w) >> 1;
    bool odd_x = (x % 2 == 1);

    while (h--) {
        unsigned int ww = w;
        if (odd_x && ww > 0) {
            *pixel_pair = (*pixel_pair & 0xf0) | (uint8_t)col;
            pixel_pair++;
            ww--;
        }
        memset(pixel_pair, col_pixel_pair, ww >> 1);
        pixel_pair += ww >> 1;
        if (ww % 2) {
            *pixel_pair = col_shifted_left | (*pixel_pair & 0x0f);
            if (!odd_x) {
                pixel_pair++;
            }
        }
        pixel_pair += pixel_count_till_next_line;
    }
}

static void gs8_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col) {
    ((uint8_t *)fb->buf)[(x + y * fb->stride)] = (uint8_t)(col & 0xff);
}

static uint32_t gs8_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y) {
    return ((uint8_t *)fb->buf)[(x + y * fb->stride)];
}

static void gs8_fill_rect(const gfx_fb_t *fb, unsigned int x, unsigned int y, unsigned int w, unsigned int h, uint32_t col) {
    uint8_t *pixel = &((uint8_t *)fb->buf)[(x + y * fb->stride)];
    while (h--) {
        memset(pixel, (int)col, w);
        pixel += fb->stride;
    }
}

static gfx_fb_ops_t formats[] = {
    [GFX_MVLSB] = {mvlsb_setpixel, mvlsb_getpixel, mvlsb_fill_rect},
    [GFX_RGB565] = {rgb565_setpixel, rgb565_getpixel, rgb565_fill_rect},
    [GFX_GS2_HMSB] = {gs2_hmsb_setpixel, gs2_hmsb_getpixel, gs2_hmsb_fill_rect},
    [GFX_GS4_HMSB] = {gs4_hmsb_setpixel, gs4_hmsb_getpixel, gs4_hmsb_fill_rect},
    [GFX_GS8] = {gs8_setpixel, gs8_getpixel, gs8_fill_rect},
    [GFX_MHLSB] = {mono_horiz_setpixel, mono_horiz_getpixel, mono_horiz_fill_rect},
    [GFX_MHMSB] = {mono_horiz_setpixel, mono_horiz_getpixel, mono_horiz_fill_rect},
    [GFX_RGB888] = {rgb888_setpixel, rgb888_getpixel, rgb888_fill_rect},
};

int gfx_fb_color_depth(int format) {
    switch (format) {
        case GFX_MVLSB:
        case GFX_MHLSB:
        case GFX_MHMSB:
            return 1;
        case GFX_GS2_HMSB:
            return 2;
        case GFX_GS4_HMSB:
            return 4;
        case GFX_GS8:
            return 8;
        case GFX_RGB565:
            return 16;
        case GFX_RGB888:
            return 24;
        default:
            return 0;
    }
}

int gfx_fb_validate_buffer(size_t buf_len, int width, int height, int format, int *stride_io) {
    if (stride_io == NULL) {
        return -1;
    }
    int stride = *stride_io;
    if (width < 1 || height < 1 || width > 0xffff || height > 0xffff || stride > 0xffff || stride < width) {
        return -1;
    }

    size_t bpp = 1;
    size_t height_required = (size_t)height;
    size_t width_required = (size_t)width;
    size_t strides_required = (size_t)height - 1;

    switch (format) {
        case GFX_MVLSB:
            height_required = ((size_t)height + 7) & ~7u;
            strides_required = height_required - 8;
            break;
        case GFX_MHLSB:
        case GFX_MHMSB:
            /* Match MicroPython: store stride rounded up so each row starts on a
             * byte boundary (PBM / pdwidgets icons with width not multiple of 8). */
            stride = (stride + 7) & ~7;
            width_required = ((size_t)width + 7) & ~7u;
            break;
        case GFX_GS2_HMSB:
            stride = (stride + 3) & ~3;
            width_required = ((size_t)width + 3) & ~3u;
            bpp = 2;
            break;
        case GFX_GS4_HMSB:
            stride = (stride + 1) & ~1;
            width_required = ((size_t)width + 1) & ~1u;
            bpp = 4;
            break;
        case GFX_GS8:
            bpp = 8;
            break;
        case GFX_RGB565:
            bpp = 16;
            break;
        case GFX_RGB888:
            bpp = 24;
            break;
        default:
            return -1;
    }

    if ((strides_required * (size_t)stride + (height_required - strides_required) * width_required) * bpp / 8 > buf_len) {
        return -1;
    }
    *stride_io = stride;
    return 0;
}

void gfx_fb_setpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y, uint32_t col) {
    formats[fb->format].setpixel(fb, x, y, col);
}

uint32_t gfx_fb_getpixel(const gfx_fb_t *fb, unsigned int x, unsigned int y) {
    return formats[fb->format].getpixel(fb, x, y);
}

void gfx_fb_setpixel_checked(const gfx_fb_t *fb, int x, int y, int col, int mask) {
    if (mask && 0 <= x && x < fb->width && 0 <= y && y < fb->height) {
        gfx_fb_setpixel(fb, (unsigned int)x, (unsigned int)y, (uint32_t)col);
    }
}

void gfx_fb_fill_rect_raw(const gfx_fb_t *fb, int x, int y, int w, int h, uint32_t col) {
    if (h < 1 || w < 1 || x + w <= 0 || y + h <= 0 || y >= fb->height || x >= fb->width) {
        return;
    }
    int xend = MIN(fb->width, x + w);
    int yend = MIN(fb->height, y + h);
    x = MAX(x, 0);
    y = MAX(y, 0);
    formats[fb->format].fill_rect(fb, (unsigned int)x, (unsigned int)y, (unsigned int)(xend - x), (unsigned int)(yend - y), col);
}

gfx_area_t gfx_fb_fill_rect(const gfx_fb_t *fb, int x, int y, int w, int h, uint32_t col) {
    gfx_fb_fill_rect_raw(fb, x, y, w, h, col);
    return gfx_area_from_rect(x, y, w, h);
}

gfx_area_t gfx_fb_fill(const gfx_fb_t *fb, uint32_t col) {
    formats[fb->format].fill_rect(fb, 0, 0, fb->width, fb->height, col);
    return gfx_area_from_rect(0, 0, fb->width, fb->height);
}

static int fb_canvas_pixel(void *ctx, int x, int y, int c, int set) {
    const gfx_fb_t *fb = (const gfx_fb_t *)ctx;
    if (set) {
        if (0 <= x && x < fb->width && 0 <= y && y < fb->height) {
            gfx_fb_setpixel(fb, (unsigned int)x, (unsigned int)y, (uint32_t)c);
        }
        return 0;
    }
    if (0 <= x && x < fb->width && 0 <= y && y < fb->height) {
        return (int)gfx_fb_getpixel(fb, (unsigned int)x, (unsigned int)y);
    }
    return 0;
}

static void fb_canvas_hline(void *ctx, int x, int y, int w, int c) {
    gfx_fb_fill_rect_raw((const gfx_fb_t *)ctx, x, y, w, 1, (uint32_t)c);
}

static void fb_canvas_vline(void *ctx, int x, int y, int h, int c) {
    gfx_fb_fill_rect_raw((const gfx_fb_t *)ctx, x, y, 1, h, (uint32_t)c);
}

static void fb_canvas_fill_rect(void *ctx, int x, int y, int w, int h, int c) {
    gfx_fb_fill_rect_raw((const gfx_fb_t *)ctx, x, y, w, h, (uint32_t)c);
}

void gfx_fb_canvas_init(gfx_canvas_t *canvas, const gfx_fb_t *fb) {
    canvas->ctx = (void *)fb;
    canvas->width = fb->width;
    canvas->height = fb->height;
    canvas->format = fb->format;
    canvas->pixel = fb_canvas_pixel;
    canvas->hline = fb_canvas_hline;
    canvas->vline = fb_canvas_vline;
    canvas->fill_rect = fb_canvas_fill_rect;
    canvas->blit_rect = NULL;
}

int gfx_canvas_try_fb_blit_rect(const gfx_canvas_t *canvas, const void *buf, int x, int y, int w, int h, int bpp) {
    if (canvas == NULL || canvas->fill_rect != fb_canvas_fill_rect || buf == NULL || w < 1 || h < 1) {
        return 0;
    }
    const gfx_fb_t *fb = (const gfx_fb_t *)canvas->ctx;
    if (x < 0 || y < 0 || x + w > fb->width || y + h > fb->height) {
        return 0;
    }
    int need = gfx_format_bytes_per_pixel(fb->format);
    if (need <= 0 || bpp != need) {
        return 0;
    }
    const uint8_t *src = (const uint8_t *)buf;
    if (fb->format == GFX_RGB565) {
        for (int row = 0; row < h; row++) {
            uint8_t *dst = (uint8_t *)&((uint16_t *)fb->buf)[x + (y + row) * fb->stride];
            memcpy(dst, src + row * w * 2, (size_t)w * 2);
        }
        return 1;
    }
    if (fb->format == GFX_GS8) {
        for (int row = 0; row < h; row++) {
            uint8_t *dst = &((uint8_t *)fb->buf)[x + (y + row) * fb->stride];
            memcpy(dst, src + row * w, (size_t)w);
        }
        return 1;
    }
    if (fb->format == GFX_RGB888) {
        for (int row = 0; row < h; row++) {
            uint8_t *dst = (uint8_t *)fb->buf + ((size_t)(y + row) * fb->stride + (size_t)x) * 3;
            memcpy(dst, src + (size_t)row * (size_t)w * 3, (size_t)w * 3);
        }
        return 1;
    }
    return 0;
}

/* Copy a clipped w x h rectangle between two framebuffers of the same byte-per-pixel
 * format with one memcpy per row, or one memcpy for the lot when both strides equal
 * the copy width. Returns 0 when the canvas is not a framebuffer or the formats differ. */
int gfx_canvas_try_fb_blit_fb(const gfx_canvas_t *canvas, const gfx_fb_t *source, int x, int y, int sx, int sy, int w, int h) {
    if (canvas == NULL || source == NULL || canvas->fill_rect != fb_canvas_fill_rect || w < 1 || h < 1) {
        return 0;
    }
    const gfx_fb_t *dst = (const gfx_fb_t *)canvas->ctx;
    int bpp = gfx_format_bytes_per_pixel(dst->format);
    if (bpp <= 0 || dst->format != source->format || dst->buf == source->buf) {
        return 0;
    }
    size_t row_bytes = (size_t)w * (size_t)bpp;
    uint8_t *d = (uint8_t *)dst->buf + ((size_t)y * dst->stride + (size_t)x) * (size_t)bpp;
    const uint8_t *s = (const uint8_t *)source->buf + ((size_t)sy * source->stride + (size_t)sx) * (size_t)bpp;
    if (dst->stride == w && source->stride == w) {
        memcpy(d, s, row_bytes * (size_t)h);
        return 1;
    }
    size_t dstep = (size_t)dst->stride * (size_t)bpp;
    size_t sstep = (size_t)source->stride * (size_t)bpp;
    for (int row = 0; row < h; row++) {
        memcpy(d, s, row_bytes);
        d += dstep;
        s += sstep;
    }
    return 1;
}

/* One exact formula for every channel and every implementation. */
#define ALPHA_MIX(c, d, a) ((((c) * (a)) + ((d) * (255 - (a))) + 127) / 255)

int gfx_fb_blit_alpha(const gfx_fb_t *fb, const uint8_t *alpha, size_t alpha_len, int x, int y, int w, int h, int color) {
    int format = fb->format;
    if (format != GFX_RGB565 && format != GFX_RGB888 && format != GFX_GS8) {
        return GFX_ALPHA_BAD_FORMAT;
    }
    if (w < 0 || h < 0) {
        return GFX_ALPHA_BAD_SIZE;
    }
    if (w > 0 && alpha_len / (size_t)w < (size_t)h) {
        return GFX_ALPHA_SHORT_BUFFER;
    }
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w < fb->width) ? x + w : fb->width;
    int y1 = (y + h < fb->height) ? y + h : fb->height;
    if (x0 >= x1 || y0 >= y1) {
        return GFX_ALPHA_OK;
    }
    int cr = 0, cg = 0, cb = 0;
    if (format == GFX_RGB565) {
        cr = (color >> 11) & 0x1F;
        cg = (color >> 5) & 0x3F;
        cb = color & 0x1F;
    } else if (format == GFX_RGB888) {
        cr = (color >> 16) & 0xFF;
        cg = (color >> 8) & 0xFF;
        cb = color & 0xFF;
    } else {
        cg = color & 0xFF;
    }
    for (int j = y0; j < y1; j++) {
        const uint8_t *row = alpha + (size_t)(j - y) * (size_t)w;
        for (int i = x0; i < x1; i++) {
            int a = row[i - x];
            if (a == 0) {
                continue;
            }
            if (a == 255) {
                gfx_fb_setpixel(fb, (unsigned)i, (unsigned)j, color);
                continue;
            }
            uint32_t d = gfx_fb_getpixel(fb, (unsigned)i, (unsigned)j);
            uint32_t out;
            if (format == GFX_RGB565) {
                int r = ALPHA_MIX(cr, (int)((d >> 11) & 0x1F), a);
                int g = ALPHA_MIX(cg, (int)((d >> 5) & 0x3F), a);
                int b = ALPHA_MIX(cb, (int)(d & 0x1F), a);
                out = (uint32_t)((r << 11) | (g << 5) | b);
            } else if (format == GFX_RGB888) {
                int r = ALPHA_MIX(cr, (int)((d >> 16) & 0xFF), a);
                int g = ALPHA_MIX(cg, (int)((d >> 8) & 0xFF), a);
                int b = ALPHA_MIX(cb, (int)(d & 0xFF), a);
                out = (uint32_t)((r << 16) | (g << 8) | b);
            } else {
                out = (uint32_t)ALPHA_MIX(cg, (int)(d & 0xFF), a);
            }
            gfx_fb_setpixel(fb, (unsigned)i, (unsigned)j, out);
        }
    }
    return GFX_ALPHA_OK;
}

/* 16.16 sine and cosine of an angle in 1/65536 of a turn: the 256-step table
 * with a straight line between neighbours, and exact values at the quarter
 * turns. lib/pygraphics/_blend.py does the same sums. */
static void blend_sin_cos(int u, int *s, int *c) {
    u &= 0xFFFF;
    if ((u & 0x3FFF) == 0) {
        static const int sq[4] = {0, 65536, 0, -65536};
        int q = u >> 14;
        *s = sq[q];
        *c = sq[(q + 1) & 3];
        return;
    }
    int i = u >> 8;
    int f = u & 255;
    int s0 = gfx_sin_q15[i], s1 = gfx_sin_q15[(i + 1) & 255];
    int c0 = gfx_sin_q15[(i + 64) & 255], c1 = gfx_sin_q15[(i + 65) & 255];
    *s = (s0 + (((s1 - s0) * f) >> 8)) * 2;
    *c = (c0 + (((c1 - c0) * f) >> 8)) * 2;
}

/* (v * 65536) / d rounded toward zero, which is what Python's version spells
   out. Long division in 32-bit steps: the native .mpy has no 64-bit divide. */
static int64_t blend_div(int v, int d) {
    int neg = (v < 0) != (d < 0);
    uint32_t n = (uint32_t)(v < 0 ? -(int64_t)v : v);
    uint32_t m = (uint32_t)(d < 0 ? -(int64_t)d : d);
    uint64_t q = n / m;
    uint32_t r = n % m;
    for (int i = 0; i < 16; i++) {
        r <<= 1;
        q <<= 1;
        if (r >= m) {
            r -= m;
            q |= 1;
        }
    }
    return neg ? -(int64_t)q : (int64_t)q;
}

int gfx_blend_plan(gfx_blend_plan_t *p, int w, int h, int scale_x_q, int scale_y_q, int angle_u) {
    memset(p, 0, sizeof(*p));
    p->w = w;
    p->h = h;
    if (w < 0 || h < 0) {
        return GFX_BLEND_BAD_SIZE;
    }
    if (w > 32767 || h > 32767) {
        return GFX_BLEND_TOO_LARGE;
    }
    int64_t sxa = scale_x_q < 0 ? -(int64_t)scale_x_q : scale_x_q;
    int64_t sya = scale_y_q < 0 ? -(int64_t)scale_y_q : scale_y_q;
    if (sxa > (1 << 26) || sya > (1 << 26)) {
        return GFX_BLEND_TOO_LARGE;
    }
    if (w == 0 || h == 0 || sxa == 0 || sya == 0) {
        return GFX_BLEND_OK;
    }
    int s, c;
    blend_sin_cos(angle_u, &s, &c);
    int64_t cabs = c < 0 ? -c : c;
    int64_t sabs = s < 0 ? -s : s;
    int64_t wq = (int64_t)w * sxa;
    int64_t hq = (int64_t)h * sya;
    int64_t bwq = (wq * cabs + hq * sabs) >> 16;
    int64_t bhq = (wq * sabs + hq * cabs) >> 16;
    p->bw = (int)((bwq + 65535) >> 16);
    p->bh = (int)((bhq + 65535) >> 16);
    p->fast = scale_x_q == 65536 && scale_y_q == 65536 && (angle_u & 0xFFFF) == 0;
    p->a = blend_div(c, scale_x_q);
    p->b = blend_div(-s, scale_x_q);
    p->c = blend_div(s, scale_y_q);
    p->d = blend_div(c, scale_y_q);
    return GFX_BLEND_OK;
}

static inline uint32_t blend_read(const uint8_t *p, int format) {
    if (format == GFX_RGB565) {
        return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
    }
    if (format == GFX_RGB888) {
        return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    }
    return p[0];
}

static inline uint32_t blend_mix(int format, uint32_t s, uint32_t d, int a) {
    if (format == GFX_RGB565) {
        int r = ALPHA_MIX((int)((s >> 11) & 0x1F), (int)((d >> 11) & 0x1F), a);
        int g = ALPHA_MIX((int)((s >> 5) & 0x3F), (int)((d >> 5) & 0x3F), a);
        int b = ALPHA_MIX((int)(s & 0x1F), (int)(d & 0x1F), a);
        return (uint32_t)((r << 11) | (g << 5) | b);
    }
    if (format == GFX_RGB888) {
        int r = ALPHA_MIX((int)((s >> 16) & 0xFF), (int)((d >> 16) & 0xFF), a);
        int g = ALPHA_MIX((int)((s >> 8) & 0xFF), (int)((d >> 8) & 0xFF), a);
        int b = ALPHA_MIX((int)(s & 0xFF), (int)(d & 0xFF), a);
        return (uint32_t)((r << 16) | (g << 8) | b);
    }
    return (uint32_t)ALPHA_MIX((int)(s & 0xFF), (int)(d & 0xFF), a);
}

static inline int blend_alpha(int a, int opacity) {
    return opacity == 255 ? a : (a * opacity + 127) / 255;
}

/* Red and blue fit in separate 16-bit lanes even after weighting. For
 * each channel, t = sum + 128 gives (t + (t >> 8)) >> 8 == (sum + 127) / 255.
 * Keep green in place and mask off the neighbouring lane before adding. */
static inline int gfx_little_endian(void) {
    const uint16_t one = 1;
    return *(const uint8_t *)&one;
}

static inline uint16_t blend565(uint32_t s, uint32_t d, uint32_t a) {
    uint32_t inv = 255 - a;
    uint32_t sr = ((s & 0xf800) << 5) | (s & 31);
    uint32_t dr = ((d & 0xf800) << 5) | (d & 31);
    uint32_t rb = sr * a + dr * inv + 0x00800080;
    uint32_t g = (s & 0x07e0) * a + (d & 0x07e0) * inv + (128 << 5);
    rb += (rb >> 8) & 0x001f001f;
    g += g >> 8;
    return (uint16_t)(((rb >> 13) & 0xf800) | ((g >> 8) & 0x07e0) | ((rb >> 8) & 31));
}

/* Flat colours often span several pixels. Reuse a mix only while both
 * colours and the alpha match, even where another sprite crosses the row. */
static void blend565_mask(uint16_t *dst, const uint16_t *src, const uint8_t *mask, int n) {
    int i = 0;
    while (i < n) {
        unsigned a = mask[i];
        if (a == 0) {
            do {
                ++i;
            } while (i < n && mask[i] == 0);
        } else if (a == 255) {
            do {
                dst[i] = src[i];
                ++i;
            } while (i < n && mask[i] == 255);
        } else {
            uint16_t s = src[i], d = dst[i];
            uint16_t out = blend565(s, d, a);
            do {
                dst[i++] = out;
            } while (i < n && mask[i] == a && src[i] == s && dst[i] == d);
        }
    }
}

static const gfx_mask_bounds_t *mask_bounds(gfx_batch_t *batch, const gfx_fb_t *fb,
    const uint8_t *mask, int w, int h) {
    if (!batch || !mask || w > 64 || h > 64) {
        return NULL;
    }
    /* An earlier draw can change a mask backed by the destination itself. */
    uintptr_t m = (uintptr_t)mask, d = (uintptr_t)fb->buf;
    if (m < d ? d - m < (size_t)w * h : m - d < (size_t)fb->stride * fb->height * 2) {
        return NULL;
    }
    for (unsigned i = 0; i < batch->used; ++i) {
        gfx_mask_bounds_t *b = &batch->entries[i];
        if (b->mask == mask && b->width == w && b->height == h) {
            return b;
        }
    }
    if (batch->used == sizeof(batch->entries) / sizeof(batch->entries[0])) {
        return NULL;
    }
    gfx_mask_bounds_t *b = &batch->entries[batch->used++];
    b->mask = mask;
    b->width = w;
    b->height = h;
    for (int j = 0; j < h; ++j, mask += w) {
        int l = 0, r = w;
        while (l < w && !mask[l]) {
            ++l;
        }
        while (r > l && !mask[r - 1]) {
            --r;
        }
        b->left[j] = l;
        b->right[j] = r;
    }
    return b;
}

static void blend565_rows(const gfx_fb_t *fb, const uint8_t *buf, const uint8_t *alpha,
    int x, int y, int w, int opacity, int x0, int y0, int x1, int y1, const gfx_mask_bounds_t *bounds) {
    for (int j = y0; j < y1; ++j) {
        int left = x0, right = x1;
        if (bounds) {
            int row = j - y;
            if (left < x + bounds->left[row]) {
                left = x + bounds->left[row];
            }
            if (right > x + bounds->right[row]) {
                right = x + bounds->right[row];
            }
            if (left >= right) {
                continue;
            }
        }
        size_t k = (size_t)(j - y) * w + (left - x);
        const uint8_t *src = buf + 2 * k;
        const uint8_t *mask = alpha ? alpha + k : NULL;
        uint16_t *dst = (uint16_t *)fb->buf + (size_t)j * fb->stride + left;
        int n = right - left;
        if (!mask && opacity == 255 && gfx_little_endian() &&
            ((uintptr_t)src - (uintptr_t)dst >= (size_t)n * 2) &&
            ((uintptr_t)dst - (uintptr_t)src >= (size_t)n * 2)) {
            memcpy(dst, src, (size_t)n * 2);
            continue;
        }
        if (mask && opacity == 255 && !((uintptr_t)src & 1) && gfx_little_endian()) {
            blend565_mask(dst, (const uint16_t *)(const void *)src, mask, n);
            continue;
        }
        for (int i = 0; i < n; ++i) {
            unsigned a = mask ? mask[i] : 255;
            if (!a) {
                continue;
            }
            a = blend_alpha(a, opacity);
            /* A source may start at an odd byte in a memoryview. */
            uint32_t s = blend_read(src + 2 * i, GFX_RGB565);
            dst[i] = a == 255 ? (uint16_t)s : blend565(s, dst[i], a);
        }
    }
}

/* With no rotation each row has the same source columns. Trim the
 * fractional border once using the general sampler's half-pixel centres.
 * Every surviving u fits in 32 bits (source width <= 32767). */
static void scale565(const gfx_fb_t *fb, const gfx_blend_plan_t *p, const uint8_t *buf,
    const uint8_t *alpha, int x, int y, int opacity, int x0, int y0, int x1, int y1) {
    int64_t start = p->a * (2 * (x0 - x) + 1 - p->bw) + ((int64_t)p->w << 16);
    int64_t step = 2 * p->a;
    uint64_t end = (uint64_t)p->w << 17;
    while (x0 < x1 && (uint64_t)start >= end) {
        ++x0;
        start += step;
    }
    while (x0 < x1 && (uint64_t)(start + (x1 - x0 - 1) * step) >= end) {
        --x1;
    }
    if (x0 == x1) {
        return;
    }
    int64_t v = p->d * (2 * (y0 - y) + 1 - p->bh) + ((int64_t)p->h << 16);
    for (int j = y0; j < y1; ++j, v += 2 * p->d) {
        if ((uint64_t)v >= ((uint64_t)p->h << 17)) {
            continue;
        }
        size_t k = (size_t)(v >> 17) * p->w;
        const uint8_t *row = buf + 2 * k;
        uint16_t *dst = (uint16_t *)fb->buf + (size_t)j * fb->stride;
        uint32_t u = (uint32_t)start;
        if (!alpha && opacity == 255 && !((uintptr_t)row & 1) && gfx_little_endian()) {
            const uint16_t *src = (const uint16_t *)(const void *)row;
            int i = x0;
            uint32_t du = (uint32_t)step;
            /* Each sample is a halfword. Keep their order even if buf
             * aliases the destination, but share the loop branch. */
            for (; i + 3 < x1; i += 4, u += 4 * du) {
                dst[i] = src[u >> 17];
                dst[i + 1] = src[(u + du) >> 17];
                dst[i + 2] = src[(u + 2 * du) >> 17];
                dst[i + 3] = src[(u + 3 * du) >> 17];
            }
            for (; i < x1; ++i, u += du) {
                dst[i] = src[u >> 17];
            }
        } else {
            for (int i = x0; i < x1; ++i, u += (uint32_t)step) {
                unsigned sx = u >> 17;
                unsigned a = alpha ? blend_alpha(alpha[k + sx], opacity) : opacity;
                if (a) {
                    uint16_t s = blend_read(row + 2 * sx, GFX_RGB565);
                    dst[i] = a == 255 ? s : blend565(s, dst[i], a);
                }
            }
        }
    }
}

static int blit_blend(gfx_batch_t *batch, const gfx_fb_t *fb, const uint8_t *buf, size_t buf_len, const uint8_t *alpha, size_t alpha_len,
    int x, int y, int w, int h, int scale_x_q, int scale_y_q, int angle_u, int opacity, gfx_area_t *area) {
    int format = fb->format;
    gfx_area_init(area, 0, 0, 0, 0);
    if (format != GFX_RGB565 && format != GFX_RGB888 && format != GFX_GS8) {
        return GFX_BLEND_BAD_FORMAT;
    }
    if (opacity < 0 || opacity > 255) {
        return GFX_BLEND_BAD_OPACITY;
    }
    gfx_blend_plan_t plan;
    int rc = gfx_blend_plan(&plan, w, h, scale_x_q, scale_y_q, angle_u);
    if (rc != GFX_BLEND_OK) {
        return rc;
    }
    size_t bpp = (size_t)gfx_format_bytes_per_pixel(format);
    if (buf_len < (size_t)w * (size_t)h * bpp) {
        return GFX_BLEND_SHORT_BUFFER;
    }
    if (alpha != NULL && alpha_len < (size_t)w * (size_t)h) {
        return GFX_BLEND_SHORT_ALPHA;
    }
    if (plan.bw == 0 || opacity == 0) {
        return GFX_BLEND_OK;
    }
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x < fb->width - plan.bw ? x + plan.bw : fb->width;
    int y1 = y < fb->height - plan.bh ? y + plan.bh : fb->height;
    if (x0 >= x1 || y0 >= y1) {
        return GFX_BLEND_OK;
    }
    gfx_area_init(area, x0, y0, x1 - x0, y1 - y0);
    if (plan.fast && format == GFX_RGB565) {
        blend565_rows(fb, buf, alpha, x, y, w, opacity, x0, y0, x1, y1,
            mask_bounds(batch, fb, alpha, w, h));
        return GFX_BLEND_OK;
    }
    if (format == GFX_RGB565 && !plan.b && !plan.c) {
        scale565(fb, &plan, buf, alpha, x, y, opacity, x0, y0, x1, y1);
        return GFX_BLEND_OK;
    }
    for (int j = y0; j < y1; j++) {
        int64_t u2 = 0, v2 = 0;
        if (!plan.fast) {
            int64_t dxh = 2 * (int64_t)(x0 - x) + 1 - plan.bw;
            int64_t dyh = 2 * (int64_t)(j - y) + 1 - plan.bh;
            u2 = plan.a * dxh + plan.b * dyh + ((int64_t)w << 16);
            v2 = plan.c * dxh + plan.d * dyh + ((int64_t)h << 16);
        }
        for (int i = x0; i < x1; i++) {
            int sx = i - x, sy = j - y;
            if (!plan.fast) {
                int64_t su = u2 >> 17, sv = v2 >> 17;
                u2 += 2 * plan.a;
                v2 += 2 * plan.c;
                if (su < 0 || su >= w || sv < 0 || sv >= h) {
                    continue;
                }
                sx = (int)su;
                sy = (int)sv;
            }
            size_t k = (size_t)sy * (size_t)w + (size_t)sx;
            int a = alpha ? blend_alpha(alpha[k], opacity) : blend_alpha(255, opacity);
            if (a == 0) {
                continue;
            }
            uint32_t s = blend_read(buf + k * bpp, format);
            uint32_t out = a == 255 ? s : blend_mix(format, s, gfx_fb_getpixel(fb, (unsigned)i, (unsigned)j), a);
            gfx_fb_setpixel(fb, (unsigned)i, (unsigned)j, out);
        }
    }
    return GFX_BLEND_OK;
}

int gfx_fb_blit_blend(const gfx_fb_t *fb, const uint8_t *buf, size_t buf_len, const uint8_t *alpha, size_t alpha_len,
    int x, int y, int w, int h, int scale_x_q, int scale_y_q, int angle_u, int opacity, gfx_area_t *area) {
    return blit_blend(NULL, fb, buf, buf_len, alpha, alpha_len,
        x, y, w, h, scale_x_q, scale_y_q, angle_u, opacity, area);
}

int gfx_fb_blit_command(gfx_batch_t *batch, const gfx_fb_t *fb, const uint8_t *buf, size_t buf_len,
    const uint8_t *alpha, size_t alpha_len, int x, int y, int w, int h, int opacity) {
    gfx_area_t area;
    return blit_blend(batch, fb, buf, buf_len, alpha, alpha_len,
        x, y, w, h, 65536, 65536, 0, opacity, &area);
}

void gfx_blend_resample(const gfx_blend_plan_t *plan, const uint8_t *buf, int bpp, const uint8_t *alpha,
    int rx, int ry, int rw, int rh, uint8_t *out_buf, uint8_t *out_alpha) {
    int w = plan->w, h = plan->h;
    for (int j = 0; j < rh; j++) {
        int64_t dxh = 2 * (int64_t)rx + 1 - plan->bw;
        int64_t dyh = 2 * (int64_t)(ry + j) + 1 - plan->bh;
        int64_t u2 = plan->a * dxh + plan->b * dyh + ((int64_t)w << 16);
        int64_t v2 = plan->c * dxh + plan->d * dyh + ((int64_t)h << 16);
        for (int i = 0; i < rw; i++) {
            size_t o = (size_t)j * (size_t)rw + (size_t)i;
            int64_t su = u2 >> 17, sv = v2 >> 17;
            u2 += 2 * plan->a;
            v2 += 2 * plan->c;
            if (su < 0 || su >= w || sv < 0 || sv >= h) {
                out_alpha[o] = 0;
                memset(out_buf + o * (size_t)bpp, 0, (size_t)bpp);
                continue;
            }
            size_t k = (size_t)sv * (size_t)w + (size_t)su;
            out_alpha[o] = alpha ? alpha[k] : 255;
            memcpy(out_buf + o * (size_t)bpp, buf + k * (size_t)bpp, (size_t)bpp);
        }
    }
}

const char *gfx_scale_check(size_t buf_len, int w, int h, int new_w, int new_h, int bpp, size_t *out_len) {
    if (bpp < 1 || bpp > 4) {
        return "bytes_per_pixel must be 1 to 4";
    }
    if (w < 0 || h < 0 || new_w < 0 || new_h < 0) {
        return "negative width or height";
    }
    if (w > 32767 || h > 32767 || new_w > 32767 || new_h > 32767
        || (uint32_t)new_w * (uint32_t)new_h > 0x7FFFFFFFu / (uint32_t)bpp) {
        return "size out of range";
    }
    if (buf_len < (size_t)w * (size_t)h * (size_t)bpp) {
        return "buffer shorter than w*h pixels";
    }
    *out_len = (size_t)new_w * (size_t)new_h * (size_t)bpp;
    if (*out_len != 0 && (w == 0 || h == 0)) {
        return "empty source";
    }
    return NULL;
}

void gfx_scale_nearest(const uint8_t *buf, int w, int h, uint8_t *out, int new_w, int new_h, int bpp) {
    if (new_w == 0 || new_h == 0) {
        return;
    }
    size_t row = (size_t)new_w * (size_t)bpp;
    /* x * w / new_w, stepped with a remainder: no division for each pixel. */
    int step = (w / new_w) * bpp, rem = w % new_w;
    int last = -1;
    for (int y = 0; y < new_h; y++, out += row) {
        int sy = (int)((uint32_t)y * (uint32_t)h / (uint32_t)new_h);
        if (sy == last) {
            memcpy(out, out - row, row);
            continue;
        }
        last = sy;
        const uint8_t *s = buf + (size_t)sy * (size_t)w * (size_t)bpp;
        uint8_t *d = out;
        for (int x = 0, err = 0; x < new_w; x++) {
            for (int k = 0; k < bpp; k++) {
                *d++ = s[k];
            }
            s += step;
            err += rem;
            if (err >= new_w) {
                err -= new_w;
                s += bpp;
            }
        }
    }
}

void gfx_fb_scroll(gfx_fb_t *fb, int xstep, int ystep) {
    unsigned int sx, y, xend, yend;
    int dx, dy;
    if (xstep < 0) {
        if (-xstep >= fb->width) {
            return;
        }
        sx = 0;
        xend = fb->width + xstep;
        dx = 1;
    } else {
        if (xstep >= fb->width) {
            return;
        }
        sx = fb->width - 1;
        xend = xstep - 1;
        dx = -1;
    }
    if (ystep < 0) {
        if (-ystep >= fb->height) {
            return;
        }
        y = 0;
        yend = fb->height + ystep;
        dy = 1;
    } else {
        if (ystep >= fb->height) {
            return;
        }
        y = fb->height - 1;
        yend = ystep - 1;
        dy = -1;
    }
    for (; (int)y != yend; y += dy) {
        for (unsigned int x = sx; (int)x != xend; x += dx) {
            uint32_t col = gfx_fb_getpixel(fb, x - xstep, y - ystep);
            gfx_fb_setpixel(fb, x, y, col);
        }
    }
}
