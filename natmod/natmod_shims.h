// Calls the firmware build makes that a native .mpy can't link to, routed
// through what a native module can reach: builtins by name, and the function
// table MicroPython hands every native module. Native build only.
// SPDX-License-Identifier: MIT

#ifndef GFX_NATMOD_SHIMS_H
#define GFX_NATMOD_SHIMS_H

#include <stdarg.h>

// Builtin types the function table doesn't carry, looked up by name.
#define mp_type_MemoryError (*(mp_obj_type_t *)(mp_load_global(MP_QSTR_MemoryError)))
#define mp_type_ImportError (*(mp_obj_type_t *)(mp_load_global(MP_QSTR_ImportError)))
#define mp_type_slice (*(mp_obj_type_t *)(mp_load_global(MP_QSTR_slice)))
#define mp_type_staticmethod (*(mp_obj_type_t *)(mp_load_global(MP_QSTR_staticmethod)))
#define mp_type_float (*(mp_obj_type_t *)(mp_load_global(MP_QSTR_float)))

// A static method object is constant data in firmware. Here it is storage the
// generated init fills in. The source writes `static` in front, and a native
// module can't take the address of static zeroed storage, so the `static`
// lands on an unused placeholder and the object itself is declared extern,
// then defined by the generated init.
#undef MP_DEFINE_CONST_STATICMETHOD_OBJ
#define MP_DEFINE_CONST_STATICMETHOD_OBJ(obj_name, fun_name) \
    int gfx_natmod_unused_##obj_name __attribute__((unused)); \
    extern mp_rom_obj_static_class_method_t obj_name

#define mp_call_method_n_kw(n_args, n_kw, args) (mp_fun_table.call_method_n_kw((n_args), (n_kw), (args)))
#define mp_call_function_0(fun) (mp_call_function_n_kw((fun), 0, 0, NULL))
static inline mp_obj_t gfx_natmod_call_1(mp_obj_t fun, mp_obj_t arg) {
    return mp_call_function_n_kw(fun, 1, 0, &arg);
}
#define mp_call_function_1(fun, arg) gfx_natmod_call_1((fun), (arg))
// The table's getiter treats a buffer as the native emitter's own and hands
// back NULL; with no buffer it returns a heap iterator, which is what a type's
// getiter slot must return.
#define mp_obj_tuple_getiter(o, iter_buf) ((void)(iter_buf), mp_fun_table.getiter((o), NULL))

static inline mp_obj_t gfx_natmod_new_bytearray(size_t n, const void *items) {
    mp_obj_t bytes = mp_obj_new_bytes((const byte *)items, n);
    return mp_call_function_n_kw(mp_load_global(MP_QSTR_bytearray), 1, 0, &bytes);
}
#define mp_obj_new_bytearray(n, items) gfx_natmod_new_bytearray((n), (items))

static inline mp_obj_t gfx_natmod_new_memoryview(size_t n, void *items) {
    mp_obj_t ba = mp_obj_new_bytearray_by_ref(n, items);
    return mp_call_function_n_kw(mp_load_global(MP_QSTR_memoryview), 1, 0, &ba);
}
// Only typecode 'B' is used, which is what a bytearray's memoryview has.
#define mp_obj_new_memoryview(typecode, n, items) gfx_natmod_new_memoryview((n), (items))

// slice.indices(len) needs MICROPY_PY_BUILTINS_SLICE_INDICES, which every
// port at the extra-features level has.
static inline void gfx_natmod_slice_indices(mp_obj_t slice, mp_int_t len, mp_bound_slice_t *out) {
    mp_obj_t dest[3];
    mp_load_method(slice, MP_QSTR_indices, dest);
    dest[2] = mp_obj_new_int(len);
    mp_obj_t t = mp_call_method_n_kw(1, 0, dest);
    mp_obj_t items[3];
    mp_fun_table.unpack_sequence(t, 3, items);  // items come back last first
    out->start = mp_obj_get_int(items[2]);
    out->stop = mp_obj_get_int(items[1]);
    out->step = mp_obj_get_int(items[0]);
}
#define mp_obj_slice_indices(slice, len, out) gfx_natmod_slice_indices((slice), (len), (out))

// A growable string on the GC heap, for the two places that build text.
static inline void gfx_natmod_vstr_init(vstr_t *v, size_t alloc) {
    v->alloc = alloc ? alloc : 16;
    v->len = 0;
    v->buf = m_new(char, v->alloc);
    v->fixed_buf = false;
}
static inline void gfx_natmod_vstr_add_strn(vstr_t *v, const char *s, size_t n) {
    if (v->len + n > v->alloc) {
        size_t grow = v->alloc * 2 > v->len + n ? v->alloc * 2 : v->len + n;
        v->buf = m_renew(char, v->buf, v->alloc, grow);
        v->alloc = grow;
    }
    memcpy(v->buf + v->len, s, n);
    v->len += n;
}
static void gfx_natmod_vstr_print_strn(void *data, const char *s, size_t n) {
    gfx_natmod_vstr_add_strn((vstr_t *)data, s, n);
}
static inline void gfx_natmod_vstr_vprintf(vstr_t *v, const char *fmt, va_list ap) {
    mp_print_t print = { v, gfx_natmod_vstr_print_strn };
    mp_fun_table.vprintf_(&print, fmt, ap);
}
static inline void gfx_natmod_vstr_printf(vstr_t *v, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    gfx_natmod_vstr_vprintf(v, fmt, ap);
    va_end(ap);
}
#define vstr_init gfx_natmod_vstr_init
#define vstr_add_str(v, s) gfx_natmod_vstr_add_strn((v), (s), strlen(s))
#define vstr_printf gfx_natmod_vstr_printf
#define vstr_clear(v) (m_del(char, (v)->buf, (v)->alloc))

static inline MP_NORETURN void gfx_natmod_raise_msg_varg(const mp_obj_type_t *type, const char *fmt, ...) {
    vstr_t v;
    gfx_natmod_vstr_init(&v, 64);
    va_list ap;
    va_start(ap, fmt);
    gfx_natmod_vstr_vprintf(&v, fmt, ap);
    va_end(ap);
    mp_obj_t msg = mp_obj_new_str(v.buf, v.len);
    nlr_raise(mp_call_function_n_kw(MP_OBJ_FROM_PTR(type), 1, 0, &msg));
}
#define mp_raise_msg_varg(type, fmt, ...) gfx_natmod_raise_msg_varg((type), (fmt), __VA_ARGS__)

#endif // GFX_NATMOD_SHIMS_H
