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
