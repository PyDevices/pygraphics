/*
 * Shape drawing algorithms via gfx_canvas_t.
 * SPDX-License-Identifier: MIT
 */

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "gfx_shapes.h"
#include "gfx_trig.h"

/* A filled polygon keeps one scanline's crossings, at most one per vertex. Up
 * to POLY_STACK_NODES it uses the stack, so the common case allocates nothing;
 * a bigger polygon takes a buffer sized to it. Built as a user C module the
 * buffer comes from the GC heap, which raises MemoryError itself when it can't
 * be had (some CircuitPython ports have no C heap, so malloc() wouldn't link
 * there); elsewhere it is malloc() and a failure is reported to the caller. */
#define POLY_STACK_NODES 256
#if defined(PYGRAPHICS_USER_C_MODULE)
#include "py/misc.h"
#define POLY_NODES_ALLOC(n) ((int *)m_malloc((n) * sizeof(int)))
#define POLY_NODES_FREE(p, n) m_del(int, (p), (n))
#else
#define POLY_NODES_ALLOC(n) ((int *)malloc((n) * sizeof(int)))
#define POLY_NODES_FREE(p, n) free(p)
#endif

#define ELLIPSE_MASK_FILL (0x10)
#define ELLIPSE_MASK_ALL (0x0f)
#define ELLIPSE_MASK_Q1 (0x01)
#define ELLIPSE_MASK_Q2 (0x02)
#define ELLIPSE_MASK_Q3 (0x04)
#define ELLIPSE_MASK_Q4 (0x08)

static int clipped_pixel(void *ctx, int x, int y, int c, int set) {
    gfx_clipped_canvas_t *cc = (gfx_clipped_canvas_t *)ctx;
    if (!gfx_area_contains_point(&cc->clip, x, y)) {
        return set ? 0 : 0;
    }
    return cc->parent->pixel(cc->parent->ctx, x, y, c, set);
}

static void clipped_hline(void *ctx, int x, int y, int w, int c) {
    gfx_clipped_canvas_t *cc = (gfx_clipped_canvas_t *)ctx;
    gfx_area_t line = gfx_area_from_rect(x, y, w, 1);
    gfx_area_t clipped = gfx_area_clip(&line, &cc->clip);
    if (clipped.w > 0 && clipped.h > 0) {
        cc->parent->hline(cc->parent->ctx, clipped.x, clipped.y, clipped.w, c);
    }
}

static void clipped_vline(void *ctx, int x, int y, int h, int c) {
    gfx_clipped_canvas_t *cc = (gfx_clipped_canvas_t *)ctx;
    gfx_area_t line = gfx_area_from_rect(x, y, 1, h);
    gfx_area_t clipped = gfx_area_clip(&line, &cc->clip);
    if (clipped.w > 0 && clipped.h > 0) {
        cc->parent->vline(cc->parent->ctx, clipped.x, clipped.y, clipped.h, c);
    }
}

static void clipped_fill_rect(void *ctx, int x, int y, int w, int h, int c) {
    gfx_clipped_canvas_t *cc = (gfx_clipped_canvas_t *)ctx;
    gfx_area_t rect = gfx_area_from_rect(x, y, w, h);
    gfx_area_t clipped = gfx_area_clip(&rect, &cc->clip);
    if (clipped.w > 0 && clipped.h > 0) {
        cc->parent->fill_rect(cc->parent->ctx, clipped.x, clipped.y, clipped.w, clipped.h, c);
    }
}

static int clipped_blit_rect(void *ctx, const void *buf, int x, int y, int w, int h, int bpp) {
    gfx_clipped_canvas_t *cc = (gfx_clipped_canvas_t *)ctx;
    gfx_area_t rect = gfx_area_from_rect(x, y, w, h);
    gfx_area_t clipped = gfx_area_clip(&rect, &cc->clip);
    /* Only a rectangle wholly inside the clip goes through in one call. */
    if (clipped.x != x || clipped.y != y || clipped.w != w || clipped.h != h) {
        return 0;
    }
    return cc->parent->blit_rect(cc->parent->ctx, buf, x, y, w, h, bpp);
}

void gfx_clipped_canvas_init(gfx_clipped_canvas_t *cc, const gfx_canvas_t *parent, const gfx_area_t *clip) {
    cc->parent = parent;
    cc->clip = *clip;
    cc->base.ctx = cc;
    cc->base.width = parent->width;
    cc->base.height = parent->height;
    cc->base.format = parent->format;
    cc->base.pixel = clipped_pixel;
    cc->base.hline = clipped_hline;
    cc->base.vline = clipped_vline;
    cc->base.fill_rect = clipped_fill_rect;
    cc->base.blit_rect = parent->blit_rect ? clipped_blit_rect : NULL;
}

void gfx_shapes_scroll_region(const gfx_canvas_t *canvas, const gfx_area_t *clip, int xstep, int ystep) {
    gfx_area_t bounds = gfx_area_from_rect(0, 0, canvas->width, canvas->height);
    gfx_area_t region = gfx_area_clip(clip, &bounds);
    if (region.w <= 0 || region.h <= 0 || (xstep == 0 && ystep == 0)) {
        return;
    }
    if ((xstep < 0 ? -xstep : xstep) >= region.w || (ystep < 0 ? -ystep : ystep) >= region.h) {
        return;
    }
    /* Walk away from the direction of travel so a pixel is read before it is
     * overwritten. */
    int x0 = xstep < 0 ? region.x : region.x + region.w - 1;
    int x1 = xstep < 0 ? region.x + region.w + xstep : region.x + xstep - 1;
    int dx = xstep < 0 ? 1 : -1;
    int y0 = ystep < 0 ? region.y : region.y + region.h - 1;
    int y1 = ystep < 0 ? region.y + region.h + ystep : region.y + ystep - 1;
    int dy = ystep < 0 ? 1 : -1;
    for (int y = y0; y != y1; y += dy) {
        for (int x = x0; x != x1; x += dx) {
            int c = canvas->pixel(canvas->ctx, x - xstep, y - ystep, 0, 0);
            canvas->pixel(canvas->ctx, x, y, c, 1);
        }
    }
}

int gfx_shapes_command(const gfx_canvas_t *canvas, const gfx_fb_t *fb, int op, int x, int y,
    int w, int h, int color, int fill, const uint8_t *mask, size_t len) {
    switch (op) {
        case 1:
            gfx_shapes_line(canvas, x, y, w, h, color);
            break;
        case 2:
            gfx_shapes_rect(canvas, x, y, w, h, color, fill);
            break;
        case 3:
            gfx_shapes_circle(canvas, x, y, w, color, fill);
            break;
        case 4:
            /* An empty mask may be NULL (bytearray() on MicroPython). The length
             * is gfx_fb_blit_alpha's to check, as for blit_alpha. */
            if (w < 0 || h < 0 || (!mask && w > 0 && h > 0) || x > INT_MAX - w || y > INT_MAX - h) {
                return 0;
            }
            return gfx_fb_blit_alpha(fb, mask, len, x, y, w, h, color) == GFX_ALPHA_OK;
        default:
            return 0;
    }
    return 1;
}

gfx_area_t gfx_shapes_pixel(const gfx_canvas_t *canvas, int x, int y, int c) {
    canvas->pixel(canvas->ctx, x, y, c, 1);
    return gfx_area_from_rect(x, y, 1, 1);
}

gfx_area_t gfx_shapes_hline(const gfx_canvas_t *canvas, int x, int y, int w, int c) {
    canvas->hline(canvas->ctx, x, y, w, c);
    return gfx_area_from_rect(x, y, w, 1);
}

gfx_area_t gfx_shapes_vline(const gfx_canvas_t *canvas, int x, int y, int h, int c) {
    canvas->vline(canvas->ctx, x, y, h, c);
    return gfx_area_from_rect(x, y, 1, h);
}

gfx_area_t gfx_shapes_fill_rect(const gfx_canvas_t *canvas, int x, int y, int w, int h, int c) {
    canvas->fill_rect(canvas->ctx, x, y, w, h, c);
    return gfx_area_from_rect(x, y, w, h);
}

gfx_area_t gfx_shapes_rect(const gfx_canvas_t *canvas, int x, int y, int w, int h, int c, int fill) {
    if (fill) {
        canvas->fill_rect(canvas->ctx, x, y, w, h, c);
    } else {
        canvas->fill_rect(canvas->ctx, x, y, w, 1, c);
        canvas->fill_rect(canvas->ctx, x, y + h - 1, w, 1, c);
        canvas->fill_rect(canvas->ctx, x, y, 1, h, c);
        canvas->fill_rect(canvas->ctx, x + w - 1, y, 1, h, c);
    }
    return gfx_area_from_rect(x, y, w, h);
}

gfx_area_t gfx_shapes_fill(const gfx_canvas_t *canvas, int c) {
    canvas->fill_rect(canvas->ctx, 0, 0, canvas->width, canvas->height, c);
    return gfx_area_from_rect(0, 0, canvas->width, canvas->height);
}

/* 64-bit multiply and divide by shifts and adds. A native module links no
 * libgcc, so a 64-bit * or / would not link for some targets. */
static uint64_t mul_u32(uint32_t a, uint32_t b) {
    uint64_t wide = a;
    uint64_t out = 0;
    while (b) {
        out += wide & (0 - (uint64_t)(b & 1));
        wide <<= 1;
        b >>= 1;
    }
    return out;
}

static uint64_t divmod_u64(uint64_t n, uint64_t d, uint64_t *rest) {
    uint64_t q = 0;
    uint64_t r = 0;
    for (int i = 0; i < 64; i++) {
        r = (r << 1) | (n >> 63);
        n <<= 1;
        q <<= 1;
        if (r >= d) {
            r -= d;
            q |= 1;
        }
    }
    *rest = r;
    return q;
}

/* An edge of the area a far-off line returns, held to +-2^28, so w stays under 2^30. A canvas is far
 * smaller, so the area still covers every pixel drawn, and x + w can't overflow
 * in the area helpers or the small ints of a 31-bit port. */
#define AREA_EDGE_MAX (1 << 28)
static int area_edge(int v) {
    return v > AREA_EDGE_MAX ? AREA_EDGE_MAX : (v < -AREA_EDGE_MAX ? -AREA_EDGE_MAX : v);
}

/* The line for an endpoint far off the canvas. It runs in 64 bits and only over
 * the canvas, so an endpoint at INT_MAX or INT_MIN can't overflow and a line far
 * off the canvas costs no more than one across it. The pixels drawn are the ones
 * a walk from the first endpoint would reach: the walk skips ahead to the canvas
 * edge with the error term it would have had there. */
static gfx_area_t line_wide(const gfx_canvas_t *canvas, int ox0, int oy0, int ox1, int oy1, int col) {
    int64_t x0 = ox0;
    int64_t y0 = oy0;
    int64_t x1 = ox1;
    int64_t y1 = oy1;
    int x_min = MIN(ox0, ox1);
    int y_min = MIN(oy0, oy1);
    int x_max = MAX(ox0, ox1);
    int y_max = MAX(oy0, oy1);
    int ax = area_edge(x_min);
    int ay = area_edge(y_min);
    gfx_area_t area = gfx_area_from_rect(ax, ay, area_edge(x_max) - ax + 1, area_edge(y_max) - ay + 1);

    if (ox0 == ox1) {
        int top = MAX(y_min, 0);
        int bottom = MIN(y_max, canvas->height - 1);
        if (ox0 >= 0 && ox0 < canvas->width && top <= bottom) {
            canvas->vline(canvas->ctx, ox0, top, bottom - top + 1, col);
        }
        return area;
    }
    if (oy0 == oy1) {
        int left = MAX(x_min, 0);
        int right = MIN(x_max, canvas->width - 1);
        if (oy0 >= 0 && oy0 < canvas->height && left <= right) {
            canvas->hline(canvas->ctx, left, oy0, right - left + 1, col);
        }
        return area;
    }

    int64_t dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int64_t dy = y1 > y0 ? y1 - y0 : y0 - y1;
    bool steep = dy > dx;
    if (steep) {
        int64_t t = x0;
        x0 = y0;
        y0 = t;
        t = x1;
        x1 = y1;
        y1 = t;
        t = dx;
        dx = dy;
        dy = t;
    }
    if (x0 > x1) {
        int64_t t = x0;
        x0 = x1;
        x1 = t;
        t = y0;
        y0 = y1;
        y1 = t;
    }

    /* The walk's first step on the canvas, and its last. */
    int64_t limit = steep ? canvas->height : canvas->width;
    if (x1 < 0 || x0 >= limit) {
        return area;
    }
    int64_t skip = x0 < 0 ? -x0 : 0;
    if (x1 >= limit) {
        x1 = limit - 1;
    }

    /* After skip steps the error is dx / 2 - skip * dy, plus dx for each time
     * it went below zero. skip * dy stays under 2^64, so it is unsigned. */
    bool down = y0 < y1;
    int64_t err = dx >> 1;
    if (skip) {
        uint64_t spent = mul_u32((uint32_t)skip, (uint32_t)dy);
        uint64_t have = (uint64_t)err;
        if (spent <= have) {
            err = (int64_t)(have - spent);
        } else {
            uint64_t short_by = spent - have;
            uint64_t rest;
            uint64_t turns = divmod_u64(short_by, (uint64_t)dx, &rest);
            if (rest) {
                turns++;
                err = dx - (int64_t)rest;
            } else {
                err = 0;
            }
            y0 += down ? (int64_t)turns : -(int64_t)turns;
        }
        x0 += skip;
    }

    for (; x0 <= x1; x0++) {
        if (steep) {
            gfx_shapes_pixel(canvas, (int)y0, (int)x0, col);
        } else {
            gfx_shapes_pixel(canvas, (int)x0, (int)y0, col);
        }
        err -= dy;
        if (err < 0) {
            y0 += down ? 1 : -1;
            err += dx;
        }
    }
    return area;
}

/* Endpoints within this of the origin walk in plain int: 2 * dx and the error
 * term fit with room to spare. Anything farther goes through line_wide. */
#define LINE_NEAR 16384
#define LINE_IS_NEAR(v) ((v) >= -LINE_NEAR && (v) <= LINE_NEAR)

gfx_area_t gfx_shapes_line(const gfx_canvas_t *canvas, int ox0, int oy0, int ox1, int oy1, int col) {
    if (!LINE_IS_NEAR(ox0) || !LINE_IS_NEAR(oy0) || !LINE_IS_NEAR(ox1) || !LINE_IS_NEAR(oy1)) {
        return line_wide(canvas, ox0, oy0, ox1, oy1, col);
    }

    int x0 = ox0;
    int y0 = oy0;
    int x1 = ox1;
    int y1 = oy1;

    if (x0 == x1) {
        int y = y0 < y1 ? y0 : y1;
        return gfx_shapes_vline(canvas, x0, y, abs(y1 - y0) + 1, col);
    }
    if (y0 == y1) {
        int x = x0 < x1 ? x0 : x1;
        return gfx_shapes_hline(canvas, x, y0, abs(x1 - x0) + 1, col);
    }

    bool steep = abs(y1 - y0) > abs(x1 - x0);
    if (steep) {
        int t = x0;
        x0 = y0;
        y0 = t;
        t = x1;
        x1 = y1;
        y1 = t;
    }
    if (x0 > x1) {
        int t = x0;
        x0 = x1;
        x1 = t;
        t = y0;
        y0 = y1;
        y1 = t;
    }

    int dx = x1 - x0;
    int dy = abs(y1 - y0);
    int err = dx / 2;
    int ystep = y0 < y1 ? 1 : -1;
    while (x0 <= x1) {
        if (steep) {
            gfx_shapes_pixel(canvas, y0, x0, col);
        } else {
            gfx_shapes_pixel(canvas, x0, y0, col);
        }
        err -= dy;
        if (err < 0) {
            y0 += ystep;
            err += dx;
        }
        x0 += 1;
    }

    int x_min = MIN(ox0, ox1);
    int y_min = MIN(oy0, oy1);
    int x_max = MAX(ox0, ox1);
    int y_max = MAX(oy0, oy1);
    return gfx_area_from_rect(x_min, y_min, x_max - x_min + 1, y_max - y_min + 1);
}

static void draw_ellipse_points(const gfx_canvas_t *canvas, int cx, int cy, int x, int y, int col, int mask) {
    if (mask & ELLIPSE_MASK_FILL) {
        if (mask & ELLIPSE_MASK_Q1) {
            canvas->fill_rect(canvas->ctx, cx, cy - y, x + 1, 1, col);
        }
        if (mask & ELLIPSE_MASK_Q2) {
            canvas->fill_rect(canvas->ctx, cx - x, cy - y, x + 1, 1, col);
        }
        if (mask & ELLIPSE_MASK_Q3) {
            canvas->fill_rect(canvas->ctx, cx - x, cy + y, x + 1, 1, col);
        }
        if (mask & ELLIPSE_MASK_Q4) {
            canvas->fill_rect(canvas->ctx, cx, cy + y, x + 1, 1, col);
        }
    } else {
        if (mask & ELLIPSE_MASK_Q1) {
            canvas->pixel(canvas->ctx, cx + x, cy - y, col, 1);
        }
        if (mask & ELLIPSE_MASK_Q2) {
            canvas->pixel(canvas->ctx, cx - x, cy - y, col, 1);
        }
        if (mask & ELLIPSE_MASK_Q3) {
            canvas->pixel(canvas->ctx, cx - x, cy + y, col, 1);
        }
        if (mask & ELLIPSE_MASK_Q4) {
            canvas->pixel(canvas->ctx, cx + x, cy + y, col, 1);
        }
    }
}

gfx_area_t gfx_shapes_ellipse(const gfx_canvas_t *canvas, int cx, int cy, int xradius, int yradius, int col, int fill, int mask_part) {
    int mask = fill ? ELLIPSE_MASK_FILL : 0;
    mask |= mask_part & ELLIPSE_MASK_ALL;

    if (xradius == 0 && yradius == 0) {
        canvas->pixel(canvas->ctx, cx, cy, col, 1);
        return gfx_area_from_rect(cx, cy, 1, 1);
    }

    int two_asquare = 2 * xradius * xradius;
    int two_bsquare = 2 * yradius * yradius;
    int x = xradius;
    int y = 0;
    int xchange = yradius * yradius * (1 - 2 * xradius);
    int ychange = xradius * xradius;
    int ellipse_error = 0;
    int stoppingx = two_bsquare * xradius;
    int stoppingy = 0;
    while (stoppingx >= stoppingy) {
        draw_ellipse_points(canvas, cx, cy, x, y, col, mask);
        y += 1;
        stoppingy += two_asquare;
        ellipse_error += ychange;
        ychange += two_asquare;
        if ((2 * ellipse_error + xchange) > 0) {
            x -= 1;
            stoppingx -= two_bsquare;
            ellipse_error += xchange;
            xchange += two_bsquare;
        }
    }
    x = 0;
    y = yradius;
    xchange = yradius * yradius;
    ychange = xradius * xradius * (1 - 2 * yradius);
    ellipse_error = 0;
    stoppingx = 0;
    stoppingy = two_asquare * yradius;
    while (stoppingx <= stoppingy) {
        draw_ellipse_points(canvas, cx, cy, x, y, col, mask);
        x += 1;
        stoppingx += two_bsquare;
        ellipse_error += xchange;
        xchange += two_bsquare;
        if ((2 * ellipse_error + ychange) > 0) {
            y -= 1;
            stoppingy -= two_asquare;
            ellipse_error += ychange;
            ychange += two_asquare;
        }
    }
    /* Bounds are 2*r on each axis, matching the pure-Python reference in
     * lib/pygraphics/_shapes.py: Area(x0 - r1, y0 - r2, 2 * r1, 2 * r2).
     * The +1 here overstated the dirty rectangle by one pixel per axis. */
    return gfx_area_from_rect(cx - xradius, cy - yradius, 2 * xradius, 2 * yradius);
}

int gfx_shapes_poly_int_from_buffer(const void *buf, size_t len, size_t itemsize, const char *fmt, size_t index, int *out) {
    size_t offset = index * itemsize;
    if (!fmt || !fmt[0] || offset + itemsize > len) {
        return -1;
    }
    const char *ptr = (const char *)buf + offset;
    /* memcpy, not a cast: a memoryview slice can start at any byte, and a
     * Cortex-M0+ (RP2040) faults on an unaligned halfword or word load. */
    #define GFX_READ(type) do { type v_; memcpy(&v_, ptr, sizeof(v_)); *out = (int)v_; } while (0)
    switch (fmt[0]) {
        case 'b':
            *out = *(const signed char *)ptr;
            return 0;
        case 'B':
            *out = *(const unsigned char *)ptr;
            return 0;
        case 'h':
            GFX_READ(short);
            return 0;
        case 'H':
            GFX_READ(unsigned short);
            return 0;
        case 'i':
            GFX_READ(int);
            return 0;
        case 'I':
            GFX_READ(unsigned int);
            return 0;
        case 'l':
            GFX_READ(long);
            return 0;
        case 'L':
            GFX_READ(unsigned long);
            return 0;
        default:
            return -1;
    }
    #undef GFX_READ
}

gfx_area_t gfx_shapes_poly(const gfx_canvas_t *canvas, int x, int y, const void *coords, size_t coords_len, size_t itemsize, const char *fmt, int col, int fill, int *nomem) {
    int n_poly = (int)(coords_len / (itemsize * 2));
    if (nomem) {
        *nomem = 0;
    }
    if (n_poly == 0) {
        return gfx_area_from_rect(0, 0, 0, 0);
    }

    /* Bounding box over the vertices, matching the pure-Python reference:
     * Area(x + left, y + top, right - left, bottom - top). This was previously
     * never computed -- every poly() returned a zero-size area at (x, y),
     * making the result useless as a dirty rectangle. */
    int bb_left = 0, bb_right = 0, bb_top = 0, bb_bottom = 0;
    for (int i = 0; i < n_poly; i++) {
        int vx, vy;
        if (gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, (size_t)i * 2, &vx) < 0
            || gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, (size_t)i * 2 + 1, &vy) < 0) {
            return gfx_area_from_rect(0, 0, 0, 0);
        }
        if (i == 0) {
            bb_left = bb_right = vx;
            bb_top = bb_bottom = vy;
        } else {
            bb_left = MIN(bb_left, vx);
            bb_right = MAX(bb_right, vx);
            bb_top = MIN(bb_top, vy);
            bb_bottom = MAX(bb_bottom, vy);
        }
    }

    if (fill) {
        int y_min = INT_MAX;
        int y_max = INT_MIN;
        for (int i = 0; i < n_poly; i++) {
            int py;
            if (gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, (size_t)i * 2 + 1, &py) < 0) {
                return gfx_area_from_rect(0, 0, 0, 0);
            }
            y_min = MIN(y_min, py);
            y_max = MAX(y_max, py);
        }
        int stack_nodes[POLY_STACK_NODES];
        int *nodes = stack_nodes;
        if (n_poly > POLY_STACK_NODES) {
            nodes = POLY_NODES_ALLOC((size_t)n_poly);
            if (!nodes) {
                if (nomem) {
                    *nomem = 1;
                }
                return gfx_area_from_rect(0, 0, 0, 0);
            }
        }
        int failed = 0;
        for (int row = y_min; row <= y_max; row++) {
            int n_nodes = 0;
            int px1, py1;
            if (gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, 0, &px1) < 0
                || gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, 1, &py1) < 0) {
                failed = 1;
                goto fill_done;
            }
            int i = n_poly * 2 - 1;
            do {
                int py2, px2;
                if (gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, (size_t)i, &py2) < 0) {
                    failed = 1;
                    goto fill_done;
                }
                i--;
                if (gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, (size_t)i, &px2) < 0) {
                    failed = 1;
                    goto fill_done;
                }
                i--;
                if (py1 != py2 && ((py1 > row && py2 <= row) || (py1 <= row && py2 > row))) {
                    int node = (32 * px1 + 32 * (px2 - px1) * (row - py1) / (py2 - py1) + 16) / 32;
                    nodes[n_nodes++] = node;
                } else if (row == MAX(py1, py2)) {
                    if (py1 < py2) {
                        canvas->pixel(canvas->ctx, x + px2, y + py2, col, 1);
                    } else if (py2 < py1) {
                        canvas->pixel(canvas->ctx, x + px1, y + py1, col, 1);
                    } else {
                        gfx_shapes_line(canvas, x + px1, y + py1, x + px2, y + py2, col);
                    }
                }
                px1 = px2;
                py1 = py2;
            } while (i >= 0);
            if (!n_nodes) {
                continue;
            }
            i = 0;
            while (i < n_nodes - 1) {
                if (nodes[i] > nodes[i + 1]) {
                    int swap = nodes[i];
                    nodes[i] = nodes[i + 1];
                    nodes[i + 1] = swap;
                    if (i) {
                        i--;
                    }
                } else {
                    i++;
                }
            }
            for (i = 0; i < n_nodes; i += 2) {
                canvas->fill_rect(canvas->ctx, x + nodes[i], y + row, (nodes[i + 1] - nodes[i]) + 1, 1, col);
            }
        }
    fill_done:
        if (nodes != stack_nodes) {
            POLY_NODES_FREE(nodes, (size_t)n_poly);
        }
        if (failed) {
            return gfx_area_from_rect(0, 0, 0, 0);
        }
    } else {
        int px1, py1;
        if (gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, 0, &px1) < 0
            || gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, 1, &py1) < 0) {
            return gfx_area_from_rect(0, 0, 0, 0);
        }
        int i = n_poly * 2 - 1;
        do {
            int py2, px2;
            if (gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, (size_t)i, &py2) < 0) {
                return gfx_area_from_rect(0, 0, 0, 0);
            }
            i--;
            if (gfx_shapes_poly_int_from_buffer(coords, coords_len, itemsize, fmt, (size_t)i, &px2) < 0) {
                return gfx_area_from_rect(0, 0, 0, 0);
            }
            i--;
            gfx_shapes_line(canvas, x + px1, y + py1, x + px2, y + py2, col);
            px1 = px2;
            py1 = py2;
        } while (i >= 0);
    }
    return gfx_area_from_rect(x + bb_left, y + bb_top, bb_right - bb_left, bb_bottom - bb_top);
}

gfx_area_t gfx_shapes_blit(const gfx_canvas_t *canvas, const gfx_fb_t *source, int x, int y, int key, const gfx_fb_t *palette) {
    if ((x >= canvas->width) || (y >= canvas->height) || (-x >= source->width) || (-y >= source->height)) {
        return gfx_area_from_rect(0, 0, 0, 0);
    }

    int x0 = MAX(0, x);
    int y0 = MAX(0, y);
    int x1 = MAX(0, -x);
    int y1 = MAX(0, -y);
    int x0end = MIN(canvas->width, x + source->width);
    int y0end = MIN(canvas->height, y + source->height);

    /* Same format, no key, no palette: copy whole rows with memcpy. */
    if (key == -1 && palette == NULL && gfx_canvas_try_fb_blit_fb(canvas, source, x0, y0, x1, y1, x0end - x0, y0end - y0)) {
        return gfx_area_from_rect(x0, y0, x0end - x0, y0end - y0);
    }

    /* Same packed format into a target with its own blit_rect (a display
     * driver): hand it whole rows, as the pure-Python blit does. */
    int bpp = gfx_format_bytes_per_pixel(source->format);
    if (key == -1 && palette == NULL && canvas->blit_rect && bpp > 0
        && bpp == gfx_format_bytes_per_pixel(canvas->format)) {
        int w = x0end - x0;
        int h = y0end - y0;
        const uint8_t *src = (const uint8_t *)source->buf;
        size_t row_bytes = (size_t)source->stride * (size_t)bpp;
        if (w == source->stride) {
            const uint8_t *start = src + (size_t)y1 * row_bytes;
            if (canvas->blit_rect(canvas->ctx, start, x0, y0, w, h, bpp)) {
                return gfx_area_from_rect(x0, y0, w, h);
            }
        } else {
            int drew = 1;
            for (int row = 0; row < h && drew; row++) {
                const uint8_t *start = src + (size_t)(y1 + row) * row_bytes + (size_t)x1 * (size_t)bpp;
                drew = canvas->blit_rect(canvas->ctx, start, x0, y0 + row, w, 1, bpp);
            }
            if (drew) {
                return gfx_area_from_rect(x0, y0, w, h);
            }
        }
    }

    /* Iterate with a separate cursor: y0 is the origin of the returned Area and
     * must survive the loop. Advancing it directly made every blit report
     * Area(x0, y0end, w, 0) -- the wrong origin and a zero height. */
    for (int cy0 = y0; cy0 < y0end; ++cy0) {
        int cx1 = x1;
        for (int cx0 = x0; cx0 < x0end; ++cx0) {
            uint32_t col = gfx_fb_getpixel(source, (unsigned int)cx1, (unsigned int)y1);
            if (palette) {
                col = gfx_fb_getpixel(palette, (unsigned int)col, 0);
            }
            if ((int)col != key) {
                canvas->pixel(canvas->ctx, cx0, cy0, (int)col, 1);
            }
            ++cx1;
        }
        ++y1;
    }
    return gfx_area_from_rect(x0, y0, x0end - x0, y0end - y0);
}

static void circle_helper(const gfx_canvas_t *canvas, int x0, int y0, int r, int c, int x_offset, int y_offset) {
    int f = 1 - r;
    int ddF_x = 1;
    int ddF_y = -2 * r;
    int x = 0;
    int y = r;
    while (x < y) {
        if (f >= 0) {
            y -= 1;
            ddF_y += 2;
            f += ddF_y;
        }
        x += 1;
        ddF_x += 2;
        f += ddF_x;
        int offset_x = x + x_offset;
        int offset_y = y + y_offset;
        gfx_shapes_pixel(canvas, x0 + offset_x - 1, y0 - offset_y, c);
        gfx_shapes_pixel(canvas, x0 - offset_x, y0 - offset_y, c);
        gfx_shapes_pixel(canvas, x0 + offset_x - 1, y0 + offset_y - 1, c);
        gfx_shapes_pixel(canvas, x0 - offset_x, y0 + offset_y - 1, c);
        offset_x = y + x_offset;
        offset_y = x + y_offset;
        gfx_shapes_pixel(canvas, x0 + offset_x - 1, y0 + offset_y - 1, c);
        gfx_shapes_pixel(canvas, x0 - offset_x, y0 + offset_y - 1, c);
        gfx_shapes_pixel(canvas, x0 + offset_x - 1, y0 - offset_y, c);
        gfx_shapes_pixel(canvas, x0 - offset_x, y0 - offset_y, c);
    }
}

static gfx_area_t fill_circle_helper(const gfx_canvas_t *canvas, int x0, int y0, int r, int c, int x_offset, int y_offset) {
    int f = 1 - r;
    int ddF_x = 1;
    int ddF_y = -2 * r;
    int x = 0;
    int y = r;
    while (x < y) {
        if (f >= 0) {
            y -= 1;
            ddF_y += 2;
            f += ddF_y;
        }
        x += 1;
        ddF_x += 2;
        f += ddF_x;
        int offset_x = x + x_offset;
        int offset_y = y + y_offset;
        gfx_shapes_vline(canvas, x0 - offset_x, y0 - offset_y, 2 * offset_y, c);
        gfx_shapes_vline(canvas, x0 + offset_x - 1, y0 - offset_y, 2 * offset_y, c);
        offset_x = y + x_offset;
        offset_y = x + y_offset;
        gfx_shapes_vline(canvas, x0 - offset_x, y0 - offset_y, 2 * offset_y, c);
        gfx_shapes_vline(canvas, x0 + offset_x - 1, y0 - offset_y, 2 * offset_y, c);
    }
    return gfx_area_from_rect(x0 - r, y0 - r, 2 * r, 2 * r);
}

gfx_area_t gfx_shapes_circle(const gfx_canvas_t *canvas, int x0, int y0, int r, int c, int fill) {
    if (fill) {
        return fill_circle_helper(canvas, x0, y0, r, c, 0, 0);
    }
    circle_helper(canvas, x0, y0, r, c, 0, 0);
    return gfx_area_from_rect(x0 - r, y0 - r, 2 * r, 2 * r);
}

static gfx_area_t fill_round_rect(const gfx_canvas_t *canvas, int x0, int y0, int w, int h, int r, int c) {
    if (r > w / 2) {
        r = w / 2;
    }
    if (r > h / 2) {
        r = h / 2;
    }
    gfx_shapes_fill_rect(canvas, x0 + r, y0, w - 2 * r, h, c);
    fill_circle_helper(canvas, x0 + w / 2, y0 + h / 2, r, c, w / 2 - r, h / 2 - r);
    return gfx_area_from_rect(x0, y0, w, h);
}

gfx_area_t gfx_shapes_round_rect(const gfx_canvas_t *canvas, int x0, int y0, int w, int h, int r, int c, int fill) {
    if (r == 0) {
        return gfx_shapes_rect(canvas, x0, y0, w, h, c, fill);
    }
    if (fill) {
        return fill_round_rect(canvas, x0, y0, w, h, r, c);
    }
    if (r > w / 2) {
        r = w / 2;
    }
    if (r > h / 2) {
        r = h / 2;
    }
    gfx_shapes_hline(canvas, x0 + r, y0, w - 2 * r, c);
    gfx_shapes_hline(canvas, x0 + r, y0 + h - 1, w - 2 * r, c);
    gfx_shapes_vline(canvas, x0, y0 + r, h - 2 * r, c);
    gfx_shapes_vline(canvas, x0 + w - 1, y0 + r, h - 2 * r, c);
    circle_helper(canvas, x0 + w / 2, y0 + h / 2, r, c, w / 2 - r, h / 2 - r);
    return gfx_area_from_rect(x0, y0, w, h);
}

static gfx_area_t fill_triangle(const gfx_canvas_t *canvas, int x0, int y0, int x1, int y1, int x2, int y2, int c) {
    if (y0 > y1) {
        int t;
        t = y0; y0 = y1; y1 = t;
        t = x0; x0 = x1; x1 = t;
    }
    if (y1 > y2) {
        int t;
        t = y2; y2 = y1; y1 = t;
        t = x2; x2 = x1; x1 = t;
    }
    if (y0 > y1) {
        int t;
        t = y0; y0 = y1; y1 = t;
        t = x0; x0 = x1; x1 = t;
    }
    int a, b, last;
    if (y0 == y2) {
        a = b = x0;
        if (x1 < a) a = x1; else if (x1 > b) b = x1;
        if (x2 < a) a = x2; else if (x2 > b) b = x2;
        gfx_shapes_hline(canvas, a, y0, b - a + 1, c);
        return gfx_area_from_rect(MIN(x0, MIN(x1, x2)), MIN(y0, MIN(y1, y2)),
            MAX(x0, MAX(x1, x2)) - MIN(x0, MIN(x1, x2)) + 1,
            MAX(y0, MAX(y1, y2)) - MIN(y0, MIN(y1, y2)) + 1);
    }
    int dx01 = x1 - x0, dy01 = y1 - y0;
    int dx02 = x2 - x0, dy02 = y2 - y0;
    int dx12 = x2 - x1, dy12 = y2 - y1;
    if (dy01 == 0) dy01 = 1;
    if (dy02 == 0) dy02 = 1;
    if (dy12 == 0) dy12 = 1;
    int sa = 0, sb = 0;
    int y = y0;
    last = (y0 == y1) ? y1 - 1 : y1;
    while (y <= last) {
        a = x0 + sa / dy01;
        b = x0 + sb / dy02;
        sa += dx01;
        sb += dx02;
        if (a > b) { int t = a; a = b; b = t; }
        gfx_shapes_hline(canvas, a, y, b - a + 1, c);
        y += 1;
    }
    sa = dx12 * (y - y1);
    sb = dx02 * (y - y0);
    while (y <= y2) {
        a = x1 + sa / dy12;
        b = x0 + sb / dy02;
        sa += dx12;
        sb += dx02;
        if (a > b) { int t = a; a = b; b = t; }
        gfx_shapes_hline(canvas, a, y, b - a + 1, c);
        y += 1;
    }
    return gfx_area_from_rect(MIN(x0, MIN(x1, x2)), MIN(y0, MIN(y1, y2)),
        MAX(x0, MAX(x1, x2)) - MIN(x0, MIN(x1, x2)) + 1,
        MAX(y0, MAX(y1, y2)) - MIN(y0, MIN(y1, y2)) + 1);
}

gfx_area_t gfx_shapes_triangle(const gfx_canvas_t *canvas, int x0, int y0, int x1, int y1, int x2, int y2, int c, int fill) {
    if (fill) {
        return fill_triangle(canvas, x0, y0, x1, y1, x2, y2, c);
    }
    gfx_shapes_line(canvas, x0, y0, x1, y1, c);
    gfx_shapes_line(canvas, x1, y1, x2, y2, c);
    gfx_shapes_line(canvas, x2, y2, x0, y0, c);
    int left = MIN(x0, MIN(x1, x2));
    int top = MIN(y0, MIN(y1, y2));
    int right = MAX(x0, MAX(x1, x2));
    int bottom = MAX(y0, MAX(y1, y2));
    return gfx_area_from_rect(left, top, right - left, bottom - top);
}

gfx_area_t gfx_shapes_arc(const gfx_canvas_t *canvas, int x, int y, int r, int u0, int u1, int c) {
    int s0, c0;
    gfx_sin_cos_u(u0, &s0, &c0);
    int x0 = x + ((r * c0) >> 15);
    int y0 = y + ((r * s0) >> 15);
    int x_min = x0, x_max = x0;
    int y_min = y0, y_max = y0;
    int step = (u1 > u0) ? 1 : -1;
    for (int u = u0; (step > 0) ? (u < u1) : (u > u1);) {
        u += step;
        int s1, c1;
        gfx_sin_cos_u(u, &s1, &c1);
        int x1 = x + ((r * c1) >> 15);
        int y1 = y + ((r * s1) >> 15);
        gfx_shapes_line(canvas, x0, y0, x1, y1, c);
        x_min = MIN(x0, MIN(x1, x_min));
        x_max = MAX(x0, MAX(x1, x_max));
        y_min = MIN(y0, MIN(y1, y_min));
        y_max = MAX(y0, MAX(y1, y_max));
        x0 = x1;
        y0 = y1;
    }
    return gfx_area_from_rect(x_min, y_min, x_max - x_min, y_max - y_min);
}

static int rgb565_from_rgb(int r, int g, int b) {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xF8) >> 3);
}

static void rgb565_unpack(int c, int *r, int *g, int *b) {
    *r = (c >> 8) & 0xF8;
    *g = (c >> 3) & 0xFC;
    *b = (c << 3) & 0xF8;
}

static int rgb888_from_rgb(int r, int g, int b) {
    return ((r & 0xFF) << 16) | ((g & 0xFF) << 8) | (b & 0xFF);
}

static void rgb888_unpack(int c, int *r, int *g, int *b) {
    *r = (c >> 16) & 0xFF;
    *g = (c >> 8) & 0xFF;
    *b = c & 0xFF;
}

/* Floor division matching MicroPython / CPython ``a // b`` (toward -inf). */
static int idiv_floor(int a, int b) {
    int q = a / b;
    int r = a % b;
    if (r != 0 && ((a < 0) ^ (b < 0))) {
        q -= 1;
    }
    return q;
}

static int gradient_lerp_color(int format, int c1, int c2, int t, int span) {
    int grey_max = gfx_format_grey_max(format);
    if (grey_max >= 0) {
        int v = c1 + idiv_floor((c2 - c1) * t, span);
        if (v < 0) {
            v = 0;
        } else if (v > grey_max) {
            v = grey_max;
        }
        return v;
    }
    if (format == GFX_RGB888) {
        int r1, g1, b1, r2, g2, b2;
        rgb888_unpack(c1, &r1, &g1, &b1);
        rgb888_unpack(c2, &r2, &g2, &b2);
        int r = r1 + idiv_floor((r2 - r1) * t, span);
        int g = g1 + idiv_floor((g2 - g1) * t, span);
        int b = b1 + idiv_floor((b2 - b1) * t, span);
        return rgb888_from_rgb(r, g, b);
    }
    /* Default / RGB565 */
    int r1, g1, b1, r2, g2, b2;
    rgb565_unpack(c1, &r1, &g1, &b1);
    rgb565_unpack(c2, &r2, &g2, &b2);
    int r = r1 + idiv_floor((r2 - r1) * t, span);
    int g = g1 + idiv_floor((g2 - g1) * t, span);
    int b = b1 + idiv_floor((b2 - b1) * t, span);
    return rgb565_from_rgb(r, g, b);
}

gfx_area_t gfx_shapes_gradient_rect(const gfx_canvas_t *canvas, int x, int y, int w, int h, int c1, int c2, int vertical) {
    if (c1 == c2) {
        return gfx_shapes_fill_rect(canvas, x, y, w, h, c1);
    }
    int format = canvas->format;
    if (vertical) {
        for (int j = 0; j < h; j++) {
            int c = gradient_lerp_color(format, c1, c2, j, h);
            gfx_shapes_fill_rect(canvas, x, y + j, w, 1, c);
        }
    } else {
        for (int i = 0; i < w; i++) {
            int c = gradient_lerp_color(format, c1, c2, i, w);
            gfx_shapes_fill_rect(canvas, x + i, y, 1, h, c);
        }
    }
    return gfx_area_from_rect(x, y, w, h);
}

static int blit_pixel_from_buf(const uint8_t *src, int bpp) {
    if (bpp == 3) {
        return (int)src[0] << 16 | (int)src[1] << 8 | (int)src[2];
    }
    if (bpp == 2) {
        return (int)(src[0] | (src[1] << 8));
    }
    return (int)src[0];
}

gfx_area_t gfx_shapes_blit_rect(const gfx_canvas_t *canvas, const void *buf, int x, int y, int w, int h, int bpp) {
    if (bpp <= 0) {
        bpp = gfx_format_bytes_per_pixel(canvas->format);
        if (bpp <= 0) {
            bpp = 2;
        }
    }
    if (gfx_canvas_try_fb_blit_rect(canvas, buf, x, y, w, h, bpp)) {
        return gfx_area_from_rect(x, y, w, h);
    }
    if (canvas->blit_rect && w > 0 && h > 0 && canvas->blit_rect(canvas->ctx, buf, x, y, w, h, bpp)) {
        return gfx_area_from_rect(x, y, w, h);
    }
    const uint8_t *src = (const uint8_t *)buf;
    for (int row = 0; row < h; row++) {
        for (int col = 0; col < w; col++) {
            const uint8_t *p = src + ((size_t)row * (size_t)w + (size_t)col) * (size_t)bpp;
            gfx_shapes_pixel(canvas, x + col, y + row, blit_pixel_from_buf(p, bpp));
        }
    }
    return gfx_area_from_rect(x, y, w, h);
}

gfx_area_t gfx_shapes_blit_transparent(const gfx_canvas_t *canvas, const void *buf, int x, int y, int w, int h, int key, int bpp) {
    if (bpp <= 0) {
        bpp = gfx_format_bytes_per_pixel(canvas->format);
        if (bpp <= 0) {
            bpp = 2;
        }
    }
    const uint8_t *src = (const uint8_t *)buf;
    int stride = w * bpp;
    uint8_t key_bytes[4];
    key_bytes[0] = (uint8_t)(key & 0xFF);
    key_bytes[1] = (uint8_t)((key >> 8) & 0xFF);
    key_bytes[2] = (uint8_t)((key >> 16) & 0xFF);
    key_bytes[3] = (uint8_t)((key >> 24) & 0xFF);
    /* RGB888 buffer layout is R,G,B — match blit_pixel_from_buf packing. */
    if (bpp == 3) {
        key_bytes[0] = (uint8_t)((key >> 16) & 0xFF);
        key_bytes[1] = (uint8_t)((key >> 8) & 0xFF);
        key_bytes[2] = (uint8_t)(key & 0xFF);
    }
    for (int j = 0; j < h; j++) {
        int rowstart = j * stride;
        int colstart = 0;
        while (colstart < stride) {
            int startoffset = rowstart + colstart;
            int match = 1;
            for (int b = 0; b < bpp; b++) {
                if (src[startoffset + b] != key_bytes[b]) {
                    match = 0;
                    break;
                }
            }
            if (!match) {
                int colend = colstart;
                while (colend < stride) {
                    int endoffset = rowstart + colend;
                    int km = 1;
                    for (int b = 0; b < bpp; b++) {
                        if (src[endoffset + b] != key_bytes[b]) {
                            km = 0;
                            break;
                        }
                    }
                    if (km) {
                        break;
                    }
                    colend += bpp;
                }
                gfx_shapes_blit_rect(canvas, src + rowstart + colstart, x + colstart / bpp, y + j, (colend - colstart) / bpp, 1, bpp);
                colstart = colend;
            } else {
                colstart += bpp;
            }
        }
    }
    return gfx_area_from_rect(x, y, w, h);
}

gfx_area_t gfx_shapes_polygon(const gfx_canvas_t *canvas, const int *points, size_t n_points, int x, int y, int color, int rotate, int angle_u, int center_x, int center_y) {
    if (n_points < 3) {
        return gfx_area_from_rect(0, 0, 0, 0);
    }
    int rx[64], ry[64];
    if (n_points > 64) {
        return gfx_area_from_rect(0, 0, 0, 0);
    }
    int sin_a = 0, cos_a = 32767;
    if (rotate) {
        gfx_sin_cos_u(angle_u, &sin_a, &cos_a);
    }
    for (size_t i = 0; i < n_points; i++) {
        int px = points[i * 2];
        int py = points[i * 2 + 1];
        if (rotate) {
            int dx = px - center_x;
            int dy = py - center_y;
            rx[i] = x + center_x + ((dx * cos_a - dy * sin_a) >> 15);
            ry[i] = y + center_y + ((dx * sin_a + dy * cos_a) >> 15);
        } else {
            rx[i] = x + px;
            ry[i] = y + py;
        }
    }
    int left = rx[0], right = rx[0], top = ry[0], bottom = ry[0];
    for (size_t i = 1; i < n_points; i++) {
        left = MIN(left, rx[i]);
        right = MAX(right, rx[i]);
        top = MIN(top, ry[i]);
        bottom = MAX(bottom, ry[i]);
        gfx_shapes_line(canvas, rx[i - 1], ry[i - 1], rx[i], ry[i], color);
    }
    return gfx_area_from_rect(left, top, right - left, bottom - top);
}
