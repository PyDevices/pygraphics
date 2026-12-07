/*
 * Extended MicroPython bindings header.
 * SPDX-License-Identifier: MIT
 */
#ifndef GFX_BINDINGS_MP_H
#define GFX_BINDINGS_MP_H

#include "py/obj.h"
#include "gfx_bmp565.h"
#include "gfx_files.h"

/* MicroPython VFS file I/O backend. When enabled, image/font loaders read and
 * write through the same filesystem Python `open()` uses, so they work on any
 * port with a VFS (unix, webassembly, esp32, rp2, ...). Keyed off MICROPY_VFS;
 * define GFX_ENABLE_MP_VFS before including to override. */
#ifndef GFX_ENABLE_MP_VFS
#if defined(MICROPY_VFS) && MICROPY_VFS
#define GFX_ENABLE_MP_VFS 1
#else
#define GFX_ENABLE_MP_VFS 0
#endif
#endif

/* True when at least one file backend (VFS or host stdio) is available. */
#define GFX_MP_HAS_FILE_IO (GFX_ENABLE_MP_VFS || GFX_ENABLE_HOST_STDIO)

/* Image kinds accepted by gfxmp_load_framebuffer(). */
enum {
    GFXMP_ANY = 0,
    GFXMP_PBM,
    GFXMP_PGM,
    GFXMP_BMP,
};

/* Shared file helpers (implemented in gfx_module_mp.c), taking files the way
 * pngio, jpegio and svgio do. All raise a Python exception on failure. */
/* A path, read whole; a bytes-like object, as it is; or a binary stream, read
 * to the end. */
mp_obj_t gfxmp_read_source(mp_obj_t source);
/* Write a buffer object to a path, or to a binary stream. */
void gfxmp_write_target(mp_obj_t target, mp_obj_t data);
/* An image (PBM, PGM, BMP, or PNG through pngio for GFXMP_ANY) -> FrameBuffer. */
mp_obj_t gfxmp_load_framebuffer(mp_obj_t source, int expect_kind);
/* Save fb to a path (given the format's extension unless it has it; returns
 * the path written) or a binary stream (returns None). */
mp_obj_t gfxmp_save_framebuffer(const gfx_fb_t *fb, mp_obj_t target);

/* Degrees (arc) or radians (polygon) to the 1/256-turn steps the sine table
 * uses, computed as the pure-Python package computes them, so both draw the
 * same pixels on every port. */
int gfxmp_deg_to_u(mp_obj_t deg);
int gfxmp_rad_to_u(mp_obj_t rad);

typedef struct _mp_obj_framebuf_t {
    mp_obj_base_t base;
    mp_obj_t buf_obj;
    gfx_fb_t fb;
    gfx_canvas_t canvas;
    // False when made with areas=False: drawing calls return None, not a new Area.
    bool areas;
} mp_obj_framebuf_t;

mp_obj_t framebuf_make_new_helper(size_t n_args, const mp_obj_t *args_in, unsigned int buf_flags, mp_obj_framebuf_t *o);

#include "gfx_types_mp.h"

/* What a drawing call on canvas returns: a new Area, or None when canvas is a
 * FrameBuffer made with areas=False, or any canvas whose `_areas` is false,
 * so drawing makes no garbage. */
mp_obj_t gfx_area_mp_result(mp_obj_t canvas, const gfx_area_t *a);

typedef struct _mp_obj_bmp565_t {
    mp_obj_base_t base;
    gfx_bmp565_t bmp;
    mp_obj_t buf_obj;
    mp_obj_t filename_obj;
} mp_obj_bmp565_t;

#endif
