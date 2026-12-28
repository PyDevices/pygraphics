/*
 * graphics — MicroPython / CircuitPython module.
 * SPDX-License-Identifier: MIT
 */

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "py/runtime.h"
#include "py/binary.h"

#include "gfx_core.h"
#include "gfx_framebuffer.h"
#include "gfx_shapes.h"
#include "gfx_font.h"
#include "gfx_capabilities.h"
#include "gfx_area_mp.h"
#include "gfx_bindings_mp.h"
#include "gfx_files.h"

#if GFX_ENABLE_MP_VFS && !MICROPY_ENABLE_DYNRUNTIME
#include "py/builtin.h"
#endif

#include "gfx_types_mp.h"

/* ------------------------------------------------------------------ */
/* Files, the way pngio, jpegio and svgio take them: a path is opened  */
/* with the built-in open(), the one Python code calls, so it means    */
/* the same file it would from Python; a bytes-like object is used as  */
/* it is; anything else is a binary stream, read or written. These    */
/* are the only places graphics touches a filesystem.                  */
/* ------------------------------------------------------------------ */

/* Build the mode string at runtime rather than via MP_QSTR_rb/MP_QSTR_wb, so
 * we don't mint qstrs that can collide with the frozen-manifest qstr pool. A
 * native .mpy can't reach mp_builtin_open, so it looks open() up by name. */
static mp_obj_t gfxmp_open(mp_obj_t path, const char *mode) {
    mp_obj_t args[2] = { path, mp_obj_new_str(mode, strlen(mode)) };
    #if GFX_ENABLE_MP_VFS && !MICROPY_ENABLE_DYNRUNTIME
    return mp_builtin_open(MP_ARRAY_SIZE(args), args, (mp_map_t *)&mp_const_empty_map);
    #else
    return mp_call_function_n_kw(mp_load_global(MP_QSTR_open), MP_ARRAY_SIZE(args), 0, args);
    #endif
}

static void gfxmp_close(mp_obj_t f) {
    mp_obj_t dest[2];
    mp_load_method(f, MP_QSTR_close, dest);
    mp_call_method_n_kw(0, 0, dest);
}

mp_obj_t gfxmp_read_source(mp_obj_t source) {
    mp_buffer_info_t bi;
    /* A str has the buffer protocol too, so test for a path first. */
    if (!mp_obj_is_str(source) && mp_get_buffer(source, &bi, MP_BUFFER_READ)) {
        return source;
    }
    mp_obj_t f = source;
    if (mp_obj_is_str(source)) {
        f = gfxmp_open(source, "rb");
    }
    mp_obj_t dest[2];
    mp_load_method(f, MP_QSTR_read, dest);
    mp_obj_t data = mp_call_method_n_kw(0, 0, dest);
    if (f != source) {
        gfxmp_close(f);
    }
    return data;
}

void gfxmp_write_target(mp_obj_t target, mp_obj_t data) {
    mp_obj_t f = mp_obj_is_str(target) ? gfxmp_open(target, "wb") : target;
    mp_obj_t dest[3];
    mp_load_method(f, MP_QSTR_write, dest);
    dest[2] = data;
    mp_call_method_n_kw(1, 0, dest);
    if (f != target) {
        gfxmp_close(f);
    }
}

/* pngio, which OmniPython firmware has built in; pygraphics has no PNG code
 * of its own. A missing pngio raises its own ImportError. */
static mp_obj_t gfxmp_pngio(void) {
    return mp_import_name(MP_QSTR_pngio, mp_const_none, MP_OBJ_NEW_SMALL_INT(0));
}

/* A PNG's bytes to an RGB565 FrameBuffer, decoded by pngio. */
static mp_obj_t gfxmp_png_load(mp_obj_t data) {
    mp_obj_t dec = mp_call_function_0(mp_load_attr(gfxmp_pngio(), MP_QSTR_PngDecoder));
    mp_obj_t dest[3];
    mp_load_method(dec, MP_QSTR_open, dest);
    dest[2] = data;
    mp_call_method_n_kw(1, 0, dest);
    mp_int_t w = mp_obj_get_int(mp_load_attr(dec, MP_QSTR_width));
    mp_int_t h = mp_obj_get_int(mp_load_attr(dec, MP_QSTR_height));
    size_t len = (size_t)w * (size_t)h * 2;
    mp_obj_t buf = mp_obj_new_bytearray_by_ref(len, m_new(uint8_t, len));
    mp_load_method(dec, MP_QSTR_decode, dest);
    dest[2] = buf;
    mp_call_method_n_kw(1, 0, dest);
    mp_obj_t args[4] = { buf, mp_obj_new_int(w), mp_obj_new_int(h), mp_obj_new_int(GFX_RGB565) };
    return framebuf_make_new_helper(4, args, MP_BUFFER_WRITE, NULL);
}

mp_obj_t gfxmp_load_framebuffer(mp_obj_t source, int expect_kind) {
    mp_obj_t data = gfxmp_read_source(source);
    mp_buffer_info_t bi;
    mp_get_buffer_raise(data, &bi, MP_BUFFER_READ);
    const uint8_t *bytes = (const uint8_t *)bi.buf;
    if (expect_kind == GFXMP_ANY && gfx_image_is_png(bytes, bi.len)) {
        return gfxmp_png_load(data);
    }
    if (expect_kind != GFXMP_ANY && bi.len >= 2) {
        int ok = 1;
        if (expect_kind == GFXMP_PBM) {
            ok = (bytes[0] == 'P' && bytes[1] == '4');
        } else if (expect_kind == GFXMP_PGM) {
            ok = (bytes[0] == 'P' && bytes[1] == '5');
        } else if (expect_kind == GFXMP_BMP) {
            ok = (bytes[0] == 'B' && bytes[1] == 'M');
        }
        if (!ok) {
            mp_raise_ValueError(MP_ERROR_TEXT("Unexpected image format"));
        }
    }
    gfx_image_info_t info;
    if (gfx_image_probe(bytes, bi.len, &info) < 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("Unsupported image"));
    }
    uint8_t *dst = m_new(uint8_t, info.buffer_len);
    if (gfx_image_decode(bytes, bi.len, &info, dst, info.buffer_len) < 0) {
        m_del(uint8_t, dst, info.buffer_len);
        mp_raise_ValueError(MP_ERROR_TEXT("Image decode failed"));
    }
    mp_obj_t buf = mp_obj_new_bytearray_by_ref(info.buffer_len, dst);
    mp_obj_t tuple[4] = {
        buf,
        mp_obj_new_int(info.width),
        mp_obj_new_int(info.height),
        mp_obj_new_int(info.format),
    };
    return framebuf_make_new_helper(4, tuple, MP_BUFFER_WRITE, NULL);
}

/* fb's pixels as PNG bytes, encoded by pngio. */
static mp_obj_t gfxmp_png_bytes(const gfx_fb_t *fb) {
    if (!gfx_image_png_takes(fb->format)) {
        mp_raise_ValueError(MP_ERROR_TEXT("PNG save not supported for this framebuffer format"));
    }
    mp_obj_t pngio = gfxmp_pngio();
    if (mp_obj_get_int(mp_load_attr(pngio, MP_QSTR_RGB565)) != GFX_RGB565) {
        mp_raise_msg(&mp_type_ImportError, MP_ERROR_TEXT("pngio is older than pygraphics: its formats aren't framebuf's numbers"));
    }
    mp_obj_t enc = mp_call_function_0(mp_load_attr(pngio, MP_QSTR_PngEncoder));
    mp_obj_t args[7];
    mp_load_method(enc, MP_QSTR_encode, args);
    args[2] = mp_obj_new_bytearray_by_ref(gfx_image_pngio_len(fb->format, fb->width, fb->height), fb->buf);
    args[3] = MP_OBJ_NEW_SMALL_INT(fb->width);
    args[4] = MP_OBJ_NEW_SMALL_INT(fb->height);
    args[5] = MP_OBJ_NEW_QSTR(MP_QSTR_format);
    args[6] = MP_OBJ_NEW_SMALL_INT(fb->format);
    return mp_call_method_n_kw(3, 1, args);
}

/* fb encoded as a save to `path` writes it (NULL: a stream, which has no name
 * to ask for PNG). */
static mp_obj_t gfxmp_encode(const gfx_fb_t *fb, const char *path) {
    if (gfx_image_png_wanted(fb->format, path)) {
        return gfxmp_png_bytes(fb);
    }
    size_t enc_len;
    if (gfx_image_encoded_size(fb, &enc_len, NULL) < 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("Cannot encode this framebuffer format"));
    }
    uint8_t *enc = m_new(uint8_t, enc_len);
    size_t written = 0;
    if (gfx_image_encode(fb, enc, enc_len, &written) < 0) {
        m_del(uint8_t, enc, enc_len);
        mp_raise_ValueError(MP_ERROR_TEXT("Image encode failed"));
    }
    return mp_obj_new_bytearray_by_ref(written, enc);
}

mp_obj_t gfxmp_save_framebuffer(const gfx_fb_t *fb, mp_obj_t target) {
    if (!mp_obj_is_str(target)) {
        gfxmp_write_target(target, gfxmp_encode(fb, NULL));
        return mp_const_none;
    }
    /* A path gets the format's extension unless it already ends with it. */
    const char *path = mp_obj_str_get_str(target);
    const char *ext = "png";
    int has_ext;
    size_t plen = strlen(path);
    if (gfx_image_png_wanted(fb->format, path)) {
        has_ext = gfx_image_png_named(path);
    } else {
        if (gfx_image_encoded_size(fb, NULL, &ext) < 0) {
            mp_raise_ValueError(MP_ERROR_TEXT("Cannot encode this framebuffer format"));
        }
        size_t elen = strlen(ext);
        has_ext = plen > elen + 1 && path[plen - elen - 1] == '.'
            && memcmp(path + plen - elen, ext, elen) == 0;
    }
    if (!has_ext) {
        size_t elen = strlen(ext);
        char *named = m_new(char, plen + elen + 2);
        memcpy(named, path, plen);
        named[plen] = '.';
        memcpy(named + plen + 1, ext, elen + 1);
        target = mp_obj_new_str(named, plen + elen + 1);
        m_del(char, named, plen + elen + 2);
        path = mp_obj_str_get_str(target);
    }
    gfxmp_write_target(target, gfxmp_encode(fb, path));
    return target;
}

static mp_obj_framebuf_t *framebuf_from_obj(mp_obj_t obj) {
    mp_obj_t native = mp_obj_cast_to_native_base(obj, MP_OBJ_FROM_PTR(&mp_type_framebuf));
    if (native == MP_OBJ_NULL) {
        mp_raise_TypeError(MP_ERROR_TEXT("FrameBuffer required"));
    }
    return MP_OBJ_TO_PTR(native);
}

mp_obj_t framebuf_make_new_helper(size_t n_args, const mp_obj_t *args_in, unsigned int buf_flags, mp_obj_framebuf_t *o) {
    mp_int_t width = mp_obj_get_int(args_in[1]);
    mp_int_t height = mp_obj_get_int(args_in[2]);
    mp_int_t format = mp_obj_get_int(args_in[3]);
    mp_int_t stride_arg = n_args >= 5 ? mp_obj_get_int(args_in[4]) : width;
    int stride = (int)stride_arg;

    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(args_in[0], &bufinfo, buf_flags);

    if (gfx_fb_validate_buffer(bufinfo.len, (int)width, (int)height, (int)format, &stride) < 0) {
        mp_raise_ValueError(NULL);
    }

    if (o == NULL) {
        o = mp_obj_malloc(mp_obj_framebuf_t, &mp_type_framebuf);
    }
    o->buf_obj = args_in[0];
    o->areas = true;
    o->fb.buf = bufinfo.buf;
    o->fb.width = width;
    o->fb.height = height;
    o->fb.format = format;
    o->fb.stride = stride;
    gfx_fb_canvas_init(&o->canvas, &o->fb);
    return MP_OBJ_FROM_PTR(o);
}

static mp_obj_t framebuf_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *args_in) {
    mp_arg_check_num(n_args, n_kw, 4, 5, true);
    bool areas = true;
    for (size_t i = 0; i < n_kw; ++i) {
        if (args_in[n_args + 2 * i] != MP_OBJ_NEW_QSTR(MP_QSTR_areas)) {
            mp_raise_TypeError(MP_ERROR_TEXT("unexpected keyword argument"));
        }
        areas = mp_obj_is_true(args_in[n_args + 2 * i + 1]);
    }
    mp_obj_framebuf_t *o = mp_obj_malloc(mp_obj_framebuf_t, type);
    mp_obj_t out = framebuf_make_new_helper(n_args, args_in, MP_BUFFER_WRITE, o);
    o->areas = areas;
    return out;
}

static inline mp_obj_t framebuf_area(const mp_obj_framebuf_t *self, const gfx_area_t *a) {
    return self->areas ? gfx_area_mp_from_gfx(a) : mp_const_none;
}

mp_obj_t gfx_area_mp_result(mp_obj_t canvas, const gfx_area_t *a) {
    mp_obj_t native = mp_obj_cast_to_native_base(canvas, MP_OBJ_FROM_PTR(&mp_type_framebuf));
    if (native != MP_OBJ_NULL) {
        if (!((mp_obj_framebuf_t *)MP_OBJ_TO_PTR(native))->areas) {
            return mp_const_none;
        }
        return gfx_area_mp_from_gfx(a);
    }
    /* Any other canvas turns areas off with a false _areas attribute, as in
     * the pure-Python package. */
    mp_obj_t dest[2];
    mp_load_method_maybe(canvas, MP_QSTR__areas, dest);
    if (dest[0] != MP_OBJ_NULL && dest[1] == MP_OBJ_NULL && !mp_obj_is_true(dest[0])) {
        return mp_const_none;
    }
    return gfx_area_mp_from_gfx(a);
}

static mp_obj_t framebuf_from_file_fun(mp_obj_t path_in) {
    return gfxmp_load_framebuffer(path_in, GFXMP_ANY);
}
static MP_DEFINE_CONST_FUN_OBJ_1(framebuf_from_file_fun_obj, framebuf_from_file_fun);
static MP_DEFINE_CONST_STATICMETHOD_OBJ(framebuf_from_file_obj, MP_ROM_PTR(&framebuf_from_file_fun_obj));

static void framebuf_args(const mp_obj_t *args_in, mp_int_t *args_out, int n) {
    for (int i = 0; i < n; ++i) {
        args_out[i] = mp_obj_get_int(args_in[i + 1]);
    }
}

static mp_int_t framebuf_get_buffer(mp_obj_t self_in, mp_buffer_info_t *bufinfo, mp_uint_t flags) {
    mp_obj_framebuf_t *self = framebuf_from_obj(self_in);
    return mp_get_buffer(self->buf_obj, bufinfo, flags) ? 0 : 1;
}

static mp_obj_t framebuf_fill(mp_obj_t self_in, mp_obj_t col_in) {
    mp_obj_framebuf_t *self = framebuf_from_obj(self_in);
    gfx_area_t area = gfx_shapes_fill(&self->canvas, mp_obj_get_int(col_in));
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_2(framebuf_fill_obj, framebuf_fill);

static mp_obj_t framebuf_fill_rect(size_t n_args, const mp_obj_t *args_in) {
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    mp_int_t args[5];
    framebuf_args(args_in, args, 5);
    gfx_area_t area = gfx_shapes_fill_rect(&self->canvas, args[0], args[1], args[2], args[3], args[4]);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_fill_rect_obj, 6, 6, framebuf_fill_rect);

static mp_obj_t framebuf_pixel(size_t n_args, const mp_obj_t *args_in) {
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    mp_int_t x = mp_obj_get_int(args_in[1]);
    mp_int_t y = mp_obj_get_int(args_in[2]);
    if (0 <= x && x < self->fb.width && 0 <= y && y < self->fb.height) {
        if (n_args == 3) {
            return MP_OBJ_NEW_SMALL_INT(gfx_fb_getpixel(&self->fb, x, y));
        }
        gfx_area_t area = gfx_shapes_pixel(&self->canvas, x, y, mp_obj_get_int(args_in[3]));
        return framebuf_area(self, &area);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_pixel_obj, 3, 4, framebuf_pixel);

static mp_obj_t framebuf_hline(size_t n_args, const mp_obj_t *args_in) {
    (void)n_args;
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    mp_int_t args[4];
    framebuf_args(args_in, args, 4);
    gfx_area_t area = gfx_shapes_hline(&self->canvas, args[0], args[1], args[2], args[3]);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_hline_obj, 5, 5, framebuf_hline);

static mp_obj_t framebuf_vline(size_t n_args, const mp_obj_t *args_in) {
    (void)n_args;
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    mp_int_t args[4];
    framebuf_args(args_in, args, 4);
    gfx_area_t area = gfx_shapes_vline(&self->canvas, args[0], args[1], args[2], args[3]);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_vline_obj, 5, 5, framebuf_vline);

static mp_obj_t framebuf_rect(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_w, ARG_h, ARG_c, ARG_fill_pos, ARG_f, ARG_fill };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_c, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_f, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_fill, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    bool fill = parsed[ARG_fill_pos].u_int || parsed[ARG_f].u_bool || parsed[ARG_fill].u_bool;
    gfx_area_t area = gfx_shapes_rect(&self->canvas, parsed[ARG_x].u_int, parsed[ARG_y].u_int,
        parsed[ARG_w].u_int, parsed[ARG_h].u_int, parsed[ARG_c].u_int, fill);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_rect_obj, 6, framebuf_rect);

static mp_obj_t framebuf_round_rect(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_w, ARG_h, ARG_r, ARG_c, ARG_fill_pos, ARG_f, ARG_fill };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_c, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_f, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_fill, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    bool fill = parsed[ARG_fill_pos].u_int || parsed[ARG_f].u_bool || parsed[ARG_fill].u_bool;
    gfx_area_t area = gfx_shapes_round_rect(&self->canvas, parsed[ARG_x].u_int, parsed[ARG_y].u_int,
        parsed[ARG_w].u_int, parsed[ARG_h].u_int, parsed[ARG_r].u_int, parsed[ARG_c].u_int, fill);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_round_rect_obj, 7, framebuf_round_rect);

static mp_obj_t framebuf_circle(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_r, ARG_c, ARG_fill_pos, ARG_f, ARG_fill };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_c, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_f, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_fill, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    bool fill = parsed[ARG_fill_pos].u_int || parsed[ARG_f].u_bool || parsed[ARG_fill].u_bool;
    gfx_area_t area = gfx_shapes_circle(&self->canvas, parsed[ARG_x].u_int, parsed[ARG_y].u_int,
        parsed[ARG_r].u_int, parsed[ARG_c].u_int, fill);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_circle_obj, 5, framebuf_circle);

static mp_obj_t framebuf_line(size_t n_args, const mp_obj_t *args_in) {
    (void)n_args;
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    mp_int_t args[5];
    framebuf_args(args_in, args, 5);
    gfx_area_t area = gfx_shapes_line(&self->canvas, args[0], args[1], args[2], args[3], args[4]);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_line_obj, 6, 6, framebuf_line);

static mp_obj_t framebuf_ellipse(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_rx, ARG_ry, ARG_c, ARG_fill_pos, ARG_mask_pos, ARG_f, ARG_fill, ARG_m };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_c, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0x0f} },
        { MP_QSTR_f, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_fill, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_m, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 0x0f} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    bool fill = parsed[ARG_fill_pos].u_int || parsed[ARG_f].u_bool || parsed[ARG_fill].u_bool;
    mp_int_t mask = (n_args > 7) ? parsed[ARG_mask_pos].u_int : parsed[ARG_m].u_int;
    gfx_area_t area = gfx_shapes_ellipse(&self->canvas, parsed[ARG_x].u_int, parsed[ARG_y].u_int,
        parsed[ARG_rx].u_int, parsed[ARG_ry].u_int, parsed[ARG_c].u_int, fill, mask);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_ellipse_obj, 6, framebuf_ellipse);

#if MICROPY_PY_ARRAY
static mp_obj_t framebuf_poly(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_coords, ARG_c, ARG_fill_pos, ARG_f, ARG_fill };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_c, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_f, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_fill, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(parsed[ARG_coords].u_obj, &bufinfo, MP_BUFFER_READ);
    bool fill = parsed[ARG_fill_pos].u_int || parsed[ARG_f].u_bool || parsed[ARG_fill].u_bool;
    size_t itemsize = mp_binary_get_size('@', bufinfo.typecode, NULL);
    char fmt[2] = { (char)bufinfo.typecode, '\0' };
    int nomem = 0;
    gfx_area_t area = gfx_shapes_poly(&self->canvas, parsed[ARG_x].u_int, parsed[ARG_y].u_int,
        bufinfo.buf, bufinfo.len, itemsize, fmt, parsed[ARG_c].u_int, fill, &nomem);
    if (nomem) {
        mp_raise_msg(&mp_type_MemoryError, MP_ERROR_TEXT("poly: no memory for the fill"));
    }
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_poly_obj, 5, framebuf_poly);
#endif

static void get_readonly_framebuffer(mp_obj_t arg, mp_obj_framebuf_t *rofb) {
    mp_obj_t fb = mp_obj_cast_to_native_base(arg, MP_OBJ_FROM_PTR(&mp_type_framebuf));
    if (fb != MP_OBJ_NULL) {
        *rofb = *(mp_obj_framebuf_t *)MP_OBJ_TO_PTR(fb);
    } else {
        size_t len;
        mp_obj_t *items;
        mp_obj_get_array(arg, &len, &items);
        if (len < 4 || len > 5) {
            mp_raise_ValueError(NULL);
        }
        framebuf_make_new_helper(len, items, MP_BUFFER_READ, rofb);
    }
}

static mp_obj_t framebuf_blit(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_source, ARG_x, ARG_y, ARG_key_pos, ARG_palette_pos, ARG_key, ARG_palette };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_, MP_ARG_OBJ, {.u_obj = mp_const_none} },
        { MP_QSTR_key, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = -1} },
        { MP_QSTR_palette, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = mp_const_none} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    mp_obj_framebuf_t source;
    get_readonly_framebuffer(parsed[ARG_source].u_obj, &source);
    mp_int_t key = (n_args > 4) ? parsed[ARG_key_pos].u_int : parsed[ARG_key].u_int;
    mp_obj_t pal_obj = (n_args > 5) ? parsed[ARG_palette_pos].u_obj : parsed[ARG_palette].u_obj;
    const gfx_fb_t *pal = NULL;
    mp_obj_framebuf_t palette;
    if (pal_obj != mp_const_none) {
        get_readonly_framebuffer(pal_obj, &palette);
        pal = &palette.fb;
    }
    gfx_area_t area = gfx_shapes_blit(&self->canvas, &source.fb, parsed[ARG_x].u_int, parsed[ARG_y].u_int, key, pal);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_blit_obj, 4, framebuf_blit);

static mp_obj_t framebuf_blit_rect(size_t n_args, const mp_obj_t *args_in) {
    (void)n_args;
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(args_in[1], &bufinfo, MP_BUFFER_READ);
    int bpp = gfx_format_bytes_per_pixel(self->canvas.format);
    gfx_area_t area = gfx_shapes_blit_rect(&self->canvas, bufinfo.buf, mp_obj_get_int(args_in[2]),
        mp_obj_get_int(args_in[3]), mp_obj_get_int(args_in[4]), mp_obj_get_int(args_in[5]), bpp);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_blit_rect_obj, 6, 6, framebuf_blit_rect);

static mp_obj_t framebuf_blit_transparent(size_t n_args, const mp_obj_t *args_in) {
    (void)n_args;
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(args_in[1], &bufinfo, MP_BUFFER_READ);
    int bpp = gfx_format_bytes_per_pixel(self->canvas.format);
    gfx_area_t area = gfx_shapes_blit_transparent(&self->canvas, bufinfo.buf, mp_obj_get_int(args_in[2]),
        mp_obj_get_int(args_in[3]), mp_obj_get_int(args_in[4]), mp_obj_get_int(args_in[5]),
        mp_obj_get_int(args_in[6]), bpp);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_blit_transparent_obj, 7, 7, framebuf_blit_transparent);

static mp_obj_t framebuf_blit_alpha(size_t n_args, const mp_obj_t *args_in) {
    (void)n_args;
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    mp_buffer_info_t bufinfo;
    mp_get_buffer_raise(args_in[1], &bufinfo, MP_BUFFER_READ);
    int x = mp_obj_get_int(args_in[2]);
    int y = mp_obj_get_int(args_in[3]);
    int w = mp_obj_get_int(args_in[4]);
    int h = mp_obj_get_int(args_in[5]);
    int rc = gfx_fb_blit_alpha(&self->fb, bufinfo.buf, bufinfo.len, x, y, w, h, mp_obj_get_int(args_in[6]));
    if (rc == GFX_ALPHA_BAD_FORMAT) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("blit_alpha: unsupported format %s"),
            gfx_format_name(self->fb.format));
    } else if (rc == GFX_ALPHA_BAD_SIZE) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_alpha: negative width or height"));
    } else if (rc == GFX_ALPHA_SHORT_BUFFER) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_alpha: buffer shorter than w*h"));
    }
    gfx_area_t area = gfx_area_from_rect(x, y, w, h);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_blit_alpha_obj, 7, 7, framebuf_blit_alpha);

#if MICROPY_PY_BUILTINS_FLOAT || MICROPY_ENABLE_DYNRUNTIME
static int gfxmp_blend_scaled(mp_obj_t value, int limit, mp_obj_t factor, int divisor) {
    mp_obj_t lo = MP_OBJ_NEW_SMALL_INT(-limit);
    mp_obj_t hi = MP_OBJ_NEW_SMALL_INT(limit);
    if (!mp_obj_is_true(mp_binary_op(MP_BINARY_OP_MORE_EQUAL, value, lo))
        || !mp_obj_is_true(mp_binary_op(MP_BINARY_OP_LESS_EQUAL, value, hi))) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_blend: size, scale or angle out of range"));
    }
    mp_obj_t scaled = mp_binary_op(MP_BINARY_OP_MULTIPLY, value, factor);
    if (divisor != 1) {
        /* Multiply first: dividing 65536 by 360 first loses bits under a 30-bit float. */
        scaled = mp_binary_op(MP_BINARY_OP_TRUE_DIVIDE, scaled, MP_OBJ_NEW_SMALL_INT(divisor));
    }
    return mp_obj_get_int(mp_call_function_1(MP_OBJ_FROM_PTR(&mp_type_int), scaled));
}

void gfxmp_blend_params(mp_obj_t scale, mp_obj_t scale_y, mp_obj_t angle, gfxmp_blend_t *out) {
    mp_obj_t one_turn = MP_OBJ_NEW_SMALL_INT(65536);
    out->scale_x_q = gfxmp_blend_scaled(scale, 1024, one_turn, 1);
    out->scale_y_q = scale_y == mp_const_none ? out->scale_x_q : gfxmp_blend_scaled(scale_y, 1024, one_turn, 1);
    out->angle_u = gfxmp_blend_scaled(angle, 1000000, one_turn, 360);
}
#else
/* No float objects: whole scales and whole degrees. */
void gfxmp_blend_params(mp_obj_t scale, mp_obj_t scale_y, mp_obj_t angle, gfxmp_blend_t *out) {
    mp_int_t sx = mp_obj_get_int(scale);
    mp_int_t sy = scale_y == mp_const_none ? sx : mp_obj_get_int(scale_y);
    mp_int_t deg = mp_obj_get_int(angle);
    if (sx < -1024 || sx > 1024 || sy < -1024 || sy > 1024 || deg < -1000000 || deg > 1000000) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_blend: size, scale or angle out of range"));
    }
    out->scale_x_q = (int)(sx * 65536);
    out->scale_y_q = (int)(sy * 65536);
    out->angle_u = (int)((long long)deg * 65536 / 360);
}
#endif

void gfxmp_blend_raise(int rc, int format) {
    if (rc == GFX_BLEND_BAD_FORMAT) {
        mp_raise_msg_varg(&mp_type_ValueError, MP_ERROR_TEXT("blit_blend: unsupported format %s"), gfx_format_name(format));
    } else if (rc == GFX_BLEND_BAD_SIZE) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_blend: negative width or height"));
    } else if (rc == GFX_BLEND_SHORT_BUFFER) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_blend: buffer shorter than w*h pixels"));
    } else if (rc == GFX_BLEND_SHORT_ALPHA) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_blend: alpha shorter than w*h"));
    } else if (rc == GFX_BLEND_BAD_OPACITY) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_blend: opacity must be 0 to 255"));
    } else if (rc == GFX_BLEND_TOO_LARGE) {
        mp_raise_ValueError(MP_ERROR_TEXT("blit_blend: size, scale or angle out of range"));
    }
}

static mp_obj_t framebuf_blit_blend(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    GFX_ARG_TABLE mp_arg_t allowed_args[] = { GFXMP_BLEND_ARGS };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[GFXMP_BLEND_SELF].u_obj);
    gfxmp_blend_t p;
    gfxmp_blend_params(parsed[GFXMP_BLEND_SCALE].u_obj, parsed[GFXMP_BLEND_SCALE_Y].u_obj,
        parsed[GFXMP_BLEND_ANGLE].u_obj, &p);
    mp_buffer_info_t bufinfo, alphainfo;
    mp_get_buffer_raise(parsed[GFXMP_BLEND_BUF].u_obj, &bufinfo, MP_BUFFER_READ);
    bool have_alpha = parsed[GFXMP_BLEND_ALPHA].u_obj != mp_const_none;
    if (have_alpha) {
        mp_get_buffer_raise(parsed[GFXMP_BLEND_ALPHA].u_obj, &alphainfo, MP_BUFFER_READ);
    }
    gfx_area_t area;
    int rc = gfx_fb_blit_blend(&self->fb, bufinfo.buf, bufinfo.len, have_alpha ? alphainfo.buf : NULL,
        have_alpha ? alphainfo.len : 0, parsed[GFXMP_BLEND_X].u_int, parsed[GFXMP_BLEND_Y].u_int,
        parsed[GFXMP_BLEND_W].u_int, parsed[GFXMP_BLEND_H].u_int, p.scale_x_q, p.scale_y_q, p.angle_u,
        parsed[GFXMP_BLEND_OPACITY].u_int, &area);
    gfxmp_blend_raise(rc, self->fb.format);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_blit_blend_obj, 7, framebuf_blit_blend);

static mp_obj_t framebuf_blit_batch(mp_obj_t self_in, mp_obj_t commands) {
    gfx_batch_t batch;
    batch.used = 0;
    mp_obj_framebuf_t *self = framebuf_from_obj(self_in);
    size_t count;
    mp_obj_t *rows;
    mp_obj_get_array(commands, &count, &rows);
    for (size_t i = 0; i < count; ++i) {
        size_t n;
        mp_obj_t *row;
        mp_obj_get_array(rows[i], &n, &row);
        if (n == 8) {
            /* Compare the kind as an object: mp_obj_get_int truncates on a native
             * module, so 4294967298 would otherwise wrap to 2. */
            int op = 0;
            for (int k = 1; k <= 4; ++k) {
                if (mp_obj_is_true(mp_binary_op(MP_BINARY_OP_EQUAL, row[0], mp_obj_new_int(k)))) {
                    op = k;
                    break;
                }
            }
            if (op == 0) {
                mp_raise_ValueError(MP_ERROR_TEXT("blit_batch: invalid primitive or mask"));
            }
            int x = mp_obj_get_int(row[1]), y = mp_obj_get_int(row[2]);
            int w = mp_obj_get_int(row[3]), h = mp_obj_get_int(row[4]);
            int color = mp_obj_get_int(row[5]), fill = mp_obj_get_int(row[6]);
            /* Buffers last: an __int__ above could have resized the mask. */
            mp_buffer_info_t mask = {0};
            if (op == 4) {
                mp_get_buffer_raise(row[7], &mask, MP_BUFFER_READ);
            }
            if (!gfx_shapes_command(&self->canvas, &self->fb, op, x, y, w, h, color, fill,
                    mask.buf, mask.len)) {
                mp_raise_ValueError(MP_ERROR_TEXT("blit_batch: invalid primitive or mask"));
            }
            continue;
        }
        if (n != 6 && n != 7) {
            mp_raise_ValueError(MP_ERROR_TEXT("blit_batch: expected 6, 7 or 8 fields"));
        }
        int x = mp_obj_get_int(row[2]), y = mp_obj_get_int(row[3]);
        int w = mp_obj_get_int(row[4]), h = mp_obj_get_int(row[5]);
        int opacity = n == 7 ? mp_obj_get_int(row[6]) : 255;
        mp_buffer_info_t buf, alpha;
        mp_get_buffer_raise(row[0], &buf, MP_BUFFER_READ);
        bool masked = row[1] != mp_const_none;
        if (masked) {
            mp_get_buffer_raise(row[1], &alpha, MP_BUFFER_READ);
        }
        int rc = gfx_fb_blit_command(&batch, &self->fb, buf.buf, buf.len, masked ? alpha.buf : NULL,
            masked ? alpha.len : 0, x, y, w, h, opacity);
        gfxmp_blend_raise(rc, self->fb.format);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(framebuf_blit_batch_obj, framebuf_blit_batch);

/* The pure-Python package does int(deg * (256 / 360)) and
 * int(rad * 40.74366543152521). Doing the same arithmetic through the
 * interpreter gives the same steps on every port, float or double, and keeps
 * floating point out of the C. */
#if MICROPY_PY_BUILTINS_FLOAT || MICROPY_ENABLE_DYNRUNTIME
static int gfxmp_scale_to_u(mp_obj_t angle, mp_obj_t scale) {
    mp_obj_t u = mp_binary_op(MP_BINARY_OP_MULTIPLY, angle, scale);
    return mp_obj_get_int(mp_call_function_1(MP_OBJ_FROM_PTR(&mp_type_int), u));
}

int gfxmp_deg_to_u(mp_obj_t deg) {
    return gfxmp_scale_to_u(deg,
        mp_binary_op(MP_BINARY_OP_TRUE_DIVIDE, MP_OBJ_NEW_SMALL_INT(256), MP_OBJ_NEW_SMALL_INT(360)));
}

int gfxmp_rad_to_u(mp_obj_t rad) {
    static const char scale[] = "40.74366543152521";
    mp_obj_t text = mp_obj_new_str(scale, sizeof(scale) - 1);
    return gfxmp_scale_to_u(rad, mp_call_function_1(MP_OBJ_FROM_PTR(&mp_type_float), text));
}
#else
/* No float objects: angles are whole degrees or radians. */
int gfxmp_deg_to_u(mp_obj_t deg) {
    return (int)(mp_obj_get_int(deg) * 256 / 360);
}

int gfxmp_rad_to_u(mp_obj_t rad) {
    return (int)((long long)mp_obj_get_int(rad) * 4074366543LL / 100000000LL);
}
#endif

static mp_obj_t framebuf_arc(size_t n_args, const mp_obj_t *args_in) {
    (void)n_args;
    mp_obj_framebuf_t *self = framebuf_from_obj(args_in[0]);
    gfx_area_t area = gfx_shapes_arc(&self->canvas, mp_obj_get_int(args_in[1]), mp_obj_get_int(args_in[2]),
        mp_obj_get_int(args_in[3]), gfxmp_deg_to_u(args_in[4]), gfxmp_deg_to_u(args_in[5]),
        mp_obj_get_int(args_in[6]));
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_arc_obj, 7, 7, framebuf_arc);

static mp_obj_t framebuf_triangle(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x0, ARG_y0, ARG_x1, ARG_y1, ARG_x2, ARG_y2, ARG_c, ARG_fill_pos, ARG_f, ARG_fill };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_c, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_f, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_fill, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = false} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    bool fill = parsed[ARG_fill_pos].u_int || parsed[ARG_f].u_bool || parsed[ARG_fill].u_bool;
    gfx_area_t area = gfx_shapes_triangle(&self->canvas,
        parsed[ARG_x0].u_int, parsed[ARG_y0].u_int, parsed[ARG_x1].u_int, parsed[ARG_y1].u_int,
        parsed[ARG_x2].u_int, parsed[ARG_y2].u_int, parsed[ARG_c].u_int, fill);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_triangle_obj, 8, framebuf_triangle);

static mp_obj_t framebuf_gradient_rect(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_w, ARG_h, ARG_c1, ARG_c2_pos, ARG_vert_pos, ARG_c2, ARG_vertical };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_OBJ, {.u_obj = mp_const_none} },
        { MP_QSTR_, MP_ARG_BOOL, {.u_bool = true} },
        { MP_QSTR_c2, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = mp_const_none} },
        { MP_QSTR_vertical, MP_ARG_KW_ONLY | MP_ARG_BOOL, {.u_bool = true} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    mp_obj_t c2_obj = (n_args > 6) ? parsed[ARG_c2_pos].u_obj : parsed[ARG_c2].u_obj;
    int c2 = (c2_obj == mp_const_none) ? parsed[ARG_c1].u_int : mp_obj_get_int(c2_obj);
    int vertical = (n_args > 7) ? parsed[ARG_vert_pos].u_bool : parsed[ARG_vertical].u_bool;
    gfx_area_t area = gfx_shapes_gradient_rect(&self->canvas, parsed[ARG_x].u_int, parsed[ARG_y].u_int,
        parsed[ARG_w].u_int, parsed[ARG_h].u_int, parsed[ARG_c1].u_int, c2, vertical);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_gradient_rect_obj, 6, framebuf_gradient_rect);

static mp_obj_t framebuf_polygon(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_points, ARG_x, ARG_y, ARG_color, ARG_angle_pos, ARG_cx_pos, ARG_cy_pos, ARG_angle, ARG_center_x, ARG_center_y };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_OBJ, {.u_obj = MP_OBJ_NEW_SMALL_INT(0)} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_angle, MP_ARG_KW_ONLY | MP_ARG_OBJ, {.u_obj = MP_OBJ_NEW_SMALL_INT(0)} },
        { MP_QSTR_center_x, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_center_y, MP_ARG_KW_ONLY | MP_ARG_INT, {.u_int = 0} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    size_t len;
    mp_obj_t *items;
    mp_obj_get_array(parsed[ARG_points].u_obj, &len, &items);
    if (len < 3) {
        mp_raise_ValueError(MP_ERROR_TEXT("Polygon must have at least 3 points"));
    }
    int points[128];
    if (len > 64) {
        mp_raise_ValueError(NULL);
    }
    for (size_t i = 0; i < len; i++) {
        size_t plen;
        mp_obj_t *pitems;
        mp_obj_get_array(items[i], &plen, &pitems);
        if (plen != 2) {
            mp_raise_ValueError(NULL);
        }
        points[i * 2] = mp_obj_get_int(pitems[0]);
        points[i * 2 + 1] = mp_obj_get_int(pitems[1]);
    }
    mp_obj_t angle_obj = (n_args > 5) ? parsed[ARG_angle_pos].u_obj : parsed[ARG_angle].u_obj;
    int rotate = mp_obj_is_true(angle_obj);
    int angle_u = rotate ? gfxmp_rad_to_u(angle_obj) : 0;
    int cx = (n_args > 6) ? parsed[ARG_cx_pos].u_int : parsed[ARG_center_x].u_int;
    int cy = (n_args > 7) ? parsed[ARG_cy_pos].u_int : parsed[ARG_center_y].u_int;
    gfx_area_t area = gfx_shapes_polygon(&self->canvas, points, len, parsed[ARG_x].u_int,
        parsed[ARG_y].u_int, parsed[ARG_color].u_int, rotate, angle_u, cx, cy);
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_polygon_obj, 5, framebuf_polygon);

/* Shared textN helper: height fixed; accepts c=/scale=/inverted=/font_data=. */
static mp_obj_t framebuf_text_height(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args, int height) {
    enum { ARG_self, ARG_s, ARG_x, ARG_y, ARG_c, ARG_scale, ARG_inverted, ARG_font_data };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_c, MP_ARG_INT, {.u_int = 1} },
        /* Positional scale/inverted/font_data match Python FrameBuffer.textN */
        { MP_QSTR_scale, MP_ARG_INT, {.u_int = 1} },
        { MP_QSTR_inverted, MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_font_data, MP_ARG_OBJ, {.u_obj = mp_const_none} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    gfx_font_t font;
    if (parsed[ARG_font_data].u_obj != mp_const_none) {
        mp_buffer_info_t bufinfo;
        mp_get_buffer_raise(parsed[ARG_font_data].u_obj, &bufinfo, MP_BUFFER_READ);
        gfx_font_init_from_data(&font, bufinfo.buf, bufinfo.len, height);
    } else {
        gfx_font_init_default(&font, height);
    }
    gfx_area_t area = gfx_font_text(&self->canvas, &font, mp_obj_str_get_str(parsed[ARG_s].u_obj),
        parsed[ARG_x].u_int, parsed[ARG_y].u_int, parsed[ARG_c].u_int,
        parsed[ARG_scale].u_int, parsed[ARG_inverted].u_bool);
    if (font.owns_data) {
        gfx_font_deinit(&font);
    }
    return framebuf_area(self, &area);
}

static mp_obj_t framebuf_text(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_s, ARG_x, ARG_y, ARG_c, ARG_scale, ARG_inverted, ARG_font_data, ARG_height };
    GFX_ARG_TABLE mp_arg_t allowed_args[] = {
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_OBJ, {.u_obj = MP_OBJ_NULL} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_, MP_ARG_REQUIRED | MP_ARG_INT, {.u_int = 0} },
        { MP_QSTR_c, MP_ARG_INT, {.u_int = 1} },
        /* Positional optional args match Python FrameBuffer.text */
        { MP_QSTR_scale, MP_ARG_INT, {.u_int = 1} },
        { MP_QSTR_inverted, MP_ARG_BOOL, {.u_bool = false} },
        { MP_QSTR_font_data, MP_ARG_OBJ, {.u_obj = mp_const_none} },
        { MP_QSTR_height, MP_ARG_INT, {.u_int = 8} },
    };
    mp_arg_val_t parsed[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, parsed);
    mp_obj_framebuf_t *self = framebuf_from_obj(parsed[ARG_self].u_obj);
    mp_int_t height = parsed[ARG_height].u_int;
    gfx_font_t font;
    if (parsed[ARG_font_data].u_obj != mp_const_none) {
        mp_buffer_info_t bufinfo;
        mp_get_buffer_raise(parsed[ARG_font_data].u_obj, &bufinfo, MP_BUFFER_READ);
        gfx_font_init_from_data(&font, bufinfo.buf, bufinfo.len, height);
    } else {
        gfx_font_init_default(&font, height);
    }
    gfx_area_t area = gfx_font_text(&self->canvas, &font, mp_obj_str_get_str(parsed[ARG_s].u_obj),
        parsed[ARG_x].u_int, parsed[ARG_y].u_int, parsed[ARG_c].u_int,
        parsed[ARG_scale].u_int, parsed[ARG_inverted].u_bool);
    if (font.owns_data) {
        gfx_font_deinit(&font);
    }
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_text_obj, 4, framebuf_text);

static mp_obj_t framebuf_text8(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    return framebuf_text_height(n_args, args, kw_args, 8);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_text8_obj, 4, framebuf_text8);

static mp_obj_t framebuf_text14(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    return framebuf_text_height(n_args, args, kw_args, 14);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_text14_obj, 4, framebuf_text14);

static mp_obj_t framebuf_text16(size_t n_args, const mp_obj_t *args, mp_map_t *kw_args) {
    return framebuf_text_height(n_args, args, kw_args, 16);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(framebuf_text16_obj, 4, framebuf_text16);

static mp_obj_t framebuf_scroll(mp_obj_t self_in, mp_obj_t xstep_in, mp_obj_t ystep_in) {
    mp_obj_framebuf_t *self = framebuf_from_obj(self_in);
    gfx_fb_scroll(&self->fb, mp_obj_get_int(xstep_in), mp_obj_get_int(ystep_in));
    gfx_area_t area = { 0, 0, self->fb.width, self->fb.height };
    return framebuf_area(self, &area);
}
static MP_DEFINE_CONST_FUN_OBJ_3(framebuf_scroll_obj, framebuf_scroll);

static mp_obj_t framebuf_save(size_t n_args, const mp_obj_t *args) {
    mp_obj_framebuf_t *self = framebuf_from_obj(args[0]);
    return gfxmp_save_framebuffer(&self->fb, n_args >= 2 ? args[1] : MP_OBJ_NEW_QSTR(MP_QSTR_screenshot));
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(framebuf_save_obj, 1, 2, framebuf_save);

static void framebuf_attr(mp_obj_t self_in, qstr attr, mp_obj_t *dest) {
    mp_obj_framebuf_t *self = framebuf_from_obj(self_in);
    if (dest[0] == MP_OBJ_NULL) {
        if (attr == MP_QSTR_buffer) {
            dest[0] = self->buf_obj;
        } else if (attr == MP_QSTR_width) {
            dest[0] = mp_obj_new_int(self->fb.width);
        } else if (attr == MP_QSTR_height) {
            dest[0] = mp_obj_new_int(self->fb.height);
        } else if (attr == MP_QSTR_format) {
            dest[0] = mp_obj_new_int(self->fb.format);
        } else if (attr == MP_QSTR_color_depth) {
            dest[0] = mp_obj_new_int(gfx_fb_color_depth(self->fb.format));
        } else if (attr == MP_QSTR_areas) {
            dest[0] = mp_obj_new_bool(self->areas);
        } else {
            dest[1] = MP_OBJ_SENTINEL;
        }
    }
}

#if !MICROPY_ENABLE_DYNRUNTIME
static const mp_rom_map_elem_t framebuf_locals_dict_table[] = {
    { MP_ROM_QSTR(MP_QSTR_from_file), MP_ROM_PTR(&framebuf_from_file_obj) },
    { MP_ROM_QSTR(MP_QSTR_fill), MP_ROM_PTR(&framebuf_fill_obj) },
    { MP_ROM_QSTR(MP_QSTR_fill_rect), MP_ROM_PTR(&framebuf_fill_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_pixel), MP_ROM_PTR(&framebuf_pixel_obj) },
    { MP_ROM_QSTR(MP_QSTR_hline), MP_ROM_PTR(&framebuf_hline_obj) },
    { MP_ROM_QSTR(MP_QSTR_vline), MP_ROM_PTR(&framebuf_vline_obj) },
    { MP_ROM_QSTR(MP_QSTR_rect), MP_ROM_PTR(&framebuf_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_round_rect), MP_ROM_PTR(&framebuf_round_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_circle), MP_ROM_PTR(&framebuf_circle_obj) },
    { MP_ROM_QSTR(MP_QSTR_line), MP_ROM_PTR(&framebuf_line_obj) },
    { MP_ROM_QSTR(MP_QSTR_ellipse), MP_ROM_PTR(&framebuf_ellipse_obj) },
    { MP_ROM_QSTR(MP_QSTR_arc), MP_ROM_PTR(&framebuf_arc_obj) },
    { MP_ROM_QSTR(MP_QSTR_triangle), MP_ROM_PTR(&framebuf_triangle_obj) },
    { MP_ROM_QSTR(MP_QSTR_gradient_rect), MP_ROM_PTR(&framebuf_gradient_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_polygon), MP_ROM_PTR(&framebuf_polygon_obj) },
#if MICROPY_PY_ARRAY
    { MP_ROM_QSTR(MP_QSTR_poly), MP_ROM_PTR(&framebuf_poly_obj) },
#endif
    { MP_ROM_QSTR(MP_QSTR_blit), MP_ROM_PTR(&framebuf_blit_obj) },
    { MP_ROM_QSTR(MP_QSTR_blit_rect), MP_ROM_PTR(&framebuf_blit_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_blit_transparent), MP_ROM_PTR(&framebuf_blit_transparent_obj) },
    { MP_ROM_QSTR(MP_QSTR_blit_alpha), MP_ROM_PTR(&framebuf_blit_alpha_obj) },
    { MP_ROM_QSTR(MP_QSTR_blit_batch), MP_ROM_PTR(&framebuf_blit_batch_obj) },
    { MP_ROM_QSTR(MP_QSTR_blit_blend), MP_ROM_PTR(&framebuf_blit_blend_obj) },
    { MP_ROM_QSTR(MP_QSTR_text), MP_ROM_PTR(&framebuf_text_obj) },
    { MP_ROM_QSTR(MP_QSTR_text8), MP_ROM_PTR(&framebuf_text8_obj) },
    { MP_ROM_QSTR(MP_QSTR_text14), MP_ROM_PTR(&framebuf_text14_obj) },
    { MP_ROM_QSTR(MP_QSTR_text16), MP_ROM_PTR(&framebuf_text16_obj) },
    { MP_ROM_QSTR(MP_QSTR_scroll), MP_ROM_PTR(&framebuf_scroll_obj) },
    { MP_ROM_QSTR(MP_QSTR_save), MP_ROM_PTR(&framebuf_save_obj) },
};
static MP_DEFINE_CONST_DICT(framebuf_locals_dict, framebuf_locals_dict_table);

MP_DEFINE_CONST_OBJ_TYPE(
    mp_type_framebuf,
    MP_QSTR_FrameBuffer,
    MP_TYPE_FLAG_NONE,
    make_new, framebuf_make_new,
    attr, framebuf_attr,
    buffer, framebuf_get_buffer,
    locals_dict, &framebuf_locals_dict
);
#endif
