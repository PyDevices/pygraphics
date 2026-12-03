# Build pygraphics as a native .mpy: make MPY_DIR=<micropython checkout> ARCH=x64
# SPDX-License-Identifier: MIT

MPY_DIR ?= ../../micropython
MOD = pygraphics
SRC = pygraphics_natmod.c gfx_framebuffer.c gfx_shapes.c gfx_draw.c gfx_font.c \
    gfx_bmp565.c gfx_files.c gfx_capabilities.c
vpath gfx_%.c ../src
ARCH ?= x64

PYGRAPHICS_VERSION := $(shell cat ../VERSION 2>/dev/null || echo 0.0.0+unknown)
PYGRAPHICS_REVISION := $(shell git -C .. describe --always --dirty --abbrev=7 2>/dev/null || echo unknown)
CFLAGS += -include natmod_prefix.h -fno-builtin-strlen -fno-builtin-memcmp -I../src -I$(BUILD) -DPYGRAPHICS_VERSION='"$(PYGRAPHICS_VERSION)"' -DPYGRAPHICS_REVISION='"$(PYGRAPHICS_REVISION)"'
CFLAGS += -Wno-unused-function -Wno-sign-compare -Wno-unused-const-variable -Wno-float-equal

# armv6m has no divide instruction, so it takes its helpers from libgcc.
ifeq ($(ARCH),armv6m)
LINK_RUNTIME = 1
endif

SRC += natmod_libc.c

include $(MPY_DIR)/py/dynruntime.mk

# xtensawin links from one merged object: merge_link.py says why.
ifeq ($(ARCH),xtensawin)
MPY_LD := $(PYTHON) merge_link.py $(CROSS)ld $(MPY_DIR)/tools/mpy_ld.py
endif

$(BUILD)/pygraphics_natmod.o: $(BUILD)/natmod_init.c
$(BUILD)/natmod_init.c: gen_init.py $(wildcard ../src/*_mp.c) | $(BUILD)
	$(Q)$(PYTHON) gen_init.py ../src $@

# mpy_ld finds qstrs by scanning the files it's given, and the C here is
# included, not listed, so hand it every source too.
$(CONFIG_H): $(wildcard ../src/*_mp.c) natmod_shims.h $(BUILD)/natmod_init.c

# What to install: the native module as pygraphics/__init__.mpy, beside the
# font files it imports the first time it draws text in each size.
package: all
	$(Q)mkdir -p dist-$(ARCH)/pygraphics
	$(Q)cp $(MOD).mpy dist-$(ARCH)/pygraphics/__init__.mpy
	$(Q)cp ../lib/pygraphics/_font_8x*.py dist-$(ARCH)/pygraphics/
