// Settings for every file of the native .mpy build, included ahead of each.
// SPDX-License-Identifier: MIT

#define MICROPY_PY_ARRAY (1)
#define PYGRAPHICS_USER_C_MODULE (1)
#define GFX_ENABLE_HOST_STDIO (0)
#define GFX_ENABLE_MP_VFS (1)
#define GFX_FILE_STATE
#define GFX_BUILTIN_FONTS (0)

#include "py/dynruntime.h"
#include "natmod_shims.h"

#if defined(__XTENSA__)
// natmod_libc.c says why xtensawin has its own memcpy. Copies of a few bytes
// whose size the compiler knows stay inline as before.
#include <string.h>
void *natmod_memcpy(void *restrict dst, const void *restrict src, size_t n);
static inline __attribute__((always_inline)) void *natmod_memcpy_inline(void *dst, const void *src, size_t n) {
    if (__builtin_constant_p(n) && n <= 8) {
        return __builtin_memcpy(dst, src, n);
    }
    return natmod_memcpy(dst, src, n);
}
#define memcpy(dst, src, n) natmod_memcpy_inline(dst, src, n)
#endif
