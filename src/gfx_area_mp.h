/*
 * MicroPython Area type bindings.
 * SPDX-License-Identifier: MIT
 */
#ifndef GFX_AREA_MP_H
#define GFX_AREA_MP_H

#include "py/obj.h"
#include "gfx_core.h"

#include "gfx_types_mp.h"

mp_obj_t gfx_area_mp_from_gfx(const gfx_area_t *a);

#endif
