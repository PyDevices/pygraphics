# Contributing to pygraphics

pygraphics is two implementations of one API: C under `src/` and pure Python
under [`lib/pygraphics/`](lib/pygraphics/). A change to one needs the same change in the other,
and the tests run against both. A focused test, or a docs example that shows
an existing call, is a good first contribution.

## Where things are

| Path | What's there |
|---|---|
| `src/` | the C module, and its bindings for MicroPython, CircuitPython and CPython |
| `lib/pygraphics/` | the pure-Python package |
| `pygraphics.pyi` | the type stub; the API reference is generated from it |
| `micropython.mk`, `micropython.cmake`, `manifest.py` | build glue for MicroPython and CircuitPython firmware |
| `setup.py`, `pyproject.toml` | the CPython wheel |
| `tests/` | one suite for both implementations; [tests/README.md](tests/README.md) explains the switch |
| `tools/` | comparison tools and `benchmark.py` |
| [`scripts/gen_font_headers.py`](scripts/gen_font_headers.py) | writes the C font headers from the Python font files, for the build |
| `docs/` | the documentation site |

## Run the tests

Pure Python, which needs nothing built:

```bash
python3 -m unittest discover -s tests
```

The compiled module, built in place:

```bash
python3 -m venv .venv
.venv/bin/pip install -e .
PYGRAPHICS_TEST_NATIVE=1 .venv/bin/python -m unittest discover -s tests
```

These are the two runs CI makes on every change. `PYTHONPATH=lib` alone does
not select the pure package once you've built in place, because the
repository root comes before `PYTHONPATH` on `sys.path` and the compiled
module there wins. [`tests/_env.py`](tests/_env.py) handles that for the suite; from a shell,
run from another directory.

## Compare the two implementations

```bash
micropython tools/compare_graphics_run.py    # compiled vs pure, byte for byte
python tools/compare_graphics_matrix.py      # the same on every desktop interpreter it finds
micropython tools/compare_framebuf_mp.py     # MicroPython's framebuf vs lib/pygraphics/framebuf.py
```

The `micropython` runs need a build with the C module linked in, as below;
on a stock build the comparison is the pure package against itself. CI runs
the first and third on every change.

The built-in fonts live only in `lib/pygraphics/_font_8x*.py`. Each build
that compiles them into C, the firmware's and the CPython wheel's, runs
`scripts/gen_font_headers.py` to write their headers into its build folder, so
there is nothing to regenerate after you change one. The native `.mpy` leaves
them out and imports the same files when it first draws text.

## Build it into MicroPython

With MicroPython 1.29 or later, add one line to the manifest your build
uses:

```python
include("/path/to/pygraphics/manifest.py")
```

On unix that's `ports/unix/variants/standard/manifest.py`; on esp32 and rp2
it's usually `ports/<port>/boards/manifest.py`, unless your board brings its
own. Then build as usual:

```bash
cd micropython/ports/unix
make submodules && make
./build-standard/micropython -c "import pygraphics; print(pygraphics.implementation())"
```

That prints `native_cmod`. The manifest adds the C module with `c_module()`
and freezes nothing.

To leave the MicroPython tree alone, write your own manifest and pass it as
`FROZEN_MANIFEST=`. That replaces the port's default manifest, so include the
default too (`include("$(PORT_DIR)/variants/standard/manifest.py")` on unix,
`include("$(PORT_DIR)/boards/manifest.py")` on esp32), or you lose `asyncio`
and the port's other frozen modules.

Before 1.29, manifests have no `c_module()`, so use `USER_C_MODULES`. On
esp32 and rp2, point it at this repository:
`make BOARD=<board> USER_C_MODULES=/path/to/pygraphics/micropython.cmake`.
On Make ports such as unix, point it at a directory that *contains* this
repository; MicroPython builds every module it finds there, so keep that
directory to the modules you want. CI builds the unix port of MicroPython
1.28.0 this way.

MicroPython's [manifest reference](https://docs.micropython.org/en/v1.29.0/reference/manifest.html)
has more on `c_module()` and `include()`.
[omnipython-builds](https://github.com/PyDevices/omnipython-builds)
keeps ready-made manifests and boards for building several PyDevices modules
at once.

## Build it into CircuitPython

CircuitPython builds user C modules through `USER_C_MODULES` too, with
`micropython.mk` as the glue. From a CircuitPython 11 checkout:

```bash
make -C ports/unix -j VARIANT=coverage USER_C_MODULES=/path/to/pygraphics
make -C ports/raspberrypi -j BOARD=adafruit_feather_rp2040 USER_C_MODULES=/path/to/pygraphics
```

This has been built on CircuitPython 11.0.0-alpha.1 for unix, raspberrypi
(Feather RP2040) and atmel-samd (Feather M4 Express, with `CIRCUITPY_ULAB=0`
to fit in 512 KB). The atmel-samd and raspberrypi ports turn some warnings
into errors; `micropython.mk` turns them off again for this module's files
only. To build with other user C modules, list them all in the one
`USER_C_MODULES`.

## Build the wheels

cibuildwheel builds them from the settings in `pyproject.toml`: CPython on
Linux (x86_64 and aarch64), Windows, macOS (arm64 and x86_64) and Android,
and one wheel per supported Pyodide version. For the browser wheels:

```bash
pipx run cibuildwheel --platform pyodide
```

Wheels land in `wheelhouse/`.

## Build the docs

```bash
python3 -m venv .venv-docs
.venv-docs/bin/pip install -r docs/requirements.txt
.venv-docs/bin/sphinx-build -W --keep-going -b html docs docs/_build/html
```

The API reference is generated from [`pygraphics.pyi`](pygraphics.pyi) during
the build, so it describes the compiled module and the pure-Python package
together; `docs/reference/pygraphics.rst` is written for you and isn't tracked.
When you add or change a public name, change `lib/pygraphics`, the C module
and the stub, with the docstring in the stub. `tests/test_stub.py` fails when
the stub and `__all__` disagree. A name only one package has says so in its
docstring.
[`tools/sourcey-api/`](tools/sourcey-api/) generates a separate reference for
the C bindings on demand, and its README says how.

Keep guidance true for both the compiled module and the pure-Python package:
don't document an API shape that differs between them, and prefer worked
examples (off-screen rendering, dirty rectangles, hit testing, sprite blits,
gradients, text) over bare method lists.

## Releases

Each release tag `vX.Y.Z` publishes the compiled wheels to PyPI as
`omnipython-pygraphics` and the pure package to the mip index as `pygraphics`,
both at that version.

The same release carries the native module built from `natmod/`, one file per
architecture, as `pygraphics-<arch>.mpy`. `native_release` in `package.json`
names the architectures, the MicroPython release they're built against and its
`.mpy` version, and the font modules installed beside it; the Native .mpy
workflow builds each one, checks its header against that, and runs the x64 one
through the compare on the unix port. The OmniPython index serves the file that
fits a board as `pygraphics/__init__.mpy`, and omip falls back to the pure
package on a board none fits.

To build a native `.mpy`, check out the MicroPython and
[micropython-natmod](https://github.com/PyDevices/micropython-natmod) build
kit commits in [`DEPENDENCIES.lock`](DEPENDENCIES.lock). From the pygraphics
checkout, with the target compiler, `pyelftools` and `ar` installed, run

```sh
(
    set -e
    while read -r name url commit; do
        case "$name" in ''|\#*) continue ;; esac
        dir="natmod/.deps/$name"
        git init -q "$dir"
        git -C "$dir" fetch --depth 1 "$url" "$commit"
        git -C "$dir" checkout --detach FETCH_HEAD
    done < DEPENDENCIES.lock
    make -C natmod MPY_DIR=.deps/micropython ARCH=xtensawin package
)
```

`make package` stages `pygraphics/__init__.mpy` and its font modules under
`natmod/dist-xtensawin/`. Set `MPY_DIR` and `NATMOD_DIR` to use existing
checkouts of MicroPython and the kit's `natmod/` directory at those commits.
