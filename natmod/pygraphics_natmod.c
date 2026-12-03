// pygraphics as a native .mpy module: the firmware build's binding C in one
// translation unit, with its tables filled in at load time by the generated
// init. The drawing C (gfx_*.c without _mp) is built beside it unchanged.
// SPDX-License-Identifier: MIT

#include "../src/gfx_area_mp.c"
#include "../src/gfx_canvas_mp.c"
#include "../src/gfx_module_mp.c"
#include "../src/gfx_bindings_mp.c"

#include "natmod_init.c"
