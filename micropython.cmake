# MicroPython CMake glue for pygraphics (ESP32, RP2, …).
#
# Make-based ports use micropython.mk in this directory. CMake-based ports
# (esp32, rp2, …) discover this file via USER_C_MODULES / an aggregator
# micropython.cmake that includes sibling modules.
#
# Point USER_C_MODULES at this repo (or this file) directly, e.g.:
#   idf.py build -DUSER_C_MODULES=<path to pygraphics>
# Or a semicolon-separated list with other modules (no aggregator required):
#   -DUSER_C_MODULES="<path to pygraphics>;<path to displayif>"

set(PYGRAPHICS_MOD_DIR ${CMAKE_CURRENT_LIST_DIR})

add_library(pygraphics INTERFACE)

target_sources(pygraphics INTERFACE
    ${PYGRAPHICS_MOD_DIR}/src/gfx_build.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_module_mp.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_bindings_mp.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_canvas_mp.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_framebuffer.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_shapes.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_draw.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_font.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_bmp565.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_files.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_capabilities.c
    ${PYGRAPHICS_MOD_DIR}/src/gfx_area_mp.c
)

# The built-in fonts' bytes live in lib/pygraphics/_font_8x*.py. Their C headers
# are generated into the build folder at configure time; editing a font file
# configures again.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(PYGRAPHICS_FONT_DIR ${CMAKE_CURRENT_BINARY_DIR}/pygraphics-fonts)
execute_process(
    COMMAND ${Python3_EXECUTABLE} ${PYGRAPHICS_MOD_DIR}/scripts/gen_font_headers.py ${PYGRAPHICS_FONT_DIR}
    RESULT_VARIABLE PYGRAPHICS_FONTS_RESULT)
if(NOT PYGRAPHICS_FONTS_RESULT EQUAL 0)
    message(FATAL_ERROR "pygraphics: scripts/gen_font_headers.py failed")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${PYGRAPHICS_MOD_DIR}/lib/pygraphics/_font_8x8.py
    ${PYGRAPHICS_MOD_DIR}/lib/pygraphics/_font_8x14.py
    ${PYGRAPHICS_MOD_DIR}/lib/pygraphics/_font_8x16.py
    ${PYGRAPHICS_MOD_DIR}/scripts/gen_font_headers.py)

target_include_directories(pygraphics INTERFACE ${PYGRAPHICS_MOD_DIR}/src ${PYGRAPHICS_FONT_DIR})
target_compile_options(pygraphics INTERFACE
    -Wno-unused-function
    -Wno-sign-compare
    -Wno-unused-const-variable
)

# Arc/polygon use Q15 LUT (gfx_trig.h) — no libm.

# --- which pygraphics this firmware was built from --------------------------
# See micropython.mk for why this is computed at build time and never stored.
# Quoted so the strings survive as C string literals.
execute_process(
    COMMAND git -C ${PYGRAPHICS_MOD_DIR} describe --always --dirty --abbrev=7
    OUTPUT_VARIABLE PYGRAPHICS_REVISION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT PYGRAPHICS_REVISION)
    set(PYGRAPHICS_REVISION "unknown")
endif()
if(EXISTS ${PYGRAPHICS_MOD_DIR}/VERSION)
    file(READ ${PYGRAPHICS_MOD_DIR}/VERSION PYGRAPHICS_VERSION)
    string(STRIP "${PYGRAPHICS_VERSION}" PYGRAPHICS_VERSION)
else()
    set(PYGRAPHICS_VERSION "0.0.0+unknown")
endif()
target_compile_definitions(pygraphics INTERFACE
    PYGRAPHICS_VERSION=\"${PYGRAPHICS_VERSION}\"
    PYGRAPHICS_REVISION=\"${PYGRAPHICS_REVISION}\")

target_link_libraries(usermod INTERFACE pygraphics)
