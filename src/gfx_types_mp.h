/*
 * The MicroPython types pygraphics defines, declared once.
 *
 * A firmware build defines each type as a constant in flash. A native .mpy
 * build can't: its tables are filled in when the module loads, so each type is
 * a writable mp_obj_full_type_t there, and the name stands for it.
 * SPDX-License-Identifier: MIT
 */
#ifndef GFX_TYPES_MP_H
#define GFX_TYPES_MP_H

#include "py/obj.h"

#if MICROPY_ENABLE_DYNRUNTIME
extern mp_obj_full_type_t gfx_natmod_type_framebuf;
extern mp_obj_full_type_t gfx_natmod_type_area;
extern mp_obj_full_type_t gfx_natmod_type_draw;
extern mp_obj_full_type_t gfx_natmod_type_clip_ctx;
extern mp_obj_full_type_t gfx_natmod_type_clipped_canvas;
extern mp_obj_full_type_t gfx_natmod_type_font;
extern mp_obj_full_type_t gfx_natmod_type_bmp565;
#define mp_type_framebuf (*(const mp_obj_type_t *)&gfx_natmod_type_framebuf)
#define mp_type_area (*(const mp_obj_type_t *)&gfx_natmod_type_area)
#define mp_type_draw (*(const mp_obj_type_t *)&gfx_natmod_type_draw)
#define mp_type_clip_ctx (*(const mp_obj_type_t *)&gfx_natmod_type_clip_ctx)
#define mp_type_clipped_canvas (*(const mp_obj_type_t *)&gfx_natmod_type_clipped_canvas)
#define mp_type_font (*(const mp_obj_type_t *)&gfx_natmod_type_font)
#define mp_type_bmp565 (*(const mp_obj_type_t *)&gfx_natmod_type_bmp565)
#else
extern const mp_obj_type_t mp_type_framebuf;
extern const mp_obj_type_t mp_type_area;
extern const mp_obj_type_t mp_type_draw;
extern const mp_obj_type_t mp_type_clip_ctx;
extern const mp_obj_type_t mp_type_clipped_canvas;
extern const mp_obj_type_t mp_type_font;
extern const mp_obj_type_t mp_type_bmp565;
#endif

/* Argument tables for mp_arg_parse_all. Constant in a firmware build; a native
 * .mpy builds them on the stack, because its qstrs aren't constants. */
#if MICROPY_ENABLE_DYNRUNTIME
#define GFX_ARG_TABLE const
#else
#define GFX_ARG_TABLE static const
#endif

#endif // GFX_TYPES_MP_H
