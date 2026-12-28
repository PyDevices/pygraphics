/*
 * graphics — CPython extension module.
 *
 * Full-parity binding surface matching the MicroPython/CircuitPython bindings
 * (gfx_module_mp.c / gfx_bindings_mp.c) and the pure-Python reference under
 * pure-Python lib/pygraphics. All shape/text/blit primitives share the same C
 * core (gfx_shapes/gfx_font/gfx_files/gfx_bmp565) as the MP bindings.
 *
 * SPDX-License-Identifier: MIT
 */

#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <structmember.h>
#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gfx_core.h"
#include "gfx_framebuffer.h"
#include "gfx_shapes.h"
#include "gfx_draw.h"
#include "gfx_font.h"
#include "gfx_capabilities.h"
#include "gfx_bmp565.h"
#include "gfx_files.h"

/* Degrees or radians to the 1/256-turn steps the sine table uses: the
 * pure-Python package's int(deg * (256 / 360)) and int(rad * 40.74366543152521),
 * in the same double arithmetic CPython uses. */
static int gfx_cpy_deg_to_u(double deg) {
    return (int)(deg * (256.0 / 360.0));
}

static int gfx_cpy_rad_to_u(double rad) {
    return (int)(rad * 40.74366543152521);
}

static PyTypeObject GfxAreaType;
static PyTypeObject GfxFrameBufferType;
static PyTypeObject GfxDrawType;
static PyTypeObject GfxFontType;
static PyTypeObject GfxBmp565Type;

/* ------------------------------------------------------------------------- */
/* Object structs (declared early so the canvas resolver can see them)       */
/* ------------------------------------------------------------------------- */

typedef struct {
    PyObject_HEAD
    PyObject *buf_obj;
    gfx_fb_t fb;
    gfx_canvas_t canvas;
    // Nonzero when made with areas=False: drawing calls return None, not a new Area.
    int no_areas;
} GfxFrameBufferObject;

typedef struct {
    PyObject_HEAD
    gfx_bmp565_t bmp;
    PyObject *buf_obj;
    PyObject *filename_obj;
    Py_buffer src_view;
    int has_src_view;
} GfxBmp565Object;

/* ------------------------------------------------------------------------- */
/* Area                                                                      */
/* ------------------------------------------------------------------------- */

typedef struct {
    PyObject_HEAD
    gfx_area_t area;
} GfxAreaObject;

static GfxAreaObject *area_check(PyObject *obj) {
    if (!PyObject_TypeCheck(obj, &GfxAreaType)) {
        PyErr_SetString(PyExc_TypeError, "Area required");
        return NULL;
    }
    return (GfxAreaObject *)obj;
}

static PyObject *area_from_gfx(const gfx_area_t *a) {
    GfxAreaObject *o = PyObject_New(GfxAreaObject, &GfxAreaType);
    if (!o) {
        return NULL;
    }
    o->area = *a;
    return (PyObject *)o;
}

/* blit reports "nothing drawn" as an empty area; the pure-Python implementation
 * returns None there, and callers treat the result as a dirty rectangle. */
static PyObject *area_or_none_from_gfx(const gfx_area_t *a) {
    if (a->w == 0 && a->h == 0) {
        Py_RETURN_NONE;
    }
    return area_from_gfx(a);
}

/* True when obj turns areas off: a FrameBuffer made with areas=False, or any
 * other canvas whose _areas attribute is false (as in the pure-Python
 * package). Drawing calls then return None instead of a new Area. */
static int areas_off(PyObject *obj) {
    if (obj == NULL) {
        return 0;
    }
    if (PyObject_TypeCheck(obj, &GfxFrameBufferType)) {
        return ((GfxFrameBufferObject *)obj)->no_areas;
    }
    PyObject *flag = PyObject_GetAttrString(obj, "_areas");
    if (flag == NULL) {
        PyErr_Clear();
        return 0;
    }
    int off = PyObject_IsTrue(flag) == 0;
    Py_DECREF(flag);
    PyErr_Clear();
    return off;
}

/* Return what a drawing call on canvas gives back, but surface any pending
 * Python error first (a Python duck-typed canvas callback may have raised
 * during the C drawing loop). */
#define RETURN_AREA_FOR(canvas, a) do { \
        if (PyErr_Occurred()) { return NULL; } \
        if (areas_off(canvas)) { Py_RETURN_NONE; } \
        return area_from_gfx(&(a)); \
} while (0)
#define RETURN_AREA_OR_NONE_FOR(canvas, a) do { \
        if (PyErr_Occurred()) { return NULL; } \
        if (areas_off(canvas)) { Py_RETURN_NONE; } \
        return area_or_none_from_gfx(&(a)); \
} while (0)

static int area_parse_sequence(PyObject *seq, gfx_area_t *out) {
    PyObject *fast = PySequence_Fast(seq, "expected sequence");
    if (!fast) {
        return -1;
    }
    Py_ssize_t len = PySequence_Fast_GET_SIZE(fast);
    if (len != 4) {
        Py_DECREF(fast);
        PyErr_SetString(PyExc_ValueError, "Invalid arguments");
        return -1;
    }
    PyObject **items = PySequence_Fast_ITEMS(fast);
    for (int i = 0; i < 4; ++i) {
        long v = PyLong_AsLong(items[i]);
        if (v == -1 && PyErr_Occurred()) {
            Py_DECREF(fast);
            return -1;
        }
        ((int32_t *)&out->x)[i] = (int32_t)v;
    }
    Py_DECREF(fast);
    return 0;
}

static PyObject *area_new(PyTypeObject *type, PyObject *args, PyObject *kwds) {
    (void)kwds;
    Py_ssize_t n = PyTuple_GET_SIZE(args);
    gfx_area_t a;
    if (n == 1) {
        if (area_parse_sequence(PyTuple_GET_ITEM(args, 0), &a) < 0) {
            return NULL;
        }
    } else if (n == 4) {
        for (int i = 0; i < 4; ++i) {
            long v = PyLong_AsLong(PyTuple_GET_ITEM(args, i));
            if (v == -1 && PyErr_Occurred()) {
                return NULL;
            }
            ((int32_t *)&a.x)[i] = (int32_t)v;
        }
    } else {
        PyErr_SetString(PyExc_ValueError, "Invalid arguments");
        return NULL;
    }
    GfxAreaObject *o = (GfxAreaObject *)type->tp_alloc(type, 0);
    if (!o) {
        return NULL;
    }
    o->area = a;
    return (PyObject *)o;
}

static void area_dealloc(GfxAreaObject *self) {
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *area_repr(GfxAreaObject *self) {
    return PyUnicode_FromFormat(
        "Area(%d, %d, %d, %d)",
        (int)self->area.x, (int)self->area.y, (int)self->area.w, (int)self->area.h);
}

static PyObject *area_str(GfxAreaObject *self) {
    return area_repr(self);
}

static PyObject *area_iter(GfxAreaObject *self) {
    PyObject *items[4] = {
        PyLong_FromLong(self->area.x),
        PyLong_FromLong(self->area.y),
        PyLong_FromLong(self->area.w),
        PyLong_FromLong(self->area.h),
    };
    for (int i = 0; i < 4; ++i) {
        if (!items[i]) {
            for (int j = 0; j < i; ++j) {
                Py_DECREF(items[j]);
            }
            return NULL;
        }
    }
    PyObject *t = PyTuple_Pack(4, items[0], items[1], items[2], items[3]);
    for (int i = 0; i < 4; ++i) {
        Py_DECREF(items[i]);
    }
    if (!t) {
        return NULL;
    }
    PyObject *it = PyObject_GetIter(t);
    Py_DECREF(t);
    return it;
}

static PyObject *area_richcompare(PyObject *self, PyObject *other, int op) {
    if (op != Py_EQ && op != Py_NE) {
        Py_RETURN_NOTIMPLEMENTED;
    }
    if (!PyObject_TypeCheck(other, &GfxAreaType)) {
        Py_RETURN_NOTIMPLEMENTED;
    }
    GfxAreaObject *a = (GfxAreaObject *)self;
    GfxAreaObject *b = (GfxAreaObject *)other;
    bool eq = a->area.x == b->area.x && a->area.y == b->area.y
        && a->area.w == b->area.w && a->area.h == b->area.h;
    if (op == Py_NE) {
        eq = !eq;
    }
    return PyBool_FromLong(eq);
}

static PyObject *area_add(PyObject *lhs, PyObject *rhs) {
    GfxAreaObject *a = area_check(lhs);
    GfxAreaObject *b = area_check(rhs);
    if (!a || !b) {
        return NULL;
    }
    gfx_area_t result = gfx_area_union(&a->area, &b->area);
    return area_from_gfx(&result);
}

/* nb_bool is inquiry: return 1/0/-1, not a PyObject*. Returning PyBool_*
 * (cast to inquiry) breaks on CPython 3.14+ (SystemError from bool/or). */
static int area_bool(GfxAreaObject *self) {
    return (self->area.w > 0 && self->area.h > 0) ? 1 : 0;
}

static PyObject *area_get_x(GfxAreaObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->area.x);
}
static PyObject *area_get_y(GfxAreaObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->area.y);
}
static PyObject *area_get_w(GfxAreaObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->area.w);
}
static PyObject *area_get_h(GfxAreaObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->area.h);
}

static PyGetSetDef area_getset[] = {
    {"x", (getter)area_get_x, NULL, NULL},
    {"y", (getter)area_get_y, NULL, NULL},
    {"w", (getter)area_get_w, NULL, NULL},
    {"h", (getter)area_get_h, NULL, NULL},
    {NULL},
};

static PyObject *area_contains(PyObject *self, PyObject *args) {
    GfxAreaObject *o = area_check(self);
    if (!o) {
        return NULL;
    }
    PyObject *arg1;
    PyObject *arg2 = NULL;
    if (!PyArg_ParseTuple(args, "O|O", &arg1, &arg2)) {
        return NULL;
    }
    int32_t px, py;
    if (arg2 == NULL && PyTuple_Check(arg1)) {
        PyObject *fast = PySequence_Fast(arg1, "expected tuple");
        if (!fast) {
            return NULL;
        }
        if (PySequence_Fast_GET_SIZE(fast) != 2) {
            Py_DECREF(fast);
            PyErr_SetString(PyExc_ValueError, "Invalid arguments");
            return NULL;
        }
        PyObject **items = PySequence_Fast_ITEMS(fast);
        long x = PyLong_AsLong(items[0]);
        long y = PyLong_AsLong(items[1]);
        Py_DECREF(fast);
        if ((x == -1 || y == -1) && PyErr_Occurred()) {
            return NULL;
        }
        px = (int32_t)x;
        py = (int32_t)y;
    } else if (arg2 != NULL) {
        long x = PyLong_AsLong(arg1);
        long y = PyLong_AsLong(arg2);
        if ((x == -1 || y == -1) && PyErr_Occurred()) {
            return NULL;
        }
        px = (int32_t)x;
        py = (int32_t)y;
    } else {
        PyErr_SetString(PyExc_TypeError, "Invalid arguments");
        return NULL;
    }
    return PyBool_FromLong(gfx_area_contains_point(&o->area, px, py));
}

static PyObject *area_contains_area(PyObject *self, PyObject *other) {
    GfxAreaObject *a = area_check(self);
    GfxAreaObject *b = area_check(other);
    if (!a || !b) {
        return NULL;
    }
    return PyBool_FromLong(gfx_area_contains_area(&a->area, &b->area));
}

static PyObject *area_intersects(PyObject *self, PyObject *other) {
    GfxAreaObject *a = area_check(self);
    GfxAreaObject *b = area_check(other);
    if (!a || !b) {
        return NULL;
    }
    return PyBool_FromLong(gfx_area_intersects(&a->area, &b->area));
}

static PyObject *area_touches_or_intersects(PyObject *self, PyObject *other) {
    GfxAreaObject *a = area_check(self);
    GfxAreaObject *b = area_check(other);
    if (!a || !b) {
        return NULL;
    }
    return PyBool_FromLong(gfx_area_touches_or_intersects(&a->area, &b->area));
}

static PyObject *area_shift(PyObject *self, PyObject *args) {
    GfxAreaObject *o = area_check(self);
    if (!o) {
        return NULL;
    }
    int dx = 0;
    int dy = 0;
    if (!PyArg_ParseTuple(args, "|ii", &dx, &dy)) {
        return NULL;
    }
    gfx_area_t result = gfx_area_shift(&o->area, dx, dy);
    return area_from_gfx(&result);
}

static PyObject *area_clip(PyObject *self, PyObject *other) {
    GfxAreaObject *a = area_check(self);
    GfxAreaObject *b = area_check(other);
    if (!a || !b) {
        return NULL;
    }
    gfx_area_t result = gfx_area_clip(&a->area, &b->area);
    return area_from_gfx(&result);
}

static PyObject *area_offset(PyObject *self, PyObject *args) {
    GfxAreaObject *o = area_check(self);
    if (!o) {
        return NULL;
    }
    int d1, d2, d3, d4;
    if (!PyArg_ParseTuple(args, "i|iii", &d1, &d2, &d3, &d4)) {
        return NULL;
    }
    if (PyTuple_GET_SIZE(args) < 2) {
        d2 = d1;
    }
    if (PyTuple_GET_SIZE(args) < 3) {
        d3 = d1;
    }
    if (PyTuple_GET_SIZE(args) < 4) {
        d4 = d2;
    }
    gfx_area_t result = gfx_area_offset(&o->area, d1, d2, d3, d4);
    return area_from_gfx(&result);
}

static PyObject *area_inset(PyObject *self, PyObject *args) {
    GfxAreaObject *o = area_check(self);
    if (!o) {
        return NULL;
    }
    int d1, d2, d3, d4;
    if (!PyArg_ParseTuple(args, "i|iii", &d1, &d2, &d3, &d4)) {
        return NULL;
    }
    if (PyTuple_GET_SIZE(args) < 2) {
        d2 = d1;
    }
    if (PyTuple_GET_SIZE(args) < 3) {
        d3 = d1;
    }
    if (PyTuple_GET_SIZE(args) < 4) {
        d4 = d2;
    }
    gfx_area_t result = gfx_area_inset(&o->area, d1, d2, d3, d4);
    return area_from_gfx(&result);
}

static PyMethodDef area_methods[] = {
    {"contains", area_contains, METH_VARARGS, NULL},
    {"contains_area", area_contains_area, METH_O, NULL},
    {"intersects", area_intersects, METH_O, NULL},
    {"touches_or_intersects", area_touches_or_intersects, METH_O, NULL},
    {"shift", area_shift, METH_VARARGS, NULL},
    {"clip", area_clip, METH_O, NULL},
    {"offset", area_offset, METH_VARARGS, NULL},
    {"inset", area_inset, METH_VARARGS, NULL},
    {NULL},
};

static PyNumberMethods area_as_number = {
    .nb_add = area_add,
    .nb_bool = (inquiry)area_bool,
};

static PyTypeObject GfxAreaType = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "pygraphics.Area",
    .tp_basicsize = sizeof(GfxAreaObject),
    .tp_dealloc = (destructor)area_dealloc,
    .tp_repr = (reprfunc)area_repr,
    .tp_str = (reprfunc)area_str,
    .tp_as_number = &area_as_number,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
    .tp_methods = area_methods,
    .tp_getset = area_getset,
    .tp_new = area_new,
    .tp_iter = (getiterfunc)area_iter,
    .tp_richcompare = area_richcompare,
    .tp_hash = PyObject_HashNotImplemented,
};

/* ------------------------------------------------------------------------- */
/* Duck-typed canvas resolution (native FrameBuffer, BMP565 buffer, Python)  */
/* ------------------------------------------------------------------------- */

typedef struct {
    PyObject *obj;
} cpy_py_canvas_ctx_t;

typedef struct {
    gfx_fb_t fb;
    cpy_py_canvas_ctx_t py;
    gfx_canvas_t canvas;
} cpy_canvas_slot_t;

static int cpy_py_has_method(PyObject *o, const char *name) {
    PyObject *a = PyObject_GetAttrString(o, name);
    if (!a) {
        PyErr_Clear();
        return 0;
    }
    int r = PyCallable_Check(a);
    Py_DECREF(a);
    return r;
}

static int cpy_py_attr_int(PyObject *o, const char *name, int *out) {
    PyObject *a = PyObject_GetAttrString(o, name);
    if (!a) {
        return -1;
    }
    long v = PyLong_AsLong(a);
    Py_DECREF(a);
    if (v == -1 && PyErr_Occurred()) {
        return -1;
    }
    *out = (int)v;
    return 0;
}

static int py_canvas_pixel(void *ctx, int x, int y, int c, int set) {
    cpy_py_canvas_ctx_t *pc = (cpy_py_canvas_ctx_t *)ctx;
    if (!set || PyErr_Occurred()) {
        return 0;
    }
    PyObject *r = PyObject_CallMethod(pc->obj, "pixel", "iii", x, y, c);
    Py_XDECREF(r);
    return 0;
}

static void py_canvas_fill_rect(void *ctx, int x, int y, int w, int h, int c) {
    cpy_py_canvas_ctx_t *pc = (cpy_py_canvas_ctx_t *)ctx;
    if (PyErr_Occurred()) {
        return;
    }
    if (cpy_py_has_method(pc->obj, "fill_rect")) {
        PyObject *r = PyObject_CallMethod(pc->obj, "fill_rect", "iiiii", x, y, w, h, c);
        Py_XDECREF(r);
        return;
    }
    for (int j = y; j < y + h; j++) {
        for (int i = x; i < x + w; i++) {
            py_canvas_pixel(ctx, i, j, c, 1);
        }
    }
}

static void py_canvas_hline(void *ctx, int x, int y, int w, int c) {
    cpy_py_canvas_ctx_t *pc = (cpy_py_canvas_ctx_t *)ctx;
    if (PyErr_Occurred()) {
        return;
    }
    if (cpy_py_has_method(pc->obj, "hline")) {
        PyObject *r = PyObject_CallMethod(pc->obj, "hline", "iiii", x, y, w, c);
        Py_XDECREF(r);
        return;
    }
    py_canvas_fill_rect(ctx, x, y, w, 1, c);
}

static void py_canvas_vline(void *ctx, int x, int y, int h, int c) {
    cpy_py_canvas_ctx_t *pc = (cpy_py_canvas_ctx_t *)ctx;
    if (PyErr_Occurred()) {
        return;
    }
    if (cpy_py_has_method(pc->obj, "vline")) {
        PyObject *r = PyObject_CallMethod(pc->obj, "vline", "iiii", x, y, h, c);
        Py_XDECREF(r);
        return;
    }
    py_canvas_fill_rect(ctx, x, y, 1, h, c);
}

/* A display driver's blit_rect takes the whole rectangle in one call, as the
 * pure-Python blit_rect does, rather than one pixel() call per pixel. */
static int py_canvas_blit_rect(void *ctx, const void *buf, int x, int y, int w, int h, int bpp) {
    cpy_py_canvas_ctx_t *pc = (cpy_py_canvas_ctx_t *)ctx;
    if (PyErr_Occurred()) {
        return 1;
    }
    Py_ssize_t len = (Py_ssize_t)w * (Py_ssize_t)h * (Py_ssize_t)bpp;
    PyObject *view = PyMemoryView_FromMemory((char *)buf, len, PyBUF_READ);
    if (!view) {
        return 1;
    }
    PyObject *r = PyObject_CallMethod(pc->obj, "blit_rect", "Oiiii", view, x, y, w, h);
    Py_DECREF(view);
    Py_XDECREF(r);
    return 1;
}

/* Resolve a drawing target into a gfx_canvas_t. slot must outlive the draw
 * call (its py ctx is referenced by canvas.ctx). Returns 0 on success. */
static int cpy_canvas_resolve(PyObject *target, cpy_canvas_slot_t *slot) {
    if (PyObject_TypeCheck(target, &GfxFrameBufferType)) {
        GfxFrameBufferObject *fb = (GfxFrameBufferObject *)target;
        slot->canvas = fb->canvas;
        return 0;
    }
    if (PyObject_TypeCheck(target, &GfxBmp565Type)) {
        GfxBmp565Object *b = (GfxBmp565Object *)target;
        if (!b->bmp.streamed && b->bmp.buffer) {
            slot->fb.buf = b->bmp.buffer;
            slot->fb.width = (uint16_t)b->bmp.width;
            slot->fb.height = (uint16_t)b->bmp.height;
            slot->fb.stride = (uint16_t)b->bmp.width;
            slot->fb.format = GFX_RGB565;
            gfx_fb_canvas_init(&slot->canvas, &slot->fb);
            return 0;
        }
    }
    if (cpy_py_has_method(target, "fill_rect") || cpy_py_has_method(target, "pixel")) {
        int w, h;
        if (cpy_py_attr_int(target, "width", &w) < 0 || cpy_py_attr_int(target, "height", &h) < 0) {
            return -1;
        }
        int format = GFX_RGB565;
        int fmt_attr;
        if (cpy_py_attr_int(target, "format", &fmt_attr) == 0) {
            format = fmt_attr;
        } else {
            PyErr_Clear();
        }
        slot->py.obj = target;
        slot->canvas.ctx = &slot->py;
        slot->canvas.width = w;
        slot->canvas.height = h;
        slot->canvas.format = format;
        slot->canvas.pixel = py_canvas_pixel;
        slot->canvas.hline = py_canvas_hline;
        slot->canvas.vline = py_canvas_vline;
        slot->canvas.fill_rect = py_canvas_fill_rect;
        slot->canvas.blit_rect = cpy_py_has_method(target, "blit_rect") ? py_canvas_blit_rect : NULL;
        return 0;
    }
    PyErr_SetString(PyExc_TypeError, "FrameBuffer or canvas required");
    return -1;
}

/* Read-only framebuffer source for blit (native FrameBuffer or (buf,w,h,fmt[,stride])). */
static int get_readonly_framebuffer(PyObject *arg, gfx_fb_t *fb_out, Py_buffer *view, int *have_view) {
    *have_view = 0;
    if (PyObject_TypeCheck(arg, &GfxFrameBufferType)) {
        *fb_out = ((GfxFrameBufferObject *)arg)->fb;
        return 0;
    }
    PyObject *fast = PySequence_Fast(arg, "expected FrameBuffer or sequence");
    if (!fast) {
        return -1;
    }
    Py_ssize_t len = PySequence_Fast_GET_SIZE(fast);
    if (len < 4 || len > 5) {
        Py_DECREF(fast);
        PyErr_SetString(PyExc_ValueError, "invalid framebuffer parameters");
        return -1;
    }
    PyObject **items = PySequence_Fast_ITEMS(fast);
    if (PyObject_GetBuffer(items[0], view, PyBUF_SIMPLE) < 0) {
        Py_DECREF(fast);
        return -1;
    }
    long width = PyLong_AsLong(items[1]);
    long height = PyLong_AsLong(items[2]);
    long format = PyLong_AsLong(items[3]);
    long stride = len >= 5 ? PyLong_AsLong(items[4]) : width;
    Py_DECREF(fast);
    if ((width == -1 || height == -1 || format == -1 || stride == -1) && PyErr_Occurred()) {
        PyBuffer_Release(view);
        return -1;
    }
    int stride_i = (int)stride;
    if (gfx_fb_validate_buffer(view->len, (int)width, (int)height, (int)format, &stride_i) < 0) {
        PyBuffer_Release(view);
        PyErr_SetString(PyExc_ValueError, "invalid framebuffer parameters");
        return -1;
    }
    fb_out->buf = view->buf;
    fb_out->width = (uint16_t)width;
    fb_out->height = (uint16_t)height;
    fb_out->stride = (uint16_t)stride_i;
    fb_out->format = (uint8_t)format;
    *have_view = 1;
    return 0;
}

/* Parse a sequence of (x, y) points into a flat int array (max 64 points). */
static int parse_points(PyObject *seq, int points[128], size_t *out_len) {
    PyObject *fast = PySequence_Fast(seq, "expected sequence of points");
    if (!fast) {
        return -1;
    }
    Py_ssize_t len = PySequence_Fast_GET_SIZE(fast);
    if (len < 3) {
        Py_DECREF(fast);
        PyErr_SetString(PyExc_ValueError, "Polygon must have at least 3 points");
        return -1;
    }
    if (len > 64) {
        Py_DECREF(fast);
        PyErr_SetString(PyExc_ValueError, "Polygon must have at most 64 points");
        return -1;
    }
    PyObject **items = PySequence_Fast_ITEMS(fast);
    for (Py_ssize_t i = 0; i < len; i++) {
        PyObject *pf = PySequence_Fast(items[i], "expected sequence of (x, y)");
        if (!pf) {
            Py_DECREF(fast);
            return -1;
        }
        if (PySequence_Fast_GET_SIZE(pf) != 2) {
            Py_DECREF(pf);
            Py_DECREF(fast);
            PyErr_SetString(PyExc_ValueError, "expected sequence of (x, y) points");
            return -1;
        }
        PyObject **pi = PySequence_Fast_ITEMS(pf);
        points[i * 2] = (int)PyLong_AsLong(pi[0]);
        points[i * 2 + 1] = (int)PyLong_AsLong(pi[1]);
        Py_DECREF(pf);
        if (PyErr_Occurred()) {
            Py_DECREF(fast);
            return -1;
        }
    }
    *out_len = (size_t)len;
    Py_DECREF(fast);
    return 0;
}

/* Draw text with the given canvas; font_data (buffer) optional, else default. */
static PyObject *do_text(PyObject *owner, const gfx_canvas_t *canvas, const char *s, int x, int y,
                         int c, int scale, int inverted, PyObject *font_data, int height) {
    gfx_font_t font;
    Py_buffer view;
    int have_view = 0;
    if (font_data && font_data != Py_None) {
        if (PyObject_GetBuffer(font_data, &view, PyBUF_SIMPLE) < 0) {
            return NULL;
        }
        gfx_font_init_from_data(&font, view.buf, (size_t)view.len, height);
        have_view = 1;
    } else {
        /* Only 8, 14, and 16 have embedded romfont data. gfx_font_init_default
         * silently falls back to 8 for anything else, which hides a typo; the
         * pure-Python selector raises instead. */
        if (height != 8 && height != 14 && height != 16) {
            PyErr_Format(PyExc_ValueError, "Unsupported font height: %d", height);
            return NULL;
        }
        gfx_font_init_default(&font, height);
    }
    gfx_area_t area = gfx_font_text(canvas, &font, s, x, y, c, scale, inverted);
    if (font.owns_data) {
        gfx_font_deinit(&font);
    }
    if (have_view) {
        PyBuffer_Release(&view);
    }
    RETURN_AREA_FOR(owner, area);
}

/* ------------------------------------------------------------------------- */
/* FrameBuffer                                                               */
/* ------------------------------------------------------------------------- */

static int framebuffer_init_from_buffer(PyObject *buf_obj, int width, int height, int format, int stride, GfxFrameBufferObject *o) {
    Py_buffer view;
    if (PyObject_GetBuffer(buf_obj, &view, PyBUF_WRITABLE) < 0) {
        return -1;
    }
    if (gfx_fb_validate_buffer(view.len, width, height, format, &stride) < 0) {
        PyBuffer_Release(&view);
        PyErr_SetString(PyExc_ValueError, "invalid framebuffer parameters");
        return -1;
    }
    Py_XDECREF(o->buf_obj);
    o->buf_obj = buf_obj;
    Py_INCREF(buf_obj);
    o->fb.buf = view.buf;
    o->fb.width = (uint16_t)width;
    o->fb.height = (uint16_t)height;
    o->fb.stride = (uint16_t)stride;
    o->fb.format = (uint8_t)format;
    PyBuffer_Release(&view);
    gfx_fb_canvas_init(&o->canvas, &o->fb);
    return 0;
}

static PyObject *framebuffer_new(PyTypeObject *type, PyObject *args, PyObject *kwds) {
    (void)args;
    (void)kwds;
    return type->tp_alloc(type, 0);
}

static void framebuffer_dealloc(GfxFrameBufferObject *self) {
    Py_XDECREF(self->buf_obj);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static int framebuffer_init(PyObject *obj, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"buffer", "width", "height", "format", "stride", "areas", NULL};
    PyObject *buf;
    int width, height, format, stride = -1, areas = 1;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiii|i$p", kwlist, &buf, &width, &height, &format, &stride, &areas)) {
        return -1;
    }
    ((GfxFrameBufferObject *)obj)->no_areas = !areas;
    if (stride < 0) {
        stride = width;
    }
    return framebuffer_init_from_buffer(buf, width, height, format, stride, (GfxFrameBufferObject *)obj);
}

static PyObject *framebuffer_from_image(gfx_image_fb_t *img) {
    int width = img->width;
    int height = img->height;
    int format = img->format;
    PyObject *buf = PyByteArray_FromStringAndSize((const char *)img->buffer, (Py_ssize_t)img->buffer_len);
    gfx_image_fb_free(img);
    if (!buf) {
        return NULL;
    }
    GfxFrameBufferObject *fb = PyObject_New(GfxFrameBufferObject, &GfxFrameBufferType);
    if (!fb) {
        Py_DECREF(buf);
        return NULL;
    }
    fb->buf_obj = NULL;
    fb->no_areas = 0;
    if (framebuffer_init_from_buffer(buf, width, height, format, width, fb) < 0) {
        Py_DECREF(fb);
        Py_DECREF(buf);
        return NULL;
    }
    Py_DECREF(buf);
    return (PyObject *)fb;
}

static PyObject *framebuffer_fill(GfxFrameBufferObject *self, PyObject *args) {
    int col;
    if (!PyArg_ParseTuple(args, "i", &col)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_fill(&self->canvas, col);
    RETURN_AREA_FOR((PyObject *)self, result);
}

static PyObject *framebuffer_fill_rect(GfxFrameBufferObject *self, PyObject *args) {
    int x, y, w, h, col;
    if (!PyArg_ParseTuple(args, "iiiii", &x, &y, &w, &h, &col)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_fill_rect(&self->canvas, x, y, w, h, col);
    RETURN_AREA_FOR((PyObject *)self, result);
}

static PyObject *framebuffer_pixel(GfxFrameBufferObject *self, PyObject *args) {
    int x, y, col = 0;
    if (!PyArg_ParseTuple(args, "ii|i", &x, &y, &col)) {
        return NULL;
    }
    if (PyTuple_GET_SIZE(args) < 3) {
        if (0 <= x && x < self->fb.width && 0 <= y && y < self->fb.height) {
            return PyLong_FromUnsignedLong(gfx_fb_getpixel(&self->fb, (unsigned int)x, (unsigned int)y));
        }
        Py_RETURN_NONE;
    }
    if (0 <= x && x < self->fb.width && 0 <= y && y < self->fb.height) {
        gfx_area_t result = gfx_shapes_pixel(&self->canvas, x, y, col);
        RETURN_AREA_FOR((PyObject *)self, result);
    }
    Py_RETURN_NONE;
}

static PyObject *framebuffer_hline(GfxFrameBufferObject *self, PyObject *args) {
    int x, y, w, col;
    if (!PyArg_ParseTuple(args, "iiii", &x, &y, &w, &col)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_hline(&self->canvas, x, y, w, col);
    RETURN_AREA_FOR((PyObject *)self, result);
}

static PyObject *framebuffer_vline(GfxFrameBufferObject *self, PyObject *args) {
    int x, y, h, col;
    if (!PyArg_ParseTuple(args, "iiii", &x, &y, &h, &col)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_vline(&self->canvas, x, y, h, col);
    RETURN_AREA_FOR((PyObject *)self, result);
}

static PyObject *framebuffer_rect(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "w", "h", "c", "f", "fill", NULL};
    int x, y, w, h, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiii|pp", kwlist, &x, &y, &w, &h, &col, &f, &fill)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_rect(&self->canvas, x, y, w, h, col, f || fill);
    RETURN_AREA_FOR((PyObject *)self, result);
}

static PyObject *framebuffer_round_rect(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "w", "h", "r", "c", "f", "fill", NULL};
    int x, y, w, h, r, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiiii|pp", kwlist, &x, &y, &w, &h, &r, &col, &f, &fill)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_round_rect(&self->canvas, x, y, w, h, r, col, f || fill);
    RETURN_AREA_FOR((PyObject *)self, result);
}

static PyObject *framebuffer_circle(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "r", "c", "f", "fill", NULL};
    int x, y, r, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiii|pp", kwlist, &x, &y, &r, &col, &f, &fill)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_circle(&self->canvas, x, y, r, col, f || fill);
    RETURN_AREA_FOR((PyObject *)self, result);
}

static PyObject *framebuffer_line(GfxFrameBufferObject *self, PyObject *args) {
    int x1, y1, x2, y2, col;
    if (!PyArg_ParseTuple(args, "iiiii", &x1, &y1, &x2, &y2, &col)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_line(&self->canvas, x1, y1, x2, y2, col);
    RETURN_AREA_FOR((PyObject *)self, result);
}

static PyObject *framebuffer_ellipse(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "r1", "r2", "c", "f", "m", "fill", "w", "h", NULL};
    int cx, cy, rx, ry, col, f = 0, m = 0x0f, fill = 0;
    PyObject *w_ignored = NULL, *h_ignored = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiii|pipOO", kwlist,
            &cx, &cy, &rx, &ry, &col, &f, &m, &fill, &w_ignored, &h_ignored)) {
        return NULL;
    }
    gfx_area_t result = gfx_shapes_ellipse(&self->canvas, cx, cy, rx, ry, col, f || fill, m);
    RETURN_AREA_FOR((PyObject *)self, result);
}

/* Coordinate handling for poly(), matching _poly_xy_lists() in the pure-Python
 * reference: accept either a sequence of (x, y) pairs or a flat buffer/sequence
 * of alternating coordinates, and reject fewer than three vertices or a flat
 * sequence of odd length. The native build previously required the buffer
 * protocol, so a plain list of points raised TypeError and neither length rule
 * was enforced. */
typedef struct {
    Py_buffer view;
    int have_view;
    int16_t *owned;
    Py_ssize_t len;      /* bytes */
    Py_ssize_t itemsize;
    const char *format;
} cpy_poly_coords_t;

static void cpy_poly_coords_release(cpy_poly_coords_t *c) {
    if (c->have_view) {
        PyBuffer_Release(&c->view);
        c->have_view = 0;
    }
    if (c->owned) {
        PyMem_Free(c->owned);
        c->owned = NULL;
    }
}

static int cpy_poly_coords_is_point_list(PyObject *coords) {
    if (!PyList_Check(coords) && !PyTuple_Check(coords)) {
        return 0;
    }
    if (PySequence_Size(coords) <= 0) {
        return 0;
    }
    PyObject *first = PySequence_GetItem(coords, 0);
    if (!first) {
        PyErr_Clear();
        return 0;
    }
    int is_pair = PyList_Check(first) || PyTuple_Check(first);
    Py_DECREF(first);
    return is_pair;
}

static int cpy_poly_coords_get(PyObject *coords, cpy_poly_coords_t *out) {
    memset(out, 0, sizeof(*out));

    if (cpy_poly_coords_is_point_list(coords)) {
        Py_ssize_t n = PySequence_Size(coords);
        if (n < 3) {
            PyErr_SetString(PyExc_ValueError, "polygon must have at least 3 vertices");
            return -1;
        }
        out->owned = (int16_t *)PyMem_Malloc((size_t)n * 2 * sizeof(int16_t));
        if (!out->owned) {
            PyErr_NoMemory();
            return -1;
        }
        for (Py_ssize_t i = 0; i < n; i++) {
            PyObject *pt = PySequence_GetItem(coords, i);
            if (!pt) {
                cpy_poly_coords_release(out);
                return -1;
            }
            PyObject *px = PySequence_GetItem(pt, 0);
            PyObject *py = PySequence_GetItem(pt, 1);
            Py_DECREF(pt);
            if (!px || !py) {
                Py_XDECREF(px);
                Py_XDECREF(py);
                cpy_poly_coords_release(out);
                return -1;
            }
            long vx = PyLong_AsLong(px);
            long vy = PyLong_AsLong(py);
            Py_DECREF(px);
            Py_DECREF(py);
            if (PyErr_Occurred()) {
                cpy_poly_coords_release(out);
                return -1;
            }
            out->owned[i * 2] = (int16_t)vx;
            out->owned[i * 2 + 1] = (int16_t)vy;
        }
        out->len = n * 2 * (Py_ssize_t)sizeof(int16_t);
        out->itemsize = (Py_ssize_t)sizeof(int16_t);
        out->format = "h";
        return 0;
    }

    if (PyObject_GetBuffer(coords, &out->view, PyBUF_FORMAT) < 0) {
        return -1;
    }
    out->have_view = 1;
    Py_ssize_t itemsize = out->view.itemsize > 0 ? out->view.itemsize : 1;
    Py_ssize_t elems = out->view.len / itemsize;
    if (elems % 2 != 0) {
        cpy_poly_coords_release(out);
        PyErr_SetString(PyExc_ValueError, "coords must have an even number of elements");
        return -1;
    }
    if (elems / 2 < 3) {
        cpy_poly_coords_release(out);
        PyErr_SetString(PyExc_ValueError, "polygon must have at least 3 vertices");
        return -1;
    }
    out->len = out->view.len;
    out->itemsize = out->view.itemsize;
    out->format = out->view.format;
    return 0;
}

static const void *cpy_poly_coords_buf(const cpy_poly_coords_t *c) {
    return c->owned ? (const void *)c->owned : c->view.buf;
}

static PyObject *framebuffer_poly(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "coords", "c", "f", "fill", NULL};
    int x, y, col, f = 0, fill = 0;
    PyObject *coords;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiOi|pp", kwlist, &x, &y, &coords, &col, &f, &fill)) {
        return NULL;
    }
    cpy_poly_coords_t pc;
    if (cpy_poly_coords_get(coords, &pc) < 0) {
        return NULL;
    }
    int nomem = 0;
    gfx_area_t area = gfx_shapes_poly(
        &self->canvas, x, y, cpy_poly_coords_buf(&pc), (size_t)pc.len, (size_t)pc.itemsize, pc.format, col, f || fill, &nomem);
    cpy_poly_coords_release(&pc);
    if (nomem) {
        return PyErr_NoMemory();
    }
    RETURN_AREA_FOR((PyObject *)self, area);
}

static PyObject *framebuffer_arc(GfxFrameBufferObject *self, PyObject *args) {
    int x, y, r, col;
    double a0, a1;
    if (!PyArg_ParseTuple(args, "iiiddi", &x, &y, &r, &a0, &a1, &col)) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_arc(&self->canvas, x, y, r, gfx_cpy_deg_to_u(a0), gfx_cpy_deg_to_u(a1), col);
    RETURN_AREA_FOR((PyObject *)self, area);
}

static PyObject *framebuffer_triangle(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x0", "y0", "x1", "y1", "x2", "y2", "c", "f", "fill", NULL};
    int x0, y0, x1, y1, x2, y2, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiiiii|pp", kwlist,
            &x0, &y0, &x1, &y1, &x2, &y2, &col, &f, &fill)) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_triangle(&self->canvas, x0, y0, x1, y1, x2, y2, col, f || fill);
    RETURN_AREA_FOR((PyObject *)self, area);
}

static PyObject *framebuffer_gradient_rect(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "w", "h", "c1", "c2", "vertical", NULL};
    int x, y, w, h, c1, vertical = 1;
    PyObject *c2_obj = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiii|Op", kwlist, &x, &y, &w, &h, &c1, &c2_obj, &vertical)) {
        return NULL;
    }
    int c2 = c1;
    if (c2_obj && c2_obj != Py_None) {
        c2 = (int)PyLong_AsLong(c2_obj);
        if (c2 == -1 && PyErr_Occurred()) {
            return NULL;
        }
    }
    gfx_area_t area = gfx_shapes_gradient_rect(&self->canvas, x, y, w, h, c1, c2, vertical);
    RETURN_AREA_FOR((PyObject *)self, area);
}

static PyObject *framebuffer_polygon(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"points", "x", "y", "c", "angle", "center_x", "center_y", NULL};
    PyObject *points_seq;
    int x, y, col, cx = 0, cy = 0;
    double angle = 0.0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiii|dii", kwlist,
            &points_seq, &x, &y, &col, &angle, &cx, &cy)) {
        return NULL;
    }
    int points[128];
    size_t len;
    if (parse_points(points_seq, points, &len) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_polygon(&self->canvas, points, len, x, y, col, angle != 0.0, gfx_cpy_rad_to_u(angle), cx, cy);
    RETURN_AREA_FOR((PyObject *)self, area);
}

static PyObject *framebuffer_blit(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"source", "x", "y", "key", "palette", NULL};
    PyObject *source;
    int x, y, key = -1;
    PyObject *palette = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oii|iO", kwlist, &source, &x, &y, &key, &palette)) {
        return NULL;
    }
    gfx_fb_t source_fb;
    Py_buffer sview;
    int shave = 0;
    if (get_readonly_framebuffer(source, &source_fb, &sview, &shave) < 0) {
        return NULL;
    }
    const gfx_fb_t *pal = NULL;
    gfx_fb_t palette_fb;
    Py_buffer pview;
    int phave = 0;
    if (palette && palette != Py_None) {
        if (get_readonly_framebuffer(palette, &palette_fb, &pview, &phave) < 0) {
            if (shave) {
                PyBuffer_Release(&sview);
            }
            return NULL;
        }
        pal = &palette_fb;
    }
    gfx_area_t area = gfx_shapes_blit(&self->canvas, &source_fb, x, y, key, pal);
    if (shave) {
        PyBuffer_Release(&sview);
    }
    if (phave) {
        PyBuffer_Release(&pview);
    }
    RETURN_AREA_OR_NONE_FOR((PyObject *)self, area);
}

static PyObject *framebuffer_blit_rect(GfxFrameBufferObject *self, PyObject *args) {
    PyObject *buf;
    int x, y, w, h;
    if (!PyArg_ParseTuple(args, "Oiiii", &buf, &x, &y, &w, &h)) {
        return NULL;
    }
    Py_buffer view;
    if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
        return NULL;
    }
    int bpp = gfx_format_bytes_per_pixel(self->canvas.format);
    gfx_area_t area = gfx_shapes_blit_rect(&self->canvas, view.buf, x, y, w, h, bpp);
    PyBuffer_Release(&view);
    RETURN_AREA_FOR((PyObject *)self, area);
}

static PyObject *framebuffer_blit_transparent(GfxFrameBufferObject *self, PyObject *args) {
    PyObject *buf;
    int x, y, w, h, key;
    if (!PyArg_ParseTuple(args, "Oiiiii", &buf, &x, &y, &w, &h, &key)) {
        return NULL;
    }
    Py_buffer view;
    if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
        return NULL;
    }
    int bpp = gfx_format_bytes_per_pixel(self->canvas.format);
    gfx_area_t area = gfx_shapes_blit_transparent(&self->canvas, view.buf, x, y, w, h, key, bpp);
    PyBuffer_Release(&view);
    RETURN_AREA_FOR((PyObject *)self, area);
}

static PyObject *framebuffer_blit_alpha(GfxFrameBufferObject *self, PyObject *args) {
    PyObject *buf;
    int x, y, w, h, color;
    if (!PyArg_ParseTuple(args, "Oiiiii", &buf, &x, &y, &w, &h, &color)) {
        return NULL;
    }
    Py_buffer view;
    if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
        return NULL;
    }
    int rc = gfx_fb_blit_alpha(&self->fb, (const uint8_t *)view.buf, (size_t)view.len, x, y, w, h, color);
    PyBuffer_Release(&view);
    if (rc == GFX_ALPHA_BAD_FORMAT) {
        return PyErr_Format(PyExc_ValueError, "blit_alpha: unsupported format %s", gfx_format_name(self->fb.format));
    }
    if (rc == GFX_ALPHA_BAD_SIZE) {
        PyErr_SetString(PyExc_ValueError, "blit_alpha: negative width or height");
        return NULL;
    }
    if (rc == GFX_ALPHA_SHORT_BUFFER) {
        PyErr_SetString(PyExc_ValueError, "blit_alpha: buffer shorter than w*h");
        return NULL;
    }
    gfx_area_t area = gfx_area_from_rect(x, y, w, h);
    RETURN_AREA_FOR((PyObject *)self, area);
}

/* blit_blend: scale and angle come in as floats and leave as the integers the
 * pure-Python package computes with the same arithmetic. */
typedef struct {
    int scale_x_q, scale_y_q, angle_u, opacity;
} cpy_blend_args_t;

static int cpy_blend_scale_q(double s, int *out) {
    if (!(s >= -1024.0 && s <= 1024.0)) {
        return GFX_BLEND_TOO_LARGE;
    }
    *out = (int)(s * 65536.0);
    return GFX_BLEND_OK;
}

static int cpy_blend_params(double scale, PyObject *scale_y, double angle, int opacity, cpy_blend_args_t *out) {
    double sy = scale;
    if (scale_y != Py_None) {
        sy = PyFloat_AsDouble(scale_y);
        if (sy == -1.0 && PyErr_Occurred()) {
            return -100;
        }
    }
    if (cpy_blend_scale_q(scale, &out->scale_x_q) != GFX_BLEND_OK || cpy_blend_scale_q(sy, &out->scale_y_q) != GFX_BLEND_OK
        || !(angle >= -1.0e6 && angle <= 1.0e6)) {
        return GFX_BLEND_TOO_LARGE;
    }
    out->angle_u = (int)(angle * 65536.0 / 360.0);
    out->opacity = opacity;
    return GFX_BLEND_OK;
}

static PyObject *cpy_blend_error(int rc, int format) {
    switch (rc) {
        case GFX_BLEND_BAD_FORMAT:
            return PyErr_Format(PyExc_ValueError, "blit_blend: unsupported format %s", gfx_format_name(format));
        case GFX_BLEND_BAD_SIZE:
            PyErr_SetString(PyExc_ValueError, "blit_blend: negative width or height");
            break;
        case GFX_BLEND_SHORT_BUFFER:
            PyErr_SetString(PyExc_ValueError, "blit_blend: buffer shorter than w*h pixels");
            break;
        case GFX_BLEND_SHORT_ALPHA:
            PyErr_SetString(PyExc_ValueError, "blit_blend: alpha shorter than w*h");
            break;
        case GFX_BLEND_BAD_OPACITY:
            PyErr_SetString(PyExc_ValueError, "blit_blend: opacity must be 0 to 255");
            break;
        case GFX_BLEND_TOO_LARGE:
            PyErr_SetString(PyExc_ValueError, "blit_blend: size, scale or angle out of range");
            break;
        default:
            break;
    }
    return NULL;
}

static char *cpy_blend_kwlist[] = {"buf", "alpha", "x", "y", "w", "h", "scale", "scale_y", "angle", "opacity", NULL};

static PyObject *mod_scale_buffer(PyObject *self, PyObject *args) {
    (void)self;
    Py_buffer view;
    int w, h, new_w, new_h, bpp;
    if (!PyArg_ParseTuple(args, "y*iiiii", &view, &w, &h, &new_w, &new_h, &bpp)) {
        return NULL;
    }
    size_t out_len = 0;
    PyObject *out = NULL;
    const char *error = gfx_scale_check((size_t)view.len, w, h, new_w, new_h, bpp, &out_len);
    if (error != NULL) {
        PyErr_Format(PyExc_ValueError, "scale_buffer: %s", error);
    } else {
        out = PyByteArray_FromStringAndSize(NULL, (Py_ssize_t)out_len);
        if (out != NULL) {
            gfx_scale_nearest((const uint8_t *)view.buf, w, h, (uint8_t *)PyByteArray_AsString(out), new_w, new_h, bpp);
        }
    }
    PyBuffer_Release(&view);
    return out;
}

static PyObject *framebuffer_blit_blend(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    PyObject *buf, *alpha, *scale_y = Py_None;
    int x, y, w, h, opacity = 255;
    double scale = 1.0, angle = 0.0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "OOiiii|dOdi", cpy_blend_kwlist, &buf, &alpha, &x, &y, &w, &h,
            &scale, &scale_y, &angle, &opacity)) {
        return NULL;
    }
    cpy_blend_args_t p;
    int rc = cpy_blend_params(scale, scale_y, angle, opacity, &p);
    if (rc == -100) {
        return NULL;
    }
    Py_buffer view, aview;
    if (rc == GFX_BLEND_OK) {
        if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
            return NULL;
        }
        if (alpha != Py_None && PyObject_GetBuffer(alpha, &aview, PyBUF_SIMPLE) < 0) {
            PyBuffer_Release(&view);
            return NULL;
        }
        gfx_area_t area;
        rc = gfx_fb_blit_blend(&self->fb, (const uint8_t *)view.buf, (size_t)view.len,
            alpha == Py_None ? NULL : (const uint8_t *)aview.buf, alpha == Py_None ? 0 : (size_t)aview.len,
            x, y, w, h, p.scale_x_q, p.scale_y_q, p.angle_u, p.opacity, &area);
        PyBuffer_Release(&view);
        if (alpha != Py_None) {
            PyBuffer_Release(&aview);
        }
        if (rc == GFX_BLEND_OK) {
            RETURN_AREA_FOR((PyObject *)self, area);
        }
    }
    return cpy_blend_error(rc, self->fb.format);
}

static PyObject *framebuffer_blit_batch(GfxFrameBufferObject *self, PyObject *commands) {
    gfx_batch_t batch;
    batch.used = 0;
    if (!PyList_Check(commands) && !PyTuple_Check(commands)) {
        return PyErr_Format(PyExc_TypeError, "blit_batch: expected list or tuple");
    }
    PyObject *rows = PySequence_Tuple(commands);
    if (!rows) {
        return NULL;
    }
    for (Py_ssize_t i = 0; i < PyTuple_GET_SIZE(rows); ++i) {
        PyObject *item = PyTuple_GET_ITEM(rows, i);
        if (!PyList_Check(item) && !PyTuple_Check(item)) {
            Py_DECREF(rows);
            return PyErr_Format(PyExc_TypeError, "blit_batch: expected list or tuple");
        }
        PyObject *row = PySequence_Tuple(item);
        if (!row) {
            Py_DECREF(rows);
            return NULL;
        }
        PyObject *buf, *alpha;
        int x, y, w, h, opacity = 255;
        int rc = GFX_BLEND_OK;
        if (PyTuple_GET_SIZE(row) == 8) {
            int color, fill, overflow = 0;
            PyObject *kind;
            Py_buffer mask = {0};
            long op = 0;
            if (PyArg_ParseTuple(row, "OiiiiiiO", &kind, &x, &y, &w, &h, &color, &fill, &alpha)) {
                op = PyLong_AsLongAndOverflow(kind, &overflow);
                if (op == -1 && PyErr_Occurred()) {
                    /* not an integer: the TypeError stands */
                } else if (overflow || op < 1 || op > 4) {
                    PyErr_SetString(PyExc_ValueError, "blit_batch: invalid primitive or mask");
                } else if (op != 4 || PyObject_GetBuffer(alpha, &mask, PyBUF_SIMPLE) == 0) {
                    if (!gfx_shapes_command(&self->canvas, &self->fb, (int)op, x, y, w, h, color,
                            fill, mask.buf, (size_t)mask.len)) {
                        PyErr_SetString(PyExc_ValueError, "blit_batch: invalid primitive or mask");
                    }
                    if (op == 4) {
                        PyBuffer_Release(&mask);
                    }
                }
            }
        } else if (PyTuple_GET_SIZE(row) != 6 && PyTuple_GET_SIZE(row) != 7) {
            PyErr_SetString(PyExc_ValueError, "blit_batch: expected 6, 7 or 8 fields");
        } else if (PyArg_ParseTuple(row, "OOiiii|i", &buf, &alpha, &x, &y, &w, &h, &opacity)) {
            Py_buffer view, mask;
            if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) == 0) {
                if (alpha == Py_None || PyObject_GetBuffer(alpha, &mask, PyBUF_SIMPLE) == 0) {
                    rc = gfx_fb_blit_command(&batch, &self->fb, view.buf, view.len,
                        alpha == Py_None ? NULL : mask.buf, alpha == Py_None ? 0 : mask.len,
                        x, y, w, h, opacity);
                    if (alpha != Py_None) {
                        PyBuffer_Release(&mask);
                    }
                }
                PyBuffer_Release(&view);
            }
        }
        Py_DECREF(row);
        if (PyErr_Occurred() || rc != GFX_BLEND_OK) {
            Py_DECREF(rows);
            return rc == GFX_BLEND_OK ? NULL : cpy_blend_error(rc, self->fb.format);
        }
    }
    Py_DECREF(rows);
    Py_RETURN_NONE;
}

static PyObject *framebuffer_text_common(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds, int fixed_height) {
    static char *kwlist_h[] = {"s", "x", "y", "c", "scale", "inverted", "font_data", "height", NULL};
    static char *kwlist[] = {"s", "x", "y", "c", "scale", "inverted", "font_data", NULL};
    const char *s;
    int x, y, c = 1, scale = 1, inverted = 0, height = 8;
    PyObject *font_data = NULL;
    if (fixed_height < 0) {
        if (!PyArg_ParseTupleAndKeywords(args, kwds, "sii|iipOi", kwlist_h,
                &s, &x, &y, &c, &scale, &inverted, &font_data, &height)) {
            return NULL;
        }
    } else {
        height = fixed_height;
        if (!PyArg_ParseTupleAndKeywords(args, kwds, "sii|iipO", kwlist,
                &s, &x, &y, &c, &scale, &inverted, &font_data)) {
            return NULL;
        }
    }
    return do_text((PyObject *)self, &self->canvas, s, x, y, c, scale, inverted, font_data, height);
}

static PyObject *framebuffer_text(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    return framebuffer_text_common(self, args, kwds, -1);
}
static PyObject *framebuffer_text8(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    return framebuffer_text_common(self, args, kwds, 8);
}
static PyObject *framebuffer_text14(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    return framebuffer_text_common(self, args, kwds, 14);
}
static PyObject *framebuffer_text16(GfxFrameBufferObject *self, PyObject *args, PyObject *kwds) {
    return framebuffer_text_common(self, args, kwds, 16);
}

static PyObject *framebuffer_scroll(GfxFrameBufferObject *self, PyObject *args) {
    int xstep, ystep;
    if (!PyArg_ParseTuple(args, "ii", &xstep, &ystep)) {
        return NULL;
    }
    gfx_fb_scroll(&self->fb, xstep, ystep);
    gfx_area_t area = {0, 0, self->fb.width, self->fb.height};
    RETURN_AREA_FOR((PyObject *)self, area);
}

/* Files, the way pngio, jpegio and svgio take them: a path is opened with
 * Python's own open(), a bytes-like object is used as it is, and anything else
 * is a binary stream, read or written. */

static PyObject *cpy_open(PyObject *path, const char *mode) {
    PyObject *open = PyDict_GetItemString(PyEval_GetBuiltins(), "open");
    if (open == NULL) {
        PyErr_SetString(PyExc_RuntimeError, "no open()");
        return NULL;
    }
    return PyObject_CallFunction(open, "Os", path, mode);
}

/* Close f if it isn't the caller's own object, keeping any error already set. */
static void cpy_close(PyObject *f, PyObject *caller) {
    if (f != caller) {
        PyObject *type, *value, *tb;
        PyErr_Fetch(&type, &value, &tb);
        PyObject *r = PyObject_CallMethod(f, "close", NULL);
        Py_XDECREF(r);
        if (type != NULL) {
            PyErr_Restore(type, value, tb);
        }
    }
    Py_DECREF(f);
}

/* A new reference to the source's bytes, or NULL with the error set. */
static PyObject *cpy_read_source(PyObject *source) {
    if (!PyUnicode_Check(source) && PyObject_CheckBuffer(source)) {
        Py_INCREF(source);
        return source;
    }
    PyObject *f = source;
    if (PyUnicode_Check(source)) {
        f = cpy_open(source, "rb");
        if (f == NULL) {
            return NULL;
        }
    } else {
        Py_INCREF(f);
    }
    PyObject *data = PyObject_CallMethod(f, "read", NULL);
    cpy_close(f, source);
    return data;
}

/* Write data to a path or a binary stream: 0, or -1 with the error set. */
static int cpy_write_target(PyObject *target, PyObject *data) {
    PyObject *f = target;
    if (PyUnicode_Check(target)) {
        f = cpy_open(target, "wb");
        if (f == NULL) {
            return -1;
        }
    } else {
        Py_INCREF(f);
    }
    PyObject *r = PyObject_CallMethod(f, "write", "O", data);
    Py_XDECREF(r);
    cpy_close(f, target);
    return r == NULL ? -1 : 0;
}

/* pngio (omnipython-desktop's, over Pillow): pygraphics has no PNG code of
 * its own. */
static PyObject *cpy_pngio(void) {
    PyObject *mod = PyImport_ImportModule("pngio");
    if (mod == NULL && PyErr_ExceptionMatches(PyExc_ImportError)) {
        PyErr_SetString(PyExc_ImportError,
            "PNG needs pngio: install omnipython-desktop and Pillow (pip install pillow)");
    }
    return mod;
}

static PyObject *framebuffer_from_png(PyObject *data) {
    PyObject *mod = cpy_pngio();
    if (mod == NULL) {
        return NULL;
    }
    PyObject *dec = PyObject_CallMethod(mod, "PngDecoder", NULL);
    Py_DECREF(mod);
    if (dec == NULL) {
        return NULL;
    }
    PyObject *fb = NULL, *buf = NULL, *wh = PyObject_CallMethod(dec, "open", "O", data);
    int w, h;
    if (wh != NULL && PyArg_ParseTuple(wh, "ii", &w, &h)) {
        buf = PyByteArray_FromStringAndSize(NULL, (Py_ssize_t)w * h * 2);
    }
    if (buf != NULL) {
        PyObject *r = PyObject_CallMethod(dec, "decode", "O", buf);
        if (r != NULL) {
            Py_DECREF(r);
            GfxFrameBufferObject *o = PyObject_New(GfxFrameBufferObject, &GfxFrameBufferType);
            if (o != NULL) {
                o->buf_obj = NULL;
                o->no_areas = 0;
                if (framebuffer_init_from_buffer(buf, w, h, GFX_RGB565, w, o) < 0) {
                    Py_DECREF(o);
                } else {
                    fb = (PyObject *)o;
                }
            }
        }
    }
    Py_XDECREF(buf);
    Py_XDECREF(wh);
    Py_DECREF(dec);
    return fb;
}

/* An image from a path, bytes or a stream: PBM, PGM, BMP, or for kind 0 PNG
 * too. kind is the magic a named loader wants ("P4", "P5", "BM"), or NULL. */
static PyObject *cpy_load(PyObject *source, const char *kind) {
    PyObject *data = cpy_read_source(source);
    if (data == NULL) {
        return NULL;
    }
    Py_buffer view;
    if (PyObject_GetBuffer(data, &view, PyBUF_SIMPLE) < 0) {
        Py_DECREF(data);
        return NULL;
    }
    const uint8_t *bytes = (const uint8_t *)view.buf;
    size_t len = (size_t)view.len;
    PyObject *out = NULL;
    gfx_image_info_t info;
    if (kind == NULL && gfx_image_is_png(bytes, len)) {
        PyBuffer_Release(&view);
        out = framebuffer_from_png(data);
        Py_DECREF(data);
        return out;
    }
    if (kind != NULL && len >= 2 && (bytes[0] != (uint8_t)kind[0] || bytes[1] != (uint8_t)kind[1])) {
        PyErr_SetString(PyExc_ValueError, "Unexpected image format");
    } else if (gfx_image_probe(bytes, len, &info) < 0) {
        PyErr_SetString(PyExc_ValueError, "Unsupported image");
    } else {
        gfx_image_fb_t img = {0};
        img.buffer = (uint8_t *)malloc(info.buffer_len ? info.buffer_len : 1);
        if (img.buffer == NULL) {
            PyErr_NoMemory();
        } else if (gfx_image_decode(bytes, len, &info, img.buffer, info.buffer_len) < 0) {
            free(img.buffer);
            PyErr_SetString(PyExc_ValueError, "Image decode failed");
        } else {
            img.buffer_len = info.buffer_len;
            img.width = info.width;
            img.height = info.height;
            img.format = info.format;
            img.owns_buffer = 1;
            out = framebuffer_from_image(&img);
        }
    }
    PyBuffer_Release(&view);
    Py_DECREF(data);
    return out;
}

/* fb's pixels as PNG bytes, encoded by pngio. */
static PyObject *cpy_png_bytes(const gfx_fb_t *fb) {
    if (!gfx_image_png_takes(fb->format)) {
        PyErr_SetString(PyExc_ValueError, "PNG save not supported for this framebuffer format");
        return NULL;
    }
    PyObject *mod = cpy_pngio();
    if (mod == NULL) {
        return NULL;
    }
    PyObject *rgb565 = PyObject_GetAttrString(mod, "RGB565");
    long pngio_rgb565 = rgb565 ? PyLong_AsLong(rgb565) : -1;
    Py_XDECREF(rgb565);
    if (pngio_rgb565 != GFX_RGB565) {
        if (!PyErr_Occurred() || PyErr_ExceptionMatches(PyExc_AttributeError)) {
            PyErr_SetString(PyExc_ImportError,
                "pngio is older than pygraphics: its formats aren't framebuf's numbers");
        }
        Py_DECREF(mod);
        return NULL;
    }
    PyObject *png = NULL, *enc = NULL, *src = NULL, *pos = NULL, *kw = NULL, *meth = NULL;
    enc = PyObject_CallMethod(mod, "PngEncoder", NULL);
    src = PyMemoryView_FromMemory((char *)fb->buf,
        (Py_ssize_t)gfx_image_pngio_len(fb->format, fb->width, fb->height), PyBUF_READ);
    if (enc && src) {
        meth = PyObject_GetAttrString(enc, "encode");
        pos = Py_BuildValue("(Oii)", src, (int)fb->width, (int)fb->height);
        kw = Py_BuildValue("{s:i}", "format", (int)fb->format);
        if (meth && pos && kw) {
            png = PyObject_Call(meth, pos, kw);
        }
    }
    Py_XDECREF(mod);
    Py_XDECREF(enc);
    Py_XDECREF(src);
    Py_XDECREF(meth);
    Py_XDECREF(pos);
    Py_XDECREF(kw);
    return png;
}

/* fb encoded as a save to `path` writes it (NULL: a stream). */
static PyObject *cpy_encode(const gfx_fb_t *fb, const char *path) {
    if (gfx_image_png_wanted(fb->format, path)) {
        return cpy_png_bytes(fb);
    }
    size_t enc_len, written = 0;
    if (gfx_image_encoded_size(fb, &enc_len, NULL) < 0) {
        PyErr_SetString(PyExc_ValueError, "Cannot encode this framebuffer format");
        return NULL;
    }
    PyObject *out = PyBytes_FromStringAndSize(NULL, (Py_ssize_t)enc_len);
    if (out == NULL) {
        return NULL;
    }
    if (gfx_image_encode(fb, (uint8_t *)PyBytes_AS_STRING(out), enc_len, &written) < 0) {
        Py_DECREF(out);
        PyErr_SetString(PyExc_ValueError, "Image encode failed");
        return NULL;
    }
    return out;
}

/* Save fb to a path, given the format's extension unless it has it (returns
 * the path written), or to a binary stream (returns None). NULL on failure,
 * with the error set. */
static PyObject *cpy_save(const gfx_fb_t *fb, PyObject *target) {
    if (!PyUnicode_Check(target)) {
        PyObject *data = cpy_encode(fb, NULL);
        if (data == NULL) {
            return NULL;
        }
        int rc = cpy_write_target(target, data);
        Py_DECREF(data);
        if (rc < 0) {
            return NULL;
        }
        Py_RETURN_NONE;
    }
    const char *path = PyUnicode_AsUTF8(target);
    if (path == NULL) {
        return NULL;
    }
    const char *ext = "png";
    size_t plen = strlen(path);
    int has_ext;
    if (gfx_image_png_wanted(fb->format, path)) {
        has_ext = gfx_image_png_named(path);
    } else {
        if (gfx_image_encoded_size(fb, NULL, &ext) < 0) {
            PyErr_SetString(PyExc_ValueError, "Cannot encode this framebuffer format");
            return NULL;
        }
        size_t elen = strlen(ext);
        has_ext = plen > elen + 1 && path[plen - elen - 1] == '.'
            && memcmp(path + plen - elen, ext, elen) == 0;
    }
    PyObject *named = has_ext ? (Py_INCREF(target), target) : PyUnicode_FromFormat("%s.%s", path, ext);
    if (named == NULL) {
        return NULL;
    }
    PyObject *data = cpy_encode(fb, PyUnicode_AsUTF8(named));
    if (data == NULL || cpy_write_target(named, data) < 0) {
        Py_XDECREF(data);
        Py_DECREF(named);
        return NULL;
    }
    Py_DECREF(data);
    return named;
}

static PyObject *framebuffer_save(GfxFrameBufferObject *self, PyObject *args) {
    PyObject *target = NULL;
    if (!PyArg_ParseTuple(args, "|O", &target)) {
        return NULL;
    }
    if (target == NULL) {
        target = PyUnicode_FromString("screenshot");
        if (target == NULL) {
            return NULL;
        }
        PyObject *out = cpy_save(&self->fb, target);
        Py_DECREF(target);
        return out;
    }
    return cpy_save(&self->fb, target);
}

static PyObject *framebuffer_from_file(PyObject *cls, PyObject *args) {
    (void)cls;
    PyObject *source;
    if (!PyArg_ParseTuple(args, "O", &source)) {
        return NULL;
    }
    return cpy_load(source, NULL);
}

static PyObject *framebuffer_get_width(GfxFrameBufferObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->fb.width);
}
static PyObject *framebuffer_get_height(GfxFrameBufferObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->fb.height);
}
static PyObject *framebuffer_get_buffer(GfxFrameBufferObject *self, void *closure) {
    (void)closure;
    Py_INCREF(self->buf_obj);
    return self->buf_obj;
}
static PyObject *framebuffer_get_format(GfxFrameBufferObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->fb.format);
}
static PyObject *framebuffer_get_color_depth(GfxFrameBufferObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(gfx_fb_color_depth(self->fb.format));
}

static PyObject *framebuffer_get_areas(GfxFrameBufferObject *self, void *closure) {
    (void)closure;
    return PyBool_FromLong(!self->no_areas);
}

static PyGetSetDef framebuffer_getset[] = {
    {"width", (getter)framebuffer_get_width, NULL, NULL},
    {"height", (getter)framebuffer_get_height, NULL, NULL},
    {"buffer", (getter)framebuffer_get_buffer, NULL, NULL},
    {"format", (getter)framebuffer_get_format, NULL, NULL},
    {"color_depth", (getter)framebuffer_get_color_depth, NULL, NULL},
    {"areas", (getter)framebuffer_get_areas, NULL, NULL},
    {NULL},
};

static PyMethodDef framebuffer_methods[] = {
    {"from_file", (PyCFunction)framebuffer_from_file, METH_VARARGS | METH_STATIC, NULL},
    {"fill", (PyCFunction)framebuffer_fill, METH_VARARGS, NULL},
    {"fill_rect", (PyCFunction)framebuffer_fill_rect, METH_VARARGS, NULL},
    {"pixel", (PyCFunction)framebuffer_pixel, METH_VARARGS, NULL},
    {"hline", (PyCFunction)framebuffer_hline, METH_VARARGS, NULL},
    {"vline", (PyCFunction)framebuffer_vline, METH_VARARGS, NULL},
    {"rect", (PyCFunction)framebuffer_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"round_rect", (PyCFunction)framebuffer_round_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"circle", (PyCFunction)framebuffer_circle, METH_VARARGS | METH_KEYWORDS, NULL},
    {"line", (PyCFunction)framebuffer_line, METH_VARARGS, NULL},
    {"ellipse", (PyCFunction)framebuffer_ellipse, METH_VARARGS | METH_KEYWORDS, NULL},
    {"poly", (PyCFunction)framebuffer_poly, METH_VARARGS | METH_KEYWORDS, NULL},
    {"arc", (PyCFunction)framebuffer_arc, METH_VARARGS, NULL},
    {"triangle", (PyCFunction)framebuffer_triangle, METH_VARARGS | METH_KEYWORDS, NULL},
    {"gradient_rect", (PyCFunction)framebuffer_gradient_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"polygon", (PyCFunction)framebuffer_polygon, METH_VARARGS | METH_KEYWORDS, NULL},
    {"blit", (PyCFunction)framebuffer_blit, METH_VARARGS | METH_KEYWORDS, NULL},
    {"blit_rect", (PyCFunction)framebuffer_blit_rect, METH_VARARGS, NULL},
    {"blit_transparent", (PyCFunction)framebuffer_blit_transparent, METH_VARARGS, NULL},
    {"blit_alpha", (PyCFunction)framebuffer_blit_alpha, METH_VARARGS, NULL},
    {"blit_batch", (PyCFunction)framebuffer_blit_batch, METH_O, NULL},
    {"blit_blend", (PyCFunction)framebuffer_blit_blend, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text", (PyCFunction)framebuffer_text, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text8", (PyCFunction)framebuffer_text8, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text14", (PyCFunction)framebuffer_text14, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text16", (PyCFunction)framebuffer_text16, METH_VARARGS | METH_KEYWORDS, NULL},
    {"scroll", (PyCFunction)framebuffer_scroll, METH_VARARGS, NULL},
    {"save", (PyCFunction)framebuffer_save, METH_VARARGS, NULL},
    {NULL},
};

static PyTypeObject GfxFrameBufferType = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "pygraphics.FrameBuffer",
    .tp_basicsize = sizeof(GfxFrameBufferObject),
    .tp_dealloc = (destructor)framebuffer_dealloc,
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_BASETYPE,
    .tp_methods = framebuffer_methods,
    .tp_getset = framebuffer_getset,
    .tp_init = (initproc)framebuffer_init,
    .tp_new = framebuffer_new,
};

/* ------------------------------------------------------------------------- */
/* Module-level capabilities                                                 */
/* ------------------------------------------------------------------------- */

static PyObject *mod_framebuf_backend(PyObject *self, PyObject *args) {
    (void)self;
    (void)args;
    return PyUnicode_FromString(gfx_framebuf_backend());
}

static PyObject *mod_implementation(PyObject *self, PyObject *args) {
    (void)self;
    (void)args;
    return PyUnicode_FromString(gfx_implementation());
}

static PyObject *mod_capabilities(PyObject *self, PyObject *args) {
    (void)self;
    (void)args;
    PyObject *caps = PyDict_New();
    if (!caps) {
        return NULL;
    }
    PyObject *formats = PyList_New(8);
    if (!formats) {
        Py_DECREF(caps);
        return NULL;
    }
    const char *names[] = {"MONO_VLSB", "MONO_HLSB", "MONO_HMSB", "RGB565", "GS2_HMSB", "GS4_HMSB", "GS8", "RGB888"};
    for (int i = 0; i < 8; i++) {
        PyList_SET_ITEM(formats, i, PyUnicode_FromString(names[i]));
    }
    PyDict_SetItemString(caps, "implementation", PyUnicode_FromString(gfx_implementation()));
    PyDict_SetItemString(caps, "framebuf", PyUnicode_FromString(gfx_framebuf_backend()));
    PyDict_SetItemString(caps, "formats", formats);
    Py_DECREF(formats);
    return caps;
}

/* ------------------------------------------------------------------------- */
/* Module-level drawing (duck-typed canvas)                                  */
/* ------------------------------------------------------------------------- */

static PyObject *mod_fill(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target;
    int col;
    if (!PyArg_ParseTuple(args, "Oi", &target, &col)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_fill(&slot.canvas, col);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_fill_rect(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target;
    int x, y, w, h, c;
    if (!PyArg_ParseTuple(args, "Oiiiii", &target, &x, &y, &w, &h, &c)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_fill_rect(&slot.canvas, x, y, w, h, c);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_pixel(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target;
    int x, y, c;
    if (!PyArg_ParseTuple(args, "Oiii", &target, &x, &y, &c)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_pixel(&slot.canvas, x, y, c);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_hline(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target;
    int x, y, w, c;
    if (!PyArg_ParseTuple(args, "Oiiii", &target, &x, &y, &w, &c)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_hline(&slot.canvas, x, y, w, c);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_vline(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target;
    int x, y, h, c;
    if (!PyArg_ParseTuple(args, "Oiiii", &target, &x, &y, &h, &c)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_vline(&slot.canvas, x, y, h, c);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_line(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target;
    int x1, y1, x2, y2, col;
    if (!PyArg_ParseTuple(args, "Oiiiii", &target, &x1, &y1, &x2, &y2, &col)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_line(&slot.canvas, x1, y1, x2, y2, col);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_rect(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "x", "y", "w", "h", "c", "f", "fill", NULL};
    PyObject *target;
    int x, y, w, h, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiiiii|pp", kwlist, &target, &x, &y, &w, &h, &col, &f, &fill)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_rect(&slot.canvas, x, y, w, h, col, f || fill);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_round_rect(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "x", "y", "w", "h", "r", "c", "f", "fill", NULL};
    PyObject *target;
    int x, y, w, h, r, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiiiiii|pp", kwlist, &target, &x, &y, &w, &h, &r, &col, &f, &fill)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_round_rect(&slot.canvas, x, y, w, h, r, col, f || fill);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_circle(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "x", "y", "r", "c", "f", "fill", NULL};
    PyObject *target;
    int x, y, r, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiiii|pp", kwlist, &target, &x, &y, &r, &col, &f, &fill)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_circle(&slot.canvas, x, y, r, col, f || fill);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_ellipse(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "x", "y", "r1", "r2", "c", "f", "m", "fill", "w", "h", NULL};
    PyObject *target;
    int cx, cy, rx, ry, col, f = 0, m = 0x0f, fill = 0;
    PyObject *w_ignored = NULL, *h_ignored = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiiiii|pipOO", kwlist,
            &target, &cx, &cy, &rx, &ry, &col, &f, &m, &fill, &w_ignored, &h_ignored)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_ellipse(&slot.canvas, cx, cy, rx, ry, col, f || fill, m);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_arc(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target;
    int x, y, r, col;
    double a0, a1;
    if (!PyArg_ParseTuple(args, "Oiiiddi", &target, &x, &y, &r, &a0, &a1, &col)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_arc(&slot.canvas, x, y, r, gfx_cpy_deg_to_u(a0), gfx_cpy_deg_to_u(a1), col);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_triangle(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "x0", "y0", "x1", "y1", "x2", "y2", "c", "f", "fill", NULL};
    PyObject *target;
    int x0, y0, x1, y1, x2, y2, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiiiiiii|pp", kwlist,
            &target, &x0, &y0, &x1, &y1, &x2, &y2, &col, &f, &fill)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_triangle(&slot.canvas, x0, y0, x1, y1, x2, y2, col, f || fill);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_gradient_rect(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "x", "y", "w", "h", "c1", "c2", "vertical", NULL};
    PyObject *target;
    int x, y, w, h, c1, vertical = 1;
    PyObject *c2_obj = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiiiii|Op", kwlist,
            &target, &x, &y, &w, &h, &c1, &c2_obj, &vertical)) {
        return NULL;
    }
    int c2 = c1;
    if (c2_obj && c2_obj != Py_None) {
        c2 = (int)PyLong_AsLong(c2_obj);
        if (c2 == -1 && PyErr_Occurred()) {
            return NULL;
        }
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_gradient_rect(&slot.canvas, x, y, w, h, c1, c2, vertical);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_poly(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "x", "y", "coords", "c", "f", "fill", NULL};
    PyObject *target, *coords;
    int x, y, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "OiiOi|pp", kwlist, &target, &x, &y, &coords, &col, &f, &fill)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    cpy_poly_coords_t pc;
    if (cpy_poly_coords_get(coords, &pc) < 0) {
        return NULL;
    }
    int nomem = 0;
    gfx_area_t area = gfx_shapes_poly(
        &slot.canvas, x, y, cpy_poly_coords_buf(&pc), (size_t)pc.len, (size_t)pc.itemsize, pc.format, col, f || fill, &nomem);
    cpy_poly_coords_release(&pc);
    if (nomem) {
        return PyErr_NoMemory();
    }
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_polygon(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "points", "x", "y", "c", "angle", "center_x", "center_y", NULL};
    PyObject *target, *points_seq;
    int x, y, col, cx = 0, cy = 0;
    double angle = 0.0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "OOiii|dii", kwlist,
            &target, &points_seq, &x, &y, &col, &angle, &cx, &cy)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    int points[128];
    size_t len;
    if (parse_points(points_seq, points, &len) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_polygon(&slot.canvas, points, len, x, y, col, angle != 0.0, gfx_cpy_rad_to_u(angle), cx, cy);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_blit(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    static char *kwlist[] = {"canvas", "source", "x", "y", "key", "palette", NULL};
    PyObject *target, *source;
    int x, y, key = -1;
    PyObject *palette = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "OOii|iO", kwlist, &target, &source, &x, &y, &key, &palette)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    gfx_fb_t source_fb;
    Py_buffer sview;
    int shave = 0;
    if (get_readonly_framebuffer(source, &source_fb, &sview, &shave) < 0) {
        return NULL;
    }
    const gfx_fb_t *pal = NULL;
    gfx_fb_t palette_fb;
    Py_buffer pview;
    int phave = 0;
    if (palette && palette != Py_None) {
        if (get_readonly_framebuffer(palette, &palette_fb, &pview, &phave) < 0) {
            if (shave) {
                PyBuffer_Release(&sview);
            }
            return NULL;
        }
        pal = &palette_fb;
    }
    gfx_area_t area = gfx_shapes_blit(&slot.canvas, &source_fb, x, y, key, pal);
    if (shave) {
        PyBuffer_Release(&sview);
    }
    if (phave) {
        PyBuffer_Release(&pview);
    }
    if (PyErr_Occurred()) { return NULL; }
    RETURN_AREA_OR_NONE_FOR(target, area);
}

/* blit_blend(canvas, ...): hand the rest to the canvas's own method. */
static PyObject *mod_blit_blend(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    if (PyTuple_GET_SIZE(args) < 1) {
        PyErr_SetString(PyExc_TypeError, "canvas required");
        return NULL;
    }
    PyObject *method = PyObject_GetAttrString(PyTuple_GET_ITEM(args, 0), "blit_blend");
    if (!method) {
        PyErr_Clear();
        PyErr_SetString(PyExc_TypeError, "canvas required");
        return NULL;
    }
    PyObject *rest = PyTuple_GetSlice(args, 1, PyTuple_GET_SIZE(args));
    PyObject *r = rest ? PyObject_Call(method, rest, kwds) : NULL;
    Py_XDECREF(rest);
    Py_DECREF(method);
    return r;
}

static PyObject *mod_blit_rect(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target, *buf;
    int x, y, w, h;
    if (!PyArg_ParseTuple(args, "OOiiii", &target, &buf, &x, &y, &w, &h)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    Py_buffer view;
    if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
        return NULL;
    }
    int bpp = gfx_format_bytes_per_pixel(slot.canvas.format);
    gfx_area_t area = gfx_shapes_blit_rect(&slot.canvas, view.buf, x, y, w, h, bpp);
    PyBuffer_Release(&view);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_blit_transparent(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *target, *buf;
    int x, y, w, h, key;
    if (!PyArg_ParseTuple(args, "OOiiiii", &target, &buf, &x, &y, &w, &h, &key)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    Py_buffer view;
    if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
        return NULL;
    }
    int bpp = gfx_format_bytes_per_pixel(slot.canvas.format);
    gfx_area_t area = gfx_shapes_blit_transparent(&slot.canvas, view.buf, x, y, w, h, key, bpp);
    PyBuffer_Release(&view);
    RETURN_AREA_FOR(target, area);
}

static PyObject *mod_text_common(PyObject *args, PyObject *kwds, int fixed_height) {
    static char *kwlist_h[] = {"canvas", "s", "x", "y", "c", "scale", "inverted", "font_data", "height", NULL};
    static char *kwlist[] = {"canvas", "s", "x", "y", "c", "scale", "inverted", "font_data", NULL};
    PyObject *target;
    const char *s;
    int x, y, c = 1, scale = 1, inverted = 0, height = 8;
    PyObject *font_data = NULL;
    if (fixed_height < 0) {
        if (!PyArg_ParseTupleAndKeywords(args, kwds, "Osii|iipOi", kwlist_h,
                &target, &s, &x, &y, &c, &scale, &inverted, &font_data, &height)) {
            return NULL;
        }
    } else {
        height = fixed_height;
        if (!PyArg_ParseTupleAndKeywords(args, kwds, "Osii|iipO", kwlist,
                &target, &s, &x, &y, &c, &scale, &inverted, &font_data)) {
            return NULL;
        }
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(target, &slot) < 0) {
        return NULL;
    }
    return do_text(target, &slot.canvas, s, x, y, c, scale, inverted, font_data, height);
}

static PyObject *mod_text(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    return mod_text_common(args, kwds, -1);
}
static PyObject *mod_text8(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    return mod_text_common(args, kwds, 8);
}
static PyObject *mod_text14(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    return mod_text_common(args, kwds, 14);
}
static PyObject *mod_text16(PyObject *self, PyObject *args, PyObject *kwds) {
    (void)self;
    return mod_text_common(args, kwds, 16);
}

static PyObject *mod_load_image(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *source;
    if (!PyArg_ParseTuple(args, "O", &source)) {
        return NULL;
    }
    return cpy_load(source, NULL);
}

static PyObject *mod_bmp_to_framebuffer(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *source;
    if (!PyArg_ParseTuple(args, "O", &source)) {
        return NULL;
    }
    return cpy_load(source, "BM");
}

static PyObject *mod_pbm_to_framebuffer(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *source;
    if (!PyArg_ParseTuple(args, "O", &source)) {
        return NULL;
    }
    return cpy_load(source, "P4");
}

static PyObject *mod_pgm_to_framebuffer(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *source;
    if (!PyArg_ParseTuple(args, "O", &source)) {
        return NULL;
    }
    return cpy_load(source, "P5");
}

static PyObject *mod_save_image(PyObject *self, PyObject *args) {
    (void)self;
    PyObject *fb_obj, *target = NULL;
    if (!PyArg_ParseTuple(args, "O|O", &fb_obj, &target)) {
        return NULL;
    }
    if (!PyObject_TypeCheck(fb_obj, &GfxFrameBufferType)) {
        PyErr_SetString(PyExc_TypeError, "FrameBuffer required");
        return NULL;
    }
    GfxFrameBufferObject *fb = (GfxFrameBufferObject *)fb_obj;
    if (target == NULL) {
        target = PyUnicode_FromString("screenshot");
        if (target == NULL) {
            return NULL;
        }
        PyObject *out = cpy_save(&fb->fb, target);
        Py_DECREF(target);
        return out;
    }
    return cpy_save(&fb->fb, target);
}

/* ------------------------------------------------------------------------- */
/* Draw                                                                      */
/* ------------------------------------------------------------------------- */

typedef struct {
    PyObject_HEAD
    PyObject *canvas_obj;
    gfx_draw_t draw;
    cpy_canvas_slot_t slot;
} GfxDrawObject;

typedef struct {
    PyObject_HEAD
    PyObject *draw_obj;
    gfx_area_t area;
} GfxClipCtxObject;

static PyTypeObject GfxClipCtxType;

static PyObject *draw_new(PyTypeObject *type, PyObject *args, PyObject *kwds) {
    (void)kwds;
    PyObject *canvas;
    if (!PyArg_ParseTuple(args, "O", &canvas)) {
        return NULL;
    }
    GfxDrawObject *o = (GfxDrawObject *)type->tp_alloc(type, 0);
    if (!o) {
        return NULL;
    }
    o->canvas_obj = canvas;
    Py_INCREF(canvas);
    if (cpy_canvas_resolve(canvas, &o->slot) < 0) {
        Py_DECREF(o);
        return NULL;
    }
    gfx_draw_init(&o->draw, &o->slot.canvas);
    return (PyObject *)o;
}

static void draw_dealloc(GfxDrawObject *self) {
    Py_XDECREF(self->canvas_obj);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

/* Re-resolve the canvas each call (matches MP draw_target), rebinding the py
 * ctx pointer into the stable embedded slot. Returns NULL on failure. */
static const gfx_canvas_t *draw_target(GfxDrawObject *self) {
    if (cpy_canvas_resolve(self->canvas_obj, &self->slot) < 0) {
        return NULL;
    }
    self->draw.canvas = self->slot.canvas;
    return gfx_draw_target(&self->draw);
}

static PyObject *draw_fill(GfxDrawObject *self, PyObject *args) {
    int col;
    if (!PyArg_ParseTuple(args, "i", &col)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_fill(t, col);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_fill_rect(GfxDrawObject *self, PyObject *args) {
    int x, y, w, h, c;
    if (!PyArg_ParseTuple(args, "iiiii", &x, &y, &w, &h, &c)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_fill_rect(t, x, y, w, h, c);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_pixel(GfxDrawObject *self, PyObject *args) {
    int x, y, c;
    if (!PyArg_ParseTuple(args, "iii", &x, &y, &c)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_pixel(t, x, y, c);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_hline(GfxDrawObject *self, PyObject *args) {
    int x, y, w, c;
    if (!PyArg_ParseTuple(args, "iiii", &x, &y, &w, &c)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_hline(t, x, y, w, c);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_vline(GfxDrawObject *self, PyObject *args) {
    int x, y, h, c;
    if (!PyArg_ParseTuple(args, "iiii", &x, &y, &h, &c)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_vline(t, x, y, h, c);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_line(GfxDrawObject *self, PyObject *args) {
    int x1, y1, x2, y2, col;
    if (!PyArg_ParseTuple(args, "iiiii", &x1, &y1, &x2, &y2, &col)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_line(t, x1, y1, x2, y2, col);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_rect(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "w", "h", "c", "f", "fill", NULL};
    int x, y, w, h, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiii|pp", kwlist, &x, &y, &w, &h, &col, &f, &fill)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_rect(t, x, y, w, h, col, f || fill);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_round_rect(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "w", "h", "r", "c", "f", "fill", NULL};
    int x, y, w, h, r, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiiii|pp", kwlist, &x, &y, &w, &h, &r, &col, &f, &fill)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_round_rect(t, x, y, w, h, r, col, f || fill);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_circle(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "r", "c", "f", "fill", NULL};
    int x, y, r, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiii|pp", kwlist, &x, &y, &r, &col, &f, &fill)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_circle(t, x, y, r, col, f || fill);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_ellipse(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "r1", "r2", "c", "f", "m", "fill", "w", "h", NULL};
    int cx, cy, rx, ry, col, f = 0, m = 0x0f, fill = 0;
    PyObject *w_ignored = NULL, *h_ignored = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiii|pipOO", kwlist,
            &cx, &cy, &rx, &ry, &col, &f, &m, &fill, &w_ignored, &h_ignored)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_ellipse(t, cx, cy, rx, ry, col, f || fill, m);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_arc(GfxDrawObject *self, PyObject *args) {
    int x, y, r, col;
    double a0, a1;
    if (!PyArg_ParseTuple(args, "iiiddi", &x, &y, &r, &a0, &a1, &col)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_arc(t, x, y, r, gfx_cpy_deg_to_u(a0), gfx_cpy_deg_to_u(a1), col);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_triangle(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x0", "y0", "x1", "y1", "x2", "y2", "c", "f", "fill", NULL};
    int x0, y0, x1, y1, x2, y2, col, f = 0, fill = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiiiii|pp", kwlist,
            &x0, &y0, &x1, &y1, &x2, &y2, &col, &f, &fill)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_triangle(t, x0, y0, x1, y1, x2, y2, col, f || fill);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_gradient_rect(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "w", "h", "c1", "c2", "vertical", NULL};
    int x, y, w, h, c1, vertical = 1;
    PyObject *c2_obj = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiiii|Op", kwlist, &x, &y, &w, &h, &c1, &c2_obj, &vertical)) {
        return NULL;
    }
    int c2 = c1;
    if (c2_obj && c2_obj != Py_None) {
        c2 = (int)PyLong_AsLong(c2_obj);
        if (c2 == -1 && PyErr_Occurred()) {
            return NULL;
        }
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_gradient_rect(t, x, y, w, h, c1, c2, vertical);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_poly(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"x", "y", "coords", "c", "f", "fill", NULL};
    int x, y, col, f = 0, fill = 0;
    PyObject *coords;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "iiOi|pp", kwlist, &x, &y, &coords, &col, &f, &fill)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    cpy_poly_coords_t pc;
    if (cpy_poly_coords_get(coords, &pc) < 0) {
        return NULL;
    }
    int nomem = 0;
    gfx_area_t area = gfx_shapes_poly(t, x, y, cpy_poly_coords_buf(&pc), (size_t)pc.len, (size_t)pc.itemsize, pc.format, col, f || fill, &nomem);
    cpy_poly_coords_release(&pc);
    if (nomem) {
        return PyErr_NoMemory();
    }
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_polygon(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"points", "x", "y", "c", "angle", "center_x", "center_y", NULL};
    PyObject *points_seq;
    int x, y, col, cx = 0, cy = 0;
    double angle = 0.0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiii|dii", kwlist,
            &points_seq, &x, &y, &col, &angle, &cx, &cy)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    int points[128];
    size_t len;
    if (parse_points(points_seq, points, &len) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_shapes_polygon(t, points, len, x, y, col, angle != 0.0, gfx_cpy_rad_to_u(angle), cx, cy);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_blit(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"source", "x", "y", "key", "palette", NULL};
    PyObject *source;
    int x, y, key = -1;
    PyObject *palette = NULL;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oii|iO", kwlist, &source, &x, &y, &key, &palette)) {
        return NULL;
    }
    gfx_fb_t source_fb;
    Py_buffer sview;
    int shave = 0;
    if (get_readonly_framebuffer(source, &source_fb, &sview, &shave) < 0) {
        return NULL;
    }
    const gfx_fb_t *pal = NULL;
    gfx_fb_t palette_fb;
    Py_buffer pview;
    int phave = 0;
    if (palette && palette != Py_None) {
        if (get_readonly_framebuffer(palette, &palette_fb, &pview, &phave) < 0) {
            if (shave) {
                PyBuffer_Release(&sview);
            }
            return NULL;
        }
        pal = &palette_fb;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        if (shave) {
            PyBuffer_Release(&sview);
        }
        if (phave) {
            PyBuffer_Release(&pview);
        }
        return NULL;
    }
    gfx_area_t area = gfx_shapes_blit(t, &source_fb, x, y, key, pal);
    if (shave) {
        PyBuffer_Release(&sview);
    }
    if (phave) {
        PyBuffer_Release(&pview);
    }
    if (PyErr_Occurred()) { return NULL; }
    RETURN_AREA_OR_NONE_FOR(self->canvas_obj, area);
}

static PyObject *draw_blit_rect(GfxDrawObject *self, PyObject *args) {
    PyObject *buf;
    int x, y, w, h;
    if (!PyArg_ParseTuple(args, "Oiiii", &buf, &x, &y, &w, &h)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    Py_buffer view;
    if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
        return NULL;
    }
    int bpp = gfx_format_bytes_per_pixel(t->format);
    gfx_area_t area = gfx_shapes_blit_rect(t, view.buf, x, y, w, h, bpp);
    PyBuffer_Release(&view);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_blit_transparent(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"buf", "x", "y", "w", "h", "key", NULL};
    PyObject *buf;
    int x, y, w, h, key;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oiiiii", kwlist, &buf, &x, &y, &w, &h, &key)) {
        return NULL;
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    Py_buffer view;
    if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
        return NULL;
    }
    int bpp = gfx_format_bytes_per_pixel(t->format);
    gfx_area_t area = gfx_shapes_blit_transparent(t, view.buf, x, y, w, h, key, bpp);
    PyBuffer_Release(&view);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *draw_text_common(GfxDrawObject *self, PyObject *args, PyObject *kwds, int fixed_height) {
    static char *kwlist_h[] = {"s", "x", "y", "c", "scale", "inverted", "font_data", "height", NULL};
    static char *kwlist[] = {"s", "x", "y", "c", "scale", "inverted", "font_data", NULL};
    const char *s;
    int x, y, c = 1, scale = 1, inverted = 0, height = 8;
    PyObject *font_data = NULL;
    if (fixed_height < 0) {
        if (!PyArg_ParseTupleAndKeywords(args, kwds, "sii|iipOi", kwlist_h,
                &s, &x, &y, &c, &scale, &inverted, &font_data, &height)) {
            return NULL;
        }
    } else {
        height = fixed_height;
        if (!PyArg_ParseTupleAndKeywords(args, kwds, "sii|iipO", kwlist,
                &s, &x, &y, &c, &scale, &inverted, &font_data)) {
            return NULL;
        }
    }
    const gfx_canvas_t *t = draw_target(self);
    if (!t) {
        return NULL;
    }
    return do_text(self->canvas_obj, t, s, x, y, c, scale, inverted, font_data, height);
}

static PyObject *draw_text(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    return draw_text_common(self, args, kwds, -1);
}
static PyObject *draw_text8(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    return draw_text_common(self, args, kwds, 8);
}
static PyObject *draw_text14(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    return draw_text_common(self, args, kwds, 14);
}
static PyObject *draw_text16(GfxDrawObject *self, PyObject *args, PyObject *kwds) {
    return draw_text_common(self, args, kwds, 16);
}

static PyObject *draw_clip(GfxDrawObject *self, PyObject *args) {
    gfx_area_t area;
    Py_ssize_t n = PyTuple_GET_SIZE(args);
    if (n == 1 && PyObject_TypeCheck(PyTuple_GET_ITEM(args, 0), &GfxAreaType)) {
        area = ((GfxAreaObject *)PyTuple_GET_ITEM(args, 0))->area;
    } else if (n == 4) {
        int x, y, w, h;
        if (!PyArg_ParseTuple(args, "iiii", &x, &y, &w, &h)) {
            return NULL;
        }
        gfx_area_init(&area, x, y, w, h);
    } else {
        PyErr_SetString(PyExc_ValueError, "clip() requires x, y, w, h or an Area");
        return NULL;
    }
    GfxClipCtxObject *ctx = PyObject_New(GfxClipCtxObject, &GfxClipCtxType);
    if (!ctx) {
        return NULL;
    }
    ctx->draw_obj = (PyObject *)self;
    Py_INCREF(self);
    ctx->area = area;
    return (PyObject *)ctx;
}

static PyMethodDef draw_methods[] = {
    {"fill", (PyCFunction)draw_fill, METH_VARARGS, NULL},
    {"fill_rect", (PyCFunction)draw_fill_rect, METH_VARARGS, NULL},
    {"pixel", (PyCFunction)draw_pixel, METH_VARARGS, NULL},
    {"hline", (PyCFunction)draw_hline, METH_VARARGS, NULL},
    {"vline", (PyCFunction)draw_vline, METH_VARARGS, NULL},
    {"line", (PyCFunction)draw_line, METH_VARARGS, NULL},
    {"rect", (PyCFunction)draw_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"round_rect", (PyCFunction)draw_round_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"circle", (PyCFunction)draw_circle, METH_VARARGS | METH_KEYWORDS, NULL},
    {"ellipse", (PyCFunction)draw_ellipse, METH_VARARGS | METH_KEYWORDS, NULL},
    {"arc", (PyCFunction)draw_arc, METH_VARARGS, NULL},
    {"triangle", (PyCFunction)draw_triangle, METH_VARARGS | METH_KEYWORDS, NULL},
    {"gradient_rect", (PyCFunction)draw_gradient_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"poly", (PyCFunction)draw_poly, METH_VARARGS | METH_KEYWORDS, NULL},
    {"polygon", (PyCFunction)draw_polygon, METH_VARARGS | METH_KEYWORDS, NULL},
    {"blit", (PyCFunction)draw_blit, METH_VARARGS | METH_KEYWORDS, NULL},
    {"blit_rect", (PyCFunction)draw_blit_rect, METH_VARARGS, NULL},
    {"blit_transparent", (PyCFunction)draw_blit_transparent, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text", (PyCFunction)draw_text, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text8", (PyCFunction)draw_text8, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text14", (PyCFunction)draw_text14, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text16", (PyCFunction)draw_text16, METH_VARARGS | METH_KEYWORDS, NULL},
    {"clip", (PyCFunction)draw_clip, METH_VARARGS, NULL},
    {NULL},
};

/* The pure-Python Draw keeps the canvas it was constructed with as .canvas;
 * callers read it back. The native type exposed no such attribute. */
static PyObject *draw_get_canvas(GfxDrawObject *self, void *closure) {
    (void)closure;
    PyObject *obj = self->canvas_obj ? self->canvas_obj : Py_None;
    Py_INCREF(obj);
    return obj;
}

static PyGetSetDef draw_getset[] = {
    {"canvas", (getter)draw_get_canvas, NULL, "The canvas this Draw writes to.", NULL},
    {NULL}
};

static PyTypeObject GfxDrawType = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "pygraphics.Draw",
    .tp_basicsize = sizeof(GfxDrawObject),
    .tp_dealloc = (destructor)draw_dealloc,
    .tp_flags = Py_TPFLAGS_DEFAULT,
    .tp_methods = draw_methods,
    .tp_getset = draw_getset,
    .tp_new = draw_new,
};

/* ClipContext returned by Draw.clip() */
static PyObject *clipctx_new(PyTypeObject *type, PyObject *args, PyObject *kwds) {
    (void)kwds;
    PyObject *draw;
    PyObject *area_obj;
    if (!PyArg_ParseTuple(args, "OO", &draw, &area_obj)) {
        return NULL;
    }
    if (!PyObject_TypeCheck(draw, &GfxDrawType)) {
        PyErr_SetString(PyExc_TypeError, "Draw required");
        return NULL;
    }
    if (!PyObject_TypeCheck(area_obj, &GfxAreaType)) {
        PyErr_SetString(PyExc_TypeError, "Area required");
        return NULL;
    }
    GfxClipCtxObject *ctx = (GfxClipCtxObject *)type->tp_alloc(type, 0);
    if (!ctx) {
        return NULL;
    }
    ctx->draw_obj = draw;
    Py_INCREF(draw);
    ctx->area = ((GfxAreaObject *)area_obj)->area;
    return (PyObject *)ctx;
}

static PyObject *clipctx_enter(GfxClipCtxObject *self, PyObject *noargs) {
    (void)noargs;
    GfxDrawObject *d = (GfxDrawObject *)self->draw_obj;
    gfx_draw_push_clip(&d->draw, &self->area);
    gfx_area_t eff = gfx_draw_effective_clip(&d->draw);
    return area_from_gfx(&eff);
}

static PyObject *clipctx_exit(GfxClipCtxObject *self, PyObject *args) {
    (void)args;
    GfxDrawObject *d = (GfxDrawObject *)self->draw_obj;
    gfx_draw_pop_clip(&d->draw);
    Py_RETURN_FALSE;
}

static void clipctx_dealloc(GfxClipCtxObject *self) {
    Py_XDECREF(self->draw_obj);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyMethodDef clipctx_methods[] = {
    {"__enter__", (PyCFunction)clipctx_enter, METH_NOARGS, NULL},
    {"__exit__", (PyCFunction)clipctx_exit, METH_VARARGS, NULL},
    {NULL},
};

static PyTypeObject GfxClipCtxType = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "pygraphics.ClipContext",
    .tp_basicsize = sizeof(GfxClipCtxObject),
    .tp_dealloc = (destructor)clipctx_dealloc,
    .tp_flags = Py_TPFLAGS_DEFAULT,
    .tp_methods = clipctx_methods,
    .tp_new = clipctx_new,
};

/* ClippedCanvas — matches pygraphics._clip.ClippedCanvas */
typedef struct {
    PyObject_HEAD
    PyObject *canvas_obj;
    PyObject *clip_obj;
    gfx_area_t clip;
} GfxClippedCanvasObject;

static PyTypeObject GfxClippedCanvasType;

static int clipped_intersect_py(const gfx_area_t *clip, int x, int y, int w, int h, gfx_area_t *out) {
    if (w <= 0 || h <= 0) {
        return 0;
    }
    gfx_area_t rect = gfx_area_from_rect(x, y, w, h);
    *out = gfx_area_clip(&rect, clip);
    return out->w > 0 && out->h > 0;
}

static PyObject *clipped_canvas_new(PyTypeObject *type, PyObject *args, PyObject *kwds) {
    (void)kwds;
    PyObject *canvas;
    PyObject *clip_obj;
    if (!PyArg_ParseTuple(args, "OO", &canvas, &clip_obj)) {
        return NULL;
    }
    if (!PyObject_TypeCheck(clip_obj, &GfxAreaType)) {
        PyErr_SetString(PyExc_TypeError, "Area required");
        return NULL;
    }
    GfxClippedCanvasObject *o = (GfxClippedCanvasObject *)type->tp_alloc(type, 0);
    if (!o) {
        return NULL;
    }
    o->canvas_obj = canvas;
    Py_INCREF(canvas);
    o->clip_obj = clip_obj;
    Py_INCREF(clip_obj);
    o->clip = ((GfxAreaObject *)clip_obj)->area;
    return (PyObject *)o;
}

static void clipped_canvas_dealloc(GfxClippedCanvasObject *self) {
    Py_XDECREF(self->canvas_obj);
    Py_XDECREF(self->clip_obj);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *clipped_canvas_getattro(GfxClippedCanvasObject *self, PyObject *name) {
    PyObject *res = PyObject_GenericGetAttr((PyObject *)self, name);
    if (res != NULL || !PyErr_ExceptionMatches(PyExc_AttributeError)) {
        return res;
    }
    PyErr_Clear();
    return PyObject_GetAttr(self->canvas_obj, name);
}

static PyObject *clipped_get_width(GfxClippedCanvasObject *self, void *closure) {
    (void)closure;
    return PyObject_GetAttrString(self->canvas_obj, "width");
}

static PyObject *clipped_get_height(GfxClippedCanvasObject *self, void *closure) {
    (void)closure;
    return PyObject_GetAttrString(self->canvas_obj, "height");
}

static PyGetSetDef clipped_canvas_getset[] = {
    {"width", (getter)clipped_get_width, NULL, NULL, NULL},
    {"height", (getter)clipped_get_height, NULL, NULL, NULL},
    {NULL},
};

static PyObject *clipped_pixel(GfxClippedCanvasObject *self, PyObject *args) {
    int x, y, c;
    Py_ssize_t n = PyTuple_GET_SIZE(args);
    if (n == 2) {
        if (!PyArg_ParseTuple(args, "ii", &x, &y)) {
            return NULL;
        }
        if (!gfx_area_contains_point(&self->clip, x, y)) {
            Py_RETURN_NONE;
        }
        return PyObject_CallMethod(self->canvas_obj, "pixel", "ii", x, y);
    }
    if (!PyArg_ParseTuple(args, "iii", &x, &y, &c)) {
        return NULL;
    }
    if (!gfx_area_contains_point(&self->clip, x, y)) {
        Py_RETURN_NONE;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(self->canvas_obj, &slot) < 0) {
        return NULL;
    }
    gfx_clipped_canvas_t cc;
    gfx_clipped_canvas_init(&cc, &slot.canvas, &self->clip);
    gfx_area_t area = gfx_shapes_pixel(&cc.base, x, y, c);
    RETURN_AREA_FOR(self->canvas_obj, area);
}

static PyObject *clipped_fill_rect(GfxClippedCanvasObject *self, PyObject *args) {
    int x, y, w, h, c;
    if (!PyArg_ParseTuple(args, "iiiii", &x, &y, &w, &h, &c)) {
        return NULL;
    }
    gfx_area_t hit;
    if (!clipped_intersect_py(&self->clip, x, y, w, h, &hit)) {
        Py_RETURN_NONE;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(self->canvas_obj, &slot) < 0) {
        return NULL;
    }
    gfx_clipped_canvas_t cc;
    gfx_clipped_canvas_init(&cc, &slot.canvas, &self->clip);
    gfx_shapes_fill_rect(&cc.base, hit.x, hit.y, hit.w, hit.h, c);
    RETURN_AREA_FOR(self->canvas_obj, hit);
}

static PyObject *clipped_fill(GfxClippedCanvasObject *self, PyObject *args) {
    int c;
    if (!PyArg_ParseTuple(args, "i", &c)) {
        return NULL;
    }
    PyObject *a = Py_BuildValue("iiiii", self->clip.x, self->clip.y, self->clip.w, self->clip.h, c);
    if (!a) {
        return NULL;
    }
    PyObject *res = clipped_fill_rect(self, a);
    Py_DECREF(a);
    return res;
}

static PyObject *clipped_hline(GfxClippedCanvasObject *self, PyObject *args) {
    int x, y, w, c;
    if (!PyArg_ParseTuple(args, "iiii", &x, &y, &w, &c)) {
        return NULL;
    }
    PyObject *a = Py_BuildValue("iiiii", x, y, w, 1, c);
    if (!a) {
        return NULL;
    }
    PyObject *res = clipped_fill_rect(self, a);
    Py_DECREF(a);
    return res;
}

static PyObject *clipped_vline(GfxClippedCanvasObject *self, PyObject *args) {
    int x, y, h, c;
    if (!PyArg_ParseTuple(args, "iiii", &x, &y, &h, &c)) {
        return NULL;
    }
    PyObject *a = Py_BuildValue("iiiii", x, y, 1, h, c);
    if (!a) {
        return NULL;
    }
    PyObject *res = clipped_fill_rect(self, a);
    Py_DECREF(a);
    return res;
}

static PyObject *clipped_blit_rect(GfxClippedCanvasObject *self, PyObject *args) {
    Py_buffer view;
    int x, y, w, h;
    if (!PyArg_ParseTuple(args, "y*iiii", &view, &x, &y, &w, &h)) {
        return NULL;
    }
    gfx_area_t hit;
    if (!clipped_intersect_py(&self->clip, x, y, w, h, &hit)) {
        PyBuffer_Release(&view);
        Py_RETURN_NONE;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(self->canvas_obj, &slot) < 0) {
        PyBuffer_Release(&view);
        return NULL;
    }
    gfx_clipped_canvas_t cc;
    gfx_clipped_canvas_init(&cc, &slot.canvas, &self->clip);
    int bpp = gfx_format_bytes_per_pixel(cc.base.format);
    if (bpp <= 0) {
        bpp = 2;
    }
    int dx = hit.x - x;
    int dy = hit.y - y;
    if (dx || dy || hit.w != w || hit.h != h) {
        size_t row_bytes = (size_t)hit.w * (size_t)bpp;
        size_t out_len = row_bytes * (size_t)hit.h;
        uint8_t *out = (uint8_t *)PyMem_Malloc(out_len);
        if (!out) {
            PyBuffer_Release(&view);
            return PyErr_NoMemory();
        }
        const uint8_t *src = (const uint8_t *)view.buf;
        for (int row = 0; row < hit.h; row++) {
            size_t src_start = ((size_t)(dy + row) * (size_t)w + (size_t)dx) * (size_t)bpp;
            memcpy(out + (size_t)row * row_bytes, src + src_start, row_bytes);
        }
        gfx_shapes_blit_rect(&cc.base, out, hit.x, hit.y, hit.w, hit.h, bpp);
        PyMem_Free(out);
    } else {
        gfx_shapes_blit_rect(&cc.base, view.buf, hit.x, hit.y, hit.w, hit.h, bpp);
    }
    PyBuffer_Release(&view);
    RETURN_AREA_FOR(self->canvas_obj, hit);
}

static PyObject *clipped_blit_transparent(GfxClippedCanvasObject *self, PyObject *args) {
    Py_buffer view;
    int x, y, w, h, key;
    if (!PyArg_ParseTuple(args, "y*iiiii", &view, &x, &y, &w, &h, &key)) {
        return NULL;
    }
    gfx_area_t hit;
    if (!clipped_intersect_py(&self->clip, x, y, w, h, &hit)) {
        PyBuffer_Release(&view);
        Py_RETURN_NONE;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(self->canvas_obj, &slot) < 0) {
        PyBuffer_Release(&view);
        return NULL;
    }
    gfx_clipped_canvas_t cc;
    gfx_clipped_canvas_init(&cc, &slot.canvas, &self->clip);
    int bpp = gfx_format_bytes_per_pixel(cc.base.format);
    if (bpp <= 0) {
        bpp = 2;
    }
    int dx = hit.x - x;
    int dy = hit.y - y;
    if (dx || dy || hit.w != w || hit.h != h) {
        size_t row_bytes = (size_t)hit.w * (size_t)bpp;
        size_t out_len = row_bytes * (size_t)hit.h;
        uint8_t *out = (uint8_t *)PyMem_Malloc(out_len);
        if (!out) {
            PyBuffer_Release(&view);
            return PyErr_NoMemory();
        }
        const uint8_t *src = (const uint8_t *)view.buf;
        for (int row = 0; row < hit.h; row++) {
            size_t src_start = ((size_t)(dy + row) * (size_t)w + (size_t)dx) * (size_t)bpp;
            memcpy(out + (size_t)row * row_bytes, src + src_start, row_bytes);
        }
        gfx_shapes_blit_transparent(&cc.base, out, hit.x, hit.y, hit.w, hit.h, key, bpp);
        PyMem_Free(out);
    } else {
        gfx_shapes_blit_transparent(&cc.base, view.buf, hit.x, hit.y, hit.w, hit.h, key, bpp);
    }
    PyBuffer_Release(&view);
    RETURN_AREA_FOR(self->canvas_obj, hit);
}

/* Romfont text via clipped canvas — do not fall through to canvas.text. */
static PyObject *clipped_text_common(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds, int fixed_height) {
    static char *kwlist_h[] = {"s", "x", "y", "c", "scale", "inverted", "font_data", "height", NULL};
    static char *kwlist[] = {"s", "x", "y", "c", "scale", "inverted", "font_data", NULL};
    const char *s;
    int x, y, c = 1, scale = 1, inverted = 0, height = 8;
    PyObject *font_data = NULL;
    if (fixed_height < 0) {
        if (!PyArg_ParseTupleAndKeywords(args, kwds, "sii|iipOi", kwlist_h,
                &s, &x, &y, &c, &scale, &inverted, &font_data, &height)) {
            return NULL;
        }
    } else {
        height = fixed_height;
        if (!PyArg_ParseTupleAndKeywords(args, kwds, "sii|iipO", kwlist,
                &s, &x, &y, &c, &scale, &inverted, &font_data)) {
            return NULL;
        }
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(self->canvas_obj, &slot) < 0) {
        return NULL;
    }
    gfx_clipped_canvas_t cc;
    gfx_clipped_canvas_init(&cc, &slot.canvas, &self->clip);
    return do_text(self->canvas_obj, &cc.base, s, x, y, c, scale, inverted, font_data, height);
}

static PyObject *clipped_text(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds) {
    return clipped_text_common(self, args, kwds, -1);
}
static PyObject *clipped_text8(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds) {
    return clipped_text_common(self, args, kwds, 8);
}
static PyObject *clipped_text14(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds) {
    return clipped_text_common(self, args, kwds, 14);
}
static PyObject *clipped_text16(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds) {
    return clipped_text_common(self, args, kwds, 16);
}

/* A shape call on a ClippedCanvas is the module function with the
 * ClippedCanvas as its canvas: the module function resolves it as a canvas
 * whose pixel and fill_rect only reach the clip. */
static PyObject *clipped_via_module(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds, PyCFunctionWithKeywords fn) {
    Py_ssize_t n = PyTuple_GET_SIZE(args);
    PyObject *full = PyTuple_New(n + 1);
    if (!full) {
        return NULL;
    }
    Py_INCREF(self);
    PyTuple_SET_ITEM(full, 0, (PyObject *)self);
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *item = PyTuple_GET_ITEM(args, i);
        Py_INCREF(item);
        PyTuple_SET_ITEM(full, i + 1, item);
    }
    PyObject *res = fn(NULL, full, kwds);
    Py_DECREF(full);
    if (res && areas_off(self->canvas_obj)) {
        Py_DECREF(res);
        Py_RETURN_NONE;
    }
    return res;
}

#define CLIPPED_VIA_MODULE_KW(name) \
    static PyObject *clipped_##name(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds) { \
        return clipped_via_module(self, args, kwds, (PyCFunctionWithKeywords)mod_##name); \
    }
#define CLIPPED_VIA_MODULE(name) \
    static PyObject *clipped_##name(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds) { \
        (void)kwds; \
        return clipped_via_module(self, args, NULL, (PyCFunctionWithKeywords)(void (*)(void))mod_##name); \
    }

CLIPPED_VIA_MODULE_KW(rect)
CLIPPED_VIA_MODULE_KW(round_rect)
CLIPPED_VIA_MODULE_KW(circle)
CLIPPED_VIA_MODULE_KW(ellipse)
CLIPPED_VIA_MODULE_KW(triangle)
CLIPPED_VIA_MODULE_KW(gradient_rect)
CLIPPED_VIA_MODULE_KW(poly)
CLIPPED_VIA_MODULE_KW(polygon)
CLIPPED_VIA_MODULE_KW(blit)
CLIPPED_VIA_MODULE(line)
CLIPPED_VIA_MODULE(arc)

/* blit_alpha: crop the mask to the clip and let the canvas blend it. */
static PyObject *clipped_blit_alpha(GfxClippedCanvasObject *self, PyObject *args) {
    Py_buffer view;
    int x, y, w, h, color;
    if (!PyArg_ParseTuple(args, "y*iiiii", &view, &x, &y, &w, &h, &color)) {
        return NULL;
    }
    gfx_area_t hit;
    if (w < 0 || h < 0 || view.len < (Py_ssize_t)w * (Py_ssize_t)h) {
        PyBuffer_Release(&view);
        PyErr_SetString(PyExc_ValueError, w < 0 || h < 0 ? "blit_alpha: negative width or height" : "blit_alpha: buffer shorter than w*h");
        return NULL;
    }
    if (!clipped_intersect_py(&self->clip, x, y, w, h, &hit)) {
        PyBuffer_Release(&view);
        Py_RETURN_NONE;
    }
    size_t out_len = (size_t)hit.w * (size_t)hit.h;
    uint8_t *out = (uint8_t *)PyMem_Malloc(out_len);
    if (!out) {
        PyBuffer_Release(&view);
        return PyErr_NoMemory();
    }
    const uint8_t *src = (const uint8_t *)view.buf;
    for (int row = 0; row < hit.h; row++) {
        memcpy(out + (size_t)row * (size_t)hit.w,
            src + (size_t)(hit.y - y + row) * (size_t)w + (size_t)(hit.x - x), (size_t)hit.w);
    }
    PyBuffer_Release(&view);
    PyObject *mask = PyBytes_FromStringAndSize((const char *)out, (Py_ssize_t)out_len);
    PyMem_Free(out);
    if (!mask) {
        return NULL;
    }
    PyObject *r = PyObject_CallMethod(self->canvas_obj, "blit_alpha", "Oiiiii", mask, hit.x, hit.y, hit.w, hit.h, color);
    Py_DECREF(mask);
    if (!r) {
        return NULL;
    }
    Py_DECREF(r);
    RETURN_AREA_FOR(self->canvas_obj, hit);
}

/* blit_blend: when the transformed picture reaches past the clip, sample just
 * the part inside it into temporary buffers and let the canvas blend those. */
static PyObject *clipped_blit_blend(GfxClippedCanvasObject *self, PyObject *args, PyObject *kwds) {
    PyObject *buf, *alpha, *scale_y = Py_None;
    int x, y, w, h, opacity = 255;
    double scale = 1.0, angle = 0.0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "OOiiii|dOdi", cpy_blend_kwlist, &buf, &alpha, &x, &y, &w, &h,
            &scale, &scale_y, &angle, &opacity)) {
        return NULL;
    }
    cpy_blend_args_t p;
    int rc = cpy_blend_params(scale, scale_y, angle, opacity, &p);
    if (rc == -100) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(self->canvas_obj, &slot) < 0) {
        return NULL;
    }
    int format = slot.canvas.format;
    int bpp = gfx_format_bytes_per_pixel(format);
    gfx_blend_plan_t plan;
    if (rc == GFX_BLEND_OK) {
        if (format != GFX_RGB565 && format != GFX_RGB888 && format != GFX_GS8) {
            rc = GFX_BLEND_BAD_FORMAT;
        } else if (opacity < 0 || opacity > 255) {
            rc = GFX_BLEND_BAD_OPACITY;
        } else {
            rc = gfx_blend_plan(&plan, w, h, p.scale_x_q, p.scale_y_q, p.angle_u);
        }
    }
    if (rc != GFX_BLEND_OK) {
        return cpy_blend_error(rc, format);
    }
    Py_buffer view, aview;
    if (PyObject_GetBuffer(buf, &view, PyBUF_SIMPLE) < 0) {
        return NULL;
    }
    int have_alpha = alpha != Py_None;
    if (have_alpha && PyObject_GetBuffer(alpha, &aview, PyBUF_SIMPLE) < 0) {
        PyBuffer_Release(&view);
        return NULL;
    }
    int drew = 0; /* 1 once the canvas has drawn, -1 on an error */
    gfx_area_t hit = gfx_area_from_rect(0, 0, 0, 0);
    if ((size_t)view.len < (size_t)w * (size_t)h * (size_t)bpp) {
        cpy_blend_error(GFX_BLEND_SHORT_BUFFER, format);
        drew = -1;
    } else if (have_alpha && (size_t)aview.len < (size_t)w * (size_t)h) {
        cpy_blend_error(GFX_BLEND_SHORT_ALPHA, format);
        drew = -1;
    } else if (plan.bw > 0 && opacity > 0 && clipped_intersect_py(&self->clip, x, y, plan.bw, plan.bh, &hit)) {
        PyObject *r = NULL;
        if (hit.x == x && hit.y == y && hit.w == plan.bw && hit.h == plan.bh) {
            PyObject *method = PyObject_GetAttrString(self->canvas_obj, "blit_blend");
            if (method) {
                r = PyObject_Call(method, args, kwds);
                Py_DECREF(method);
            }
        } else {
            size_t n = (size_t)hit.w * (size_t)hit.h;
            uint8_t *tb = (uint8_t *)PyMem_Malloc(n * (size_t)bpp);
            uint8_t *ta = (uint8_t *)PyMem_Malloc(n);
            if (!tb || !ta) {
                PyErr_NoMemory();
            } else {
                gfx_blend_resample(&plan, (const uint8_t *)view.buf, bpp, have_alpha ? (const uint8_t *)aview.buf : NULL,
                    hit.x - x, hit.y - y, hit.w, hit.h, tb, ta);
                PyObject *tbuf = PyBytes_FromStringAndSize((const char *)tb, (Py_ssize_t)(n * (size_t)bpp));
                PyObject *talpha = PyBytes_FromStringAndSize((const char *)ta, (Py_ssize_t)n);
                if (tbuf && talpha) {
                    r = PyObject_CallMethod(self->canvas_obj, "blit_blend", "OOiiiidOdi", tbuf, talpha, hit.x, hit.y,
                        hit.w, hit.h, 1.0, Py_None, 0.0, opacity);
                }
                Py_XDECREF(tbuf);
                Py_XDECREF(talpha);
            }
            PyMem_Free(tb);
            PyMem_Free(ta);
        }
        if (r) {
            Py_DECREF(r);
            drew = 1;
        } else {
            drew = -1;
        }
    }
    PyBuffer_Release(&view);
    if (have_alpha) {
        PyBuffer_Release(&aview);
    }
    if (drew < 0) {
        return NULL;
    }
    if (drew == 0) {
        Py_RETURN_NONE;
    }
    RETURN_AREA_FOR(self->canvas_obj, hit);
}

/* Scroll only the clip's contents, not the whole canvas. */
static PyObject *clipped_scroll(GfxClippedCanvasObject *self, PyObject *args) {
    int xstep, ystep;
    if (!PyArg_ParseTuple(args, "ii", &xstep, &ystep)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(self->canvas_obj, &slot) < 0) {
        return NULL;
    }
    gfx_shapes_scroll_region(&slot.canvas, &self->clip, xstep, ystep);
    if (PyErr_Occurred()) {
        return NULL;
    }
    Py_RETURN_NONE;
}

static PyMethodDef clipped_canvas_methods[] = {
    {"scroll", (PyCFunction)clipped_scroll, METH_VARARGS, NULL},
    {"pixel", (PyCFunction)clipped_pixel, METH_VARARGS, NULL},
    {"fill", (PyCFunction)clipped_fill, METH_VARARGS, NULL},
    {"fill_rect", (PyCFunction)clipped_fill_rect, METH_VARARGS, NULL},
    {"hline", (PyCFunction)clipped_hline, METH_VARARGS, NULL},
    {"vline", (PyCFunction)clipped_vline, METH_VARARGS, NULL},
    {"blit_rect", (PyCFunction)clipped_blit_rect, METH_VARARGS, NULL},
    {"blit_transparent", (PyCFunction)clipped_blit_transparent, METH_VARARGS, NULL},
    {"blit_alpha", (PyCFunction)clipped_blit_alpha, METH_VARARGS, NULL},
    {"blit_blend", (PyCFunction)clipped_blit_blend, METH_VARARGS | METH_KEYWORDS, NULL},
    {"blit", (PyCFunction)clipped_blit, METH_VARARGS | METH_KEYWORDS, NULL},
    {"rect", (PyCFunction)clipped_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"round_rect", (PyCFunction)clipped_round_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"circle", (PyCFunction)clipped_circle, METH_VARARGS | METH_KEYWORDS, NULL},
    {"ellipse", (PyCFunction)clipped_ellipse, METH_VARARGS | METH_KEYWORDS, NULL},
    {"triangle", (PyCFunction)clipped_triangle, METH_VARARGS | METH_KEYWORDS, NULL},
    {"gradient_rect", (PyCFunction)clipped_gradient_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"poly", (PyCFunction)clipped_poly, METH_VARARGS | METH_KEYWORDS, NULL},
    {"polygon", (PyCFunction)clipped_polygon, METH_VARARGS | METH_KEYWORDS, NULL},
    {"line", (PyCFunction)clipped_line, METH_VARARGS | METH_KEYWORDS, NULL},
    {"arc", (PyCFunction)clipped_arc, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text", (PyCFunction)clipped_text, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text8", (PyCFunction)clipped_text8, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text14", (PyCFunction)clipped_text14, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text16", (PyCFunction)clipped_text16, METH_VARARGS | METH_KEYWORDS, NULL},
    {NULL},
};

static PyTypeObject GfxClippedCanvasType = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "pygraphics.ClippedCanvas",
    .tp_basicsize = sizeof(GfxClippedCanvasObject),
    .tp_dealloc = (destructor)clipped_canvas_dealloc,
    .tp_flags = Py_TPFLAGS_DEFAULT,
    .tp_methods = clipped_canvas_methods,
    .tp_getset = clipped_canvas_getset,
    .tp_getattro = (getattrofunc)clipped_canvas_getattro,
    .tp_new = clipped_canvas_new,
};

/* ------------------------------------------------------------------------- */
/* Font                                                                      */
/* ------------------------------------------------------------------------- */

typedef struct {
    PyObject_HEAD
    gfx_font_t font;
    PyObject *data_obj;
    PyObject *path_obj;
    Py_buffer data_view;
    int has_data_view;
} GfxFontObject;

static int parse_font_height_from_name(const char *path, int *height) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *x = strrchr(base, 'x');
    if (!x) {
        return -1;
    }
    *height = atoi(x + 1);
    return 0;
}

static PyObject *font_new(PyTypeObject *type, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"font_data", "height", "cached", NULL};
    PyObject *font_data = Py_None;
    int height = 0;
    int cached = 1;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|Oip", kwlist, &font_data, &height, &cached)) {
        return NULL;
    }
    (void)cached;
    GfxFontObject *o = (GfxFontObject *)type->tp_alloc(type, 0);
    if (!o) {
        return NULL;
    }
    o->data_obj = NULL;
    o->path_obj = NULL;
    o->has_data_view = 0;

    if (font_data == Py_None) {
        if (height == 0) {
            height = 8;
        }
        gfx_font_init_default(&o->font, height);
    } else if (PyUnicode_Check(font_data)) {
        const char *path = PyUnicode_AsUTF8(font_data);
        if (!path) {
            Py_DECREF(o);
            return NULL;
        }
        if (height == 0 && parse_font_height_from_name(path, &height) < 0) {
            Py_DECREF(o);
            PyErr_SetString(PyExc_ValueError, "Invalid font");
            return NULL;
        }
        if (height == 0) {
            height = 8;
        }
        FILE *f = fopen(path, "rb");
        if (!f) {
            Py_DECREF(o);
            PyErr_Format(PyExc_FileNotFoundError, "Could not find font file: %s", path);
            return NULL;
        }
        fseek(f, 0, SEEK_END);
        long flen = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *data = (uint8_t *)malloc((size_t)flen);
        if (!data || fread(data, 1, (size_t)flen, f) != (size_t)flen) {
            fclose(f);
            free(data);
            Py_DECREF(o);
            PyErr_SetString(PyExc_OSError, "Font read failed");
            return NULL;
        }
        fclose(f);
        o->font.data = data;
        o->font.data_len = (size_t)flen;
        o->font.height = height;
        o->font.width = 8;
        o->font.owns_data = 1;
        o->path_obj = font_data;
        Py_INCREF(font_data);
    } else {
        if (PyObject_GetBuffer(font_data, &o->data_view, PyBUF_SIMPLE) < 0) {
            Py_DECREF(o);
            return NULL;
        }
        o->has_data_view = 1;
        o->data_obj = font_data;
        Py_INCREF(font_data);
        if (height == 0) {
            /* Match Python: derive height from a full 256-glyph memoryview. */
            height = o->data_view.len ? (int)(o->data_view.len / 256) : 8;
            if (height == 0) {
                height = 8;
            }
        }
        gfx_font_init_from_data(&o->font, o->data_view.buf, (size_t)o->data_view.len, height);
    }
    return (PyObject *)o;
}

static void font_dealloc(GfxFontObject *self) {
    gfx_font_deinit(&self->font);
    if (self->has_data_view) {
        PyBuffer_Release(&self->data_view);
    }
    Py_XDECREF(self->data_obj);
    Py_XDECREF(self->path_obj);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *font_text(GfxFontObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"canvas", "s", "x", "y", "color", "scale", "inverted", NULL};
    PyObject *canvas;
    const char *s;
    int x, y, col, scale = 1, inverted = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Osiii|ip", kwlist, &canvas, &s, &x, &y, &col, &scale, &inverted)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(canvas, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_font_text(&slot.canvas, &self->font, s, x, y, col, scale, inverted);
    RETURN_AREA_FOR(canvas, area);
}

static PyObject *font_draw_char(GfxFontObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"char", "x", "y", "canvas", "color", "scale", "inverted", NULL};
    const char *ch;
    int x, y, col, scale = 1, inverted = 0;
    PyObject *canvas;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "siiOi|ip", kwlist, &ch, &x, &y, &canvas, &col, &scale, &inverted)) {
        return NULL;
    }
    cpy_canvas_slot_t slot;
    if (cpy_canvas_resolve(canvas, &slot) < 0) {
        return NULL;
    }
    gfx_area_t area = gfx_font_draw_char(&slot.canvas, &self->font, (unsigned char)ch[0], x, y, col, scale, inverted);
    RETURN_AREA_FOR(canvas, area);
}

static PyObject *font_text_width(GfxFontObject *self, PyObject *args, PyObject *kwds) {
    static char *kwlist[] = {"text", "scale", NULL};
    const char *text;
    int scale = 1;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "s|i", kwlist, &text, &scale)) {
        return NULL;
    }
    return PyLong_FromLong(gfx_font_text_width(&self->font, text, scale));
}

static PyObject *font_deinit(GfxFontObject *self, PyObject *noargs) {
    (void)noargs;
    gfx_font_deinit(&self->font);
    if (self->has_data_view) {
        PyBuffer_Release(&self->data_view);
        self->has_data_view = 0;
    }
    Py_CLEAR(self->data_obj);
    Py_CLEAR(self->path_obj);
    Py_RETURN_NONE;
}

static PyObject *font_export(GfxFontObject *self, PyObject *args) {
    const char *filename;
    if (!PyArg_ParseTuple(args, "s", &filename)) {
        return NULL;
    }
    if (gfx_font_export(&self->font, filename) < 0) {
        PyErr_SetString(PyExc_RuntimeError, "Font data not cached, cannot export");
        return NULL;
    }
    Py_RETURN_NONE;
}

static PyObject *font_get_width(GfxFontObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->font.width);
}
static PyObject *font_get_height(GfxFontObject *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->font.height);
}
static PyObject *font_get_font_name(GfxFontObject *self, void *closure) {
    (void)closure;
    if (self->path_obj) {
        Py_INCREF(self->path_obj);
        return self->path_obj;
    }
    if (self->data_obj) {
        return PyUnicode_FromString("memoryview");
    }
    return PyUnicode_FromString("default");
}

static PyGetSetDef font_getset[] = {
    {"width", (getter)font_get_width, NULL, NULL},
    {"height", (getter)font_get_height, NULL, NULL},
    {"font_name", (getter)font_get_font_name, NULL, NULL},
    {NULL},
};

static PyMethodDef font_methods[] = {
    {"text", (PyCFunction)font_text, METH_VARARGS | METH_KEYWORDS, NULL},
    {"draw_char", (PyCFunction)font_draw_char, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text_width", (PyCFunction)font_text_width, METH_VARARGS | METH_KEYWORDS, NULL},
    {"deinit", (PyCFunction)font_deinit, METH_NOARGS, NULL},
    {"export", (PyCFunction)font_export, METH_VARARGS, NULL},
    {NULL},
};

static PyTypeObject GfxFontType = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "pygraphics.Font",
    .tp_basicsize = sizeof(GfxFontObject),
    .tp_dealloc = (destructor)font_dealloc,
    .tp_flags = Py_TPFLAGS_DEFAULT,
    .tp_methods = font_methods,
    .tp_getset = font_getset,
    .tp_new = font_new,
};

/* ------------------------------------------------------------------------- */
/* BMP565                                                                    */
/* ------------------------------------------------------------------------- */

static PyObject *bmp565_new(PyTypeObject *type, PyObject *args, PyObject *kwds) {
    /* Mirror Python BMP565.__init__(filename=None, source=None, streamed=False,
     * mirrored=False, width=None, height=None). A non-str first positional is
     * also accepted as a buffer source (MicroPython binding compatibility). */
    static char *kwlist[] = {"filename", "source", "streamed", "mirrored", "width", "height", NULL};
    PyObject *filename_arg = Py_None;
    PyObject *source_arg = Py_None;
    int width = 0, height = 0, streamed = 0, mirrored = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|OOppii", kwlist,
            &filename_arg, &source_arg, &streamed, &mirrored, &width, &height)) {
        return NULL;
    }
    GfxBmp565Object *o = (GfxBmp565Object *)type->tp_alloc(type, 0);
    if (!o) {
        return NULL;
    }
    o->buf_obj = NULL;
    o->filename_obj = NULL;
    o->has_src_view = 0;
    memset(&o->bmp, 0, sizeof(o->bmp));

    PyObject *filename = NULL;
    PyObject *source = NULL;
    if (source_arg != Py_None) {
        source = source_arg;
    }
    if (filename_arg != Py_None) {
        if (PyUnicode_Check(filename_arg)) {
            filename = filename_arg;
        } else if (source == NULL) {
            source = filename_arg;
        }
    }

    if (source != NULL) {
        if (PyObject_GetBuffer(source, &o->src_view, PyBUF_SIMPLE) < 0) {
            Py_DECREF(o);
            return NULL;
        }
        o->has_src_view = 1;
        o->buf_obj = source;
        Py_INCREF(source);
        gfx_bmp565_init_from_buffer(&o->bmp, o->src_view.buf, (size_t)o->src_view.len, width, height);
    } else if (filename != NULL) {
        const char *path = PyUnicode_AsUTF8(filename);
        if (!path) {
            Py_DECREF(o);
            return NULL;
        }
        o->filename_obj = filename;
        Py_INCREF(filename);
        if (streamed) {
            if (gfx_bmp565_open_stream(path, &o->bmp) < 0) {
                Py_DECREF(o);
                PyErr_SetString(PyExc_ValueError, "BMP load failed");
                return NULL;
            }
            o->bmp.mirrored = mirrored;
        } else {
            if (gfx_bmp565_load_from_file(path, &o->bmp) < 0) {
                Py_DECREF(o);
                PyErr_SetString(PyExc_ValueError, "BMP load failed");
                return NULL;
            }
            o->buf_obj = PyByteArray_FromStringAndSize((const char *)o->bmp.buffer, (Py_ssize_t)o->bmp.buffer_len);
            if (!o->buf_obj) {
                Py_DECREF(o);
                return NULL;
            }
        }
    } else {
        Py_DECREF(o);
        PyErr_SetString(PyExc_ValueError, "Invalid arguments");
        return NULL;
    }
    return (PyObject *)o;
}

static void bmp565_dealloc(GfxBmp565Object *self) {
    gfx_bmp565_deinit(&self->bmp);
    if (self->has_src_view) {
        PyBuffer_Release(&self->src_view);
    }
    Py_XDECREF(self->buf_obj);
    Py_XDECREF(self->filename_obj);
    Py_TYPE(self)->tp_free((PyObject *)self);
}

static PyObject *bmp565_region(GfxBmp565Object *self, long x0, long x1, long y0, long y1) {
    if (x1 < x0) {
        x1 = x0;
    }
    if (y1 < y0) {
        y1 = y0;
    }
    size_t cap = (size_t)(x1 - x0) * (size_t)(y1 - y0) * GFX_BMP565_BYTES_PER_PIXEL;
    PyObject *ba = PyByteArray_FromStringAndSize(NULL, (Py_ssize_t)cap);
    if (!ba) {
        return NULL;
    }
    size_t out_len = 0;
    if (cap > 0 && gfx_bmp565_read_region(&self->bmp, (int)x0, (int)x1, (int)y0, (int)y1,
            (uint8_t *)PyByteArray_AS_STRING(ba), cap, &out_len) < 0) {
        Py_DECREF(ba);
        PyErr_SetString(PyExc_ValueError, "BMP read failed");
        return NULL;
    }
    if ((size_t)PyByteArray_GET_SIZE(ba) != out_len) {
        if (PyByteArray_Resize(ba, (Py_ssize_t)out_len) < 0) {
            Py_DECREF(ba);
            return NULL;
        }
    }
    return ba;
}

static PyObject *bmp565_read_pixel(GfxBmp565Object *self, long pos) {
    uint8_t out[2];
    size_t out_len = 0;
    if (gfx_bmp565_read_bytes(&self->bmp, (int)pos, (int)pos + 1, out, sizeof(out), &out_len) < 0) {
        PyErr_SetString(PyExc_ValueError, "BMP read failed");
        return NULL;
    }
    return PyLong_FromLong((long)(out[0] | (out[1] << 8)));
}

static int slice_bounds(PyObject *slice, Py_ssize_t length, long *start, long *stop) {
    Py_ssize_t s, e, step;
    if (PySlice_Unpack(slice, &s, &e, &step) < 0) {
        return -1;
    }
    PySlice_AdjustIndices(length, &s, &e, step);
    *start = (long)s;
    *stop = (long)e;
    return 0;
}

static PyObject *bmp565_subscript(GfxBmp565Object *self, PyObject *key) {
    if (PyTuple_Check(key)) {
        if (PyTuple_GET_SIZE(key) != 2) {
            PyErr_SetString(PyExc_ValueError, "Invalid key");
            return NULL;
        }
        PyObject *kx = PyTuple_GET_ITEM(key, 0);
        PyObject *ky = PyTuple_GET_ITEM(key, 1);
        if (PyLong_Check(kx) && PyLong_Check(ky)) {
            long x = PyLong_AsLong(kx);
            long y = PyLong_AsLong(ky);
            if (PyErr_Occurred()) {
                return NULL;
            }
            return bmp565_read_pixel(self, y * self->bmp.width + x);
        }
        if (PySlice_Check(kx) && PySlice_Check(ky)) {
            long x0, x1, y0, y1;
            if (slice_bounds(kx, self->bmp.width, &x0, &x1) < 0) {
                return NULL;
            }
            if (slice_bounds(ky, self->bmp.height, &y0, &y1) < 0) {
                return NULL;
            }
            return bmp565_region(self, x0, x1, y0, y1);
        }
        PyErr_SetString(PyExc_ValueError, "Invalid key");
        return NULL;
    }
    if (PySlice_Check(key)) {
        long y0, y1;
        if (slice_bounds(key, self->bmp.height, &y0, &y1) < 0) {
            return NULL;
        }
        return bmp565_region(self, 0, self->bmp.width, y0, y1);
    }
    if (PyLong_Check(key)) {
        long k = PyLong_AsLong(key);
        if (k == -1 && PyErr_Occurred()) {
            return NULL;
        }
        return bmp565_read_pixel(self, k);
    }
    PyErr_SetString(PyExc_ValueError, "Invalid key");
    return NULL;
}

static PyObject *bmp565_call(GfxBmp565Object *self, PyObject *args, PyObject *kwds) {
    (void)kwds;
    int x, y, w, h;
    if (!PyArg_ParseTuple(args, "iiii", &x, &y, &w, &h)) {
        return NULL;
    }
    return bmp565_region(self, x, x + w, y, y + h);
}

static PyObject *bmp565_save(GfxBmp565Object *self, PyObject *args) {
    PyObject *filename = NULL;
    if (!PyArg_ParseTuple(args, "|O", &filename)) {
        return NULL;
    }
    const char *path = NULL;
    if (filename && filename != Py_None) {
        path = PyUnicode_AsUTF8(filename);
        if (!path) {
            return NULL;
        }
    } else if (self->filename_obj) {
        path = PyUnicode_AsUTF8(self->filename_obj);
        if (!path) {
            return NULL;
        }
    }
    char out_path[512];
    if (gfx_bmp565_save_versioned(&self->bmp, path, out_path, sizeof(out_path)) < 0) {
        PyErr_SetString(PyExc_ValueError, "BMP save failed");
        return NULL;
    }
    return PyUnicode_FromString(out_path);
}

static PyObject *bmp565_deinit(GfxBmp565Object *self, PyObject *noargs) {
    (void)noargs;
    gfx_bmp565_deinit(&self->bmp);
    if (self->has_src_view) {
        PyBuffer_Release(&self->src_view);
        self->has_src_view = 0;
    }
    Py_CLEAR(self->buf_obj);
    Py_CLEAR(self->filename_obj);
    Py_RETURN_NONE;
}

static PyObject *bmp565_get_width(GfxBmp565Object *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->bmp.width);
}
static PyObject *bmp565_get_height(GfxBmp565Object *self, void *closure) {
    (void)closure;
    return PyLong_FromLong(self->bmp.height);
}
static PyObject *bmp565_get_buffer(GfxBmp565Object *self, void *closure) {
    (void)closure;
    if (!self->buf_obj) {
        Py_RETURN_NONE;
    }
    Py_INCREF(self->buf_obj);
    return self->buf_obj;
}
static PyObject *bmp565_get_bpp(GfxBmp565Object *self, void *closure) {
    (void)self;
    (void)closure;
    return PyLong_FromLong(GFX_BMP565_BPP);
}
static PyObject *bmp565_get_BPP(GfxBmp565Object *self, void *closure) {
    (void)self;
    (void)closure;
    return PyLong_FromLong(GFX_BMP565_BYTES_PER_PIXEL);
}

static PyGetSetDef bmp565_getset[] = {
    {"width", (getter)bmp565_get_width, NULL, NULL},
    {"height", (getter)bmp565_get_height, NULL, NULL},
    {"buffer", (getter)bmp565_get_buffer, NULL, NULL},
    {"bpp", (getter)bmp565_get_bpp, NULL, NULL},
    {"BPP", (getter)bmp565_get_BPP, NULL, NULL},
    {NULL},
};

static PyMethodDef bmp565_methods[] = {
    {"save", (PyCFunction)bmp565_save, METH_VARARGS, NULL},
    {"deinit", (PyCFunction)bmp565_deinit, METH_NOARGS, NULL},
    {NULL},
};

static PyMappingMethods bmp565_as_mapping = {
    .mp_subscript = (binaryfunc)bmp565_subscript,
};

static PyTypeObject GfxBmp565Type = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "pygraphics.BMP565",
    .tp_basicsize = sizeof(GfxBmp565Object),
    .tp_dealloc = (destructor)bmp565_dealloc,
    .tp_flags = Py_TPFLAGS_DEFAULT,
    .tp_getset = bmp565_getset,
    .tp_methods = bmp565_methods,
    .tp_as_mapping = &bmp565_as_mapping,
    .tp_call = (ternaryfunc)bmp565_call,
    .tp_new = bmp565_new,
};

/* ------------------------------------------------------------------------- */
/* Module                                                                    */
/* ------------------------------------------------------------------------- */

static PyMethodDef module_methods[] = {
    {"framebuf_backend", mod_framebuf_backend, METH_NOARGS, NULL},
    {"implementation", mod_implementation, METH_NOARGS, NULL},
    {"capabilities", mod_capabilities, METH_NOARGS, NULL},
    {"fill", mod_fill, METH_VARARGS, NULL},
    {"fill_rect", mod_fill_rect, METH_VARARGS, NULL},
    {"pixel", mod_pixel, METH_VARARGS, NULL},
    {"hline", mod_hline, METH_VARARGS, NULL},
    {"vline", mod_vline, METH_VARARGS, NULL},
    {"line", mod_line, METH_VARARGS, NULL},
    {"rect", (PyCFunction)mod_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"round_rect", (PyCFunction)mod_round_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"circle", (PyCFunction)mod_circle, METH_VARARGS | METH_KEYWORDS, NULL},
    {"ellipse", (PyCFunction)mod_ellipse, METH_VARARGS | METH_KEYWORDS, NULL},
    {"arc", mod_arc, METH_VARARGS, NULL},
    {"triangle", (PyCFunction)mod_triangle, METH_VARARGS | METH_KEYWORDS, NULL},
    {"gradient_rect", (PyCFunction)mod_gradient_rect, METH_VARARGS | METH_KEYWORDS, NULL},
    {"poly", (PyCFunction)mod_poly, METH_VARARGS | METH_KEYWORDS, NULL},
    {"blit", (PyCFunction)mod_blit, METH_VARARGS | METH_KEYWORDS, NULL},
    {"blit_rect", mod_blit_rect, METH_VARARGS, NULL},
    {"blit_transparent", mod_blit_transparent, METH_VARARGS, NULL},
    {"blit_blend", (PyCFunction)mod_blit_blend, METH_VARARGS | METH_KEYWORDS, NULL},
    {"scale_buffer", mod_scale_buffer, METH_VARARGS, NULL},
    {"polygon", (PyCFunction)mod_polygon, METH_VARARGS | METH_KEYWORDS, NULL},
    {"load_image", mod_load_image, METH_VARARGS, NULL},
    {"save_image", mod_save_image, METH_VARARGS, NULL},
    {"bmp_to_framebuffer", mod_bmp_to_framebuffer, METH_VARARGS, NULL},
    {"pbm_to_framebuffer", mod_pbm_to_framebuffer, METH_VARARGS, NULL},
    {"pgm_to_framebuffer", mod_pgm_to_framebuffer, METH_VARARGS, NULL},
    {"text", (PyCFunction)mod_text, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text8", (PyCFunction)mod_text8, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text14", (PyCFunction)mod_text14, METH_VARARGS | METH_KEYWORDS, NULL},
    {"text16", (PyCFunction)mod_text16, METH_VARARGS | METH_KEYWORDS, NULL},
    {NULL},
};

static struct PyModuleDef graphics_module = {
    PyModuleDef_HEAD_INIT,
    .m_name = "pygraphics",
    .m_doc = "Native graphics module for CPython",
    .m_size = -1,
    .m_methods = module_methods,
};

PyMODINIT_FUNC PyInit_pygraphics(void) {
    PyObject *m = PyModule_Create(&graphics_module);
    if (!m) {
        return NULL;
    }
    if (PyType_Ready(&GfxAreaType) < 0 || PyType_Ready(&GfxFrameBufferType) < 0
        || PyType_Ready(&GfxDrawType) < 0 || PyType_Ready(&GfxClipCtxType) < 0
        || PyType_Ready(&GfxClippedCanvasType) < 0
        || PyType_Ready(&GfxFontType) < 0 || PyType_Ready(&GfxBmp565Type) < 0) {
        Py_DECREF(m);
        return NULL;
    }
    Py_INCREF(&GfxAreaType);
    Py_INCREF(&GfxFrameBufferType);
    Py_INCREF(&GfxDrawType);
    Py_INCREF(&GfxClipCtxType);
    Py_INCREF(&GfxClippedCanvasType);
    Py_INCREF(&GfxFontType);
    Py_INCREF(&GfxBmp565Type);
    if (PyModule_AddObject(m, "Area", (PyObject *)&GfxAreaType) < 0
        || PyModule_AddObject(m, "FrameBuffer", (PyObject *)&GfxFrameBufferType) < 0
        || PyModule_AddObject(m, "Draw", (PyObject *)&GfxDrawType) < 0
        || PyModule_AddObject(m, "ClipContext", (PyObject *)&GfxClipCtxType) < 0
        || PyModule_AddObject(m, "ClippedCanvas", (PyObject *)&GfxClippedCanvasType) < 0
        || PyModule_AddObject(m, "Font", (PyObject *)&GfxFontType) < 0
        || PyModule_AddObject(m, "BMP565", (PyObject *)&GfxBmp565Type) < 0) {
        Py_DECREF(m);
        return NULL;
    }
#define ADD_INT(name, val) \
    do { \
        if (PyModule_AddIntConstant(m, name, val) < 0) { \
            Py_DECREF(m); \
            return NULL; \
        } \
    } while (0)
    ADD_INT("MONO_VLSB", GFX_MVLSB);
    ADD_INT("MONO_HLSB", GFX_MHLSB);
    ADD_INT("MONO_HMSB", GFX_MHMSB);
    ADD_INT("RGB565", GFX_RGB565);
    ADD_INT("GS2_HMSB", GFX_GS2_HMSB);
    ADD_INT("GS4_HMSB", GFX_GS4_HMSB);
    ADD_INT("GS8", GFX_GS8);
    ADD_INT("RGB888", GFX_RGB888);
#undef ADD_INT
    // Which pygraphics this wheel was built from, the same two macros the
    // firmware carries, computed the same way in setup.py -- so
    // pygraphics.__revision__ reads alike on a board and on the desktop
    // (pygraphics#25). "unknown" where there is no checkout and no git, which
    // is honest; a test asserts it is not the answer inside one.
#ifndef PYGRAPHICS_VERSION
#define PYGRAPHICS_VERSION "0.0.0+unknown"
#endif
#ifndef PYGRAPHICS_REVISION
#define PYGRAPHICS_REVISION "unknown"
#endif
    if (PyModule_AddStringConstant(m, "__version__", PYGRAPHICS_VERSION) < 0
        || PyModule_AddStringConstant(m, "__revision__", PYGRAPHICS_REVISION) < 0) {
        Py_DECREF(m);
        return NULL;
    }
    return m;
}
