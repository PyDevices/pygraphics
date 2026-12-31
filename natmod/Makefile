# Build pygraphics as a native .mpy: make MPY_DIR=<micropython checkout> ARCH=x64
# SPDX-License-Identifier: MIT

MPY_DIR ?= ../../micropython
NATMOD_DIR ?= .deps/micropython-natmod/natmod
MOD = pygraphics
SRC = pygraphics_natmod.c gfx_framebuffer.c gfx_shapes.c gfx_draw.c gfx_font.c \
    gfx_bmp565.c gfx_files.c gfx_capabilities.c
vpath gfx_%.c ../src
ARCH ?= x64

NATMOD_CONFIG = pygraphics_config.h
NATMOD_BINDINGS = ../src/gfx_area_mp.c ../src/gfx_canvas_mp.c ../src/gfx_module_mp.c \
    ../src/gfx_bindings_mp.c ../src/gfx_build.h ../src/gfx_build.c
NATMOD_BINDING_OBJ = pygraphics_natmod.o
NATMOD_GLOBALS = graphics_module_globals_table
NATMOD_INIT_FLAGS = --type-prefix gfx_natmod_type_

PYGRAPHICS_VERSION := $(shell cat ../VERSION 2>/dev/null || echo 0.0.0+unknown)
PYGRAPHICS_REVISION := $(shell git -C .. describe --always --dirty --abbrev=7 2>/dev/null || echo unknown)
CFLAGS += -I../src -DPYGRAPHICS_VERSION='"$(PYGRAPHICS_VERSION)"' -DPYGRAPHICS_REVISION='"$(PYGRAPHICS_REVISION)"'
CFLAGS += -Wno-unused-function -Wno-sign-compare -Wno-unused-const-variable -Wno-float-equal

include $(NATMOD_DIR)/natmod.mk

# The blit_blend argument table lives in a header; the qstr scan must read it.
$(CONFIG_H): ../src/gfx_bindings_mp.h

# What to install: the native module as pygraphics/__init__.mpy, beside the
# font files it imports the first time it draws text in each size.
.PHONY: package
package: all
	$(Q)mkdir -p dist-$(ARCH)/pygraphics
	$(Q)cp $(MOD).mpy dist-$(ARCH)/pygraphics/__init__.mpy
	$(Q)cp ../lib/pygraphics/_font_8x*.py dist-$(ARCH)/pygraphics/
