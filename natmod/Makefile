# Build pygraphics as a native .mpy: make MPY_DIR=<micropython checkout> ARCH=x64
# SPDX-License-Identifier: MIT

MPY_DIR ?= ../../micropython
MOD = pygraphics
SRC = pygraphics_natmod.c gfx_framebuffer.c gfx_shapes.c gfx_draw.c gfx_font.c \
    gfx_bmp565.c gfx_files.c gfx_png.c gfx_capabilities.c
vpath gfx_%.c ../src
ARCH ?= x64

PYGRAPHICS_VERSION := $(shell cat ../VERSION 2>/dev/null || echo 0.0.0+unknown)
PYGRAPHICS_REVISION := $(shell git -C .. describe --always --dirty --abbrev=7 2>/dev/null || echo unknown)
CFLAGS += -include natmod_prefix.h -fno-builtin-strlen -fno-builtin-memcmp -I../src -I$(BUILD) -DPYGRAPHICS_VERSION='"$(PYGRAPHICS_VERSION)"' -DPYGRAPHICS_REVISION='"$(PYGRAPHICS_REVISION)"'
CFLAGS += -Wno-unused-function -Wno-sign-compare -Wno-unused-const-variable -Wno-float-equal

# armv6m has no divide instruction and rv32imc no float unit: both take
# their helpers from libgcc.
ifneq ($(filter $(ARCH),armv6m rv32imc),)
LINK_RUNTIME = 1
endif

# Upstream leaves rv32imc native modules without floats. ESP32 firmware has
# them, and arc() and polygon() take float angles, so turn them on.
ifeq ($(ARCH),rv32imc)
MICROPY_FLOAT_IMPL = float
endif

# strlen and memcmp, unless the linked runtime brings its own libc (picolibc
# on rv32imc).
ifneq ($(ARCH),rv32imc)
SRC += natmod_libc.c
endif

include $(MPY_DIR)/py/dynruntime.mk

$(BUILD)/pygraphics_natmod.o: $(BUILD)/natmod_init.c
$(BUILD)/natmod_init.c: gen_init.py $(wildcard ../src/*_mp.c) | $(BUILD)
	$(Q)$(PYTHON) gen_init.py ../src $@

# mpy_ld finds qstrs by scanning the files it's given, and the C here is
# included, not listed, so hand it every source too.
$(CONFIG_H): $(wildcard ../src/*_mp.c) natmod_shims.h $(BUILD)/natmod_init.c
