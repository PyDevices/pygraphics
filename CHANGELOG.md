## v0.5.1rc2 (2027-01-01)

- Release workflows: shared publishing-v42 and release verification (#165)

## v0.5.1rc1 (2027-01-01)

- FrameBuffer: compile on CircuitPython ESP32 again (#163)
- Gate: count other jobs named gate or evaluate (#162)
- Gate: decide from events and never hold a runner while other checks wait (#161)

## v0.5.0 (2027-01-01)

- natmod: build with micropython-natmod v0.2.1, which refuses another object representation (#159)
- pygraphics package: describe its native parts as well as pure Python (#158)
- natmod: build with the micropython-natmod v0.1.0 kit (#156)
- CI: a gate job that waits for every other check (#155)
- ci: bump pypa/cibuildwheel from 4.3.5 to 4.4.0 in the actions group (#153)
- Publishing: require the selected PyGraphics release tag before building (#154)
- line: an end point at INT_MAX or INT_MIN no longer hangs it (#152)
- FrameBuffer: faster scaled RGB565 sprites; blit_batch draws shapes (#150)
- FrameBuffer: blit_batch draws sprites in one call; RGB565 blends faster (#149)

## v0.4.0 (2026-12-28)

- CI: a Release pull request runs the release check, not the full suite (#146)

## v0.3.1rc7 (2026-12-25)

- pygraphics: scale_buffer resizes a pixel buffer by nearest pixel (#144)

## v0.3.1rc6 (2026-12-23)

- packaging: CPython 3.15 wheels (#142)

## v0.3.1rc5 (2026-12-23)

- wheels: build and test macOS arm64 and x86_64 (#139)

## v0.3.1rc4 (2026-12-21)

- Native releases: attach object representation evidence (#136)

## v0.3.1rc3 (2026-12-21)

- FrameBuffer: blit_blend draws a sprite through its own alpha, scaled and turned (#134)
- Roadmap: blit a picture through its own transparency (#133)

## v0.3.1rc2 (2026-12-16)

- pygraphics: build native modules with the shared MicroPython kit (#131)
- pygraphics: RGB888 is 16; PNG saves pass the format straight to pngio (#130)

## v0.3.1rc1 (2026-12-09)

- Release workflows: wait until the library index records each release (#128)

## v0.3.1.dev0 (2026-12-07)

- Any canvas: native blit, areas=False and ClippedCanvas.scroll (#126)

## v0.3.0 (2026-12-04)

- build: license as a classifier, so older setuptools build the extension (#124)
- ClippedCanvas: every shape call stays inside the clip (#118)

## v0.2.3.dev0 (2026-12-03)

- natmod: each release carries the native module for five architectures (#115)
- natmod: blit copies rows 5 times faster on ESP32 boards (#116)
- pygraphics: PNG loads too, through pngio; files as paths, bytes or streams (#113)
- natmod: link xtensawin from one merged object
- arc, polygon: convert angles the way the pure-Python package does
- natmod: ignore the linker's per-architecture cache
- natmod: build pygraphics as a native .mpy for stock MicroPython

## v0.2.2 (2026-12-02)

- gfx_module_mp: comment names OmniPython firmware (#111)
- tools: sourcey-api points at omnipython.org/pygraphics (#110)
- examples and PNG message name OmniPython board packages and firmware (#109)

## v0.2.1 (2026-11-26)


## v0.2.1rc1 (2026-11-25)


## v0.2.1.dev0 (2026-11-22)

- FrameBuffer: areas=False draws without making an Area per call (#105)

## v0.2.0 (2026-11-17)

- Publishing: callers move to publishing-v31, which uploads to PyPI alone (#102)
- Install lines name PyPI (#101)

## v0.1.7.dev3 (2026-11-17)

- Publishing: every release also goes to PyPI (#99)
- Docs: Bit World as pygraphics' showcase (#98)
- Release workflows: pinned to publishing-v28 (#97)

## v0.1.7.dev2 (2026-11-17)

- poly: a filled polygon with crossing edges draws the same pixels in every build (#95)

## v0.1.7.dev1 (2026-11-17)

- poly: a filled polygon draws however many vertices it has (#92)
- Docs: live demos use the omnipython-live-demo class the theme styles (#91)

## v0.1.6 (2026-11-15)

- Install docs: use omip and lib.omnipython.org (#82)
- package.json: the Python package says it stands in for the C module (#81)
- FrameBuffer: build on MicroPython's C framebuf, not the bundled copy (#80)

## v0.1.5 (2026-11-13)

- blit_rect: a display driver's own blit_rect takes the whole rectangle (#78)

## v0.1.4 (2026-11-13)

- FrameBuffer: blit copies whole rows when the formats match (#76)

## v0.1.3 (2026-11-13)

- blit_rect: pure Python clips to the canvas like the compiled module (#74)

## v0.1.3.dev1 (2026-11-13)

- FrameBuffer: blit_alpha tints a colour through an 8-bit alpha mask (#71)
- CI: build the MicroPython module test on v1.29.0 (#70)
- Type stub: Area equality takes any object, and CI runs mypy on the stub (#68)
- pygraphics: a type stub for editors, and a Reference section built from it (#67)
- Docs: Raspberry Pi 5 should take the aarch64 wheel; reports welcome (#66)

## v0.1.3.dev0 (2026-11-07)

- Wheels for Linux on ARM64, such as 64-bit Raspberry Pi OS (#64)
- Style check: fail a pull request on the mechanical style rules (#63)
- LICENSE: copyright Brad Barnett, as the file headers say (#62)
- Docstrings: Google sections and cross-references; licence headers on every file (#61)
- Roadmap: the native-module kit's remaining pieces (#60)
- AGENTS.md: say how examples are written (#59)

## v0.1.2 (2026-10-29)


## v0.1.2rc1 (2026-10-29)

- Point at PyDevices/gallery (#56)
- Examples: graphics, framebuffer, font, PBM and BMP examples (#55)
- Shorten AGENTS.md to tips; move the docs guidance into CONTRIBUTING (#54)
- Docs: link the repo paths the prose names (#53)
- Ignore site/, the mkdocs build output (#52)
- Docs: restructure to Get started, Guides, Reference, How it works (#51)
- Docs: Sphinx on the shared pydevices-docs package, in place of MkDocs (#45)
- Pure package: save, export and from_file work on MicroPython (#50)
- README: TestPyPI's current release is 0.1.1 (#49)
- Adopt publishing-v17: the empty macOS wheel cell uploads nothing instead of failing (#48)
- Adopt publishing-v16: the macOS wheel cell builds nothing instead of failing (#47)

## v0.1.1 (2026-10-22)

- Adopt publishing-v15: a release also asks the library index to rebuild (#44)
- CircuitPython builds pygraphics as a user C module only (#43)

## v0.1.0 (2026-10-08)

- Build as a user C module in CircuitPython too (#41)
- Add ROADMAP.md for planned work (#40)
- Release PRs from publishing-v13: the description says what the PR changes and what merging does

## v0.0.42rc1 (2026-10-07)

- PNG saves go through pngio; remove pygraphics' own encoder (#38)

## v0.0.41 (2026-10-06)

- encode_png: RGB565 framebuffer to PNG (#36)

## v0.0.40 (2026-09-27)

- blit: accept MicroPython's tuple source in the bounding box (#34)

## v0.0.39 (2026-09-24)

- README: add this module to your own MicroPython build with one include() line (#32)
- Docs: current releases are on TestPyPI; PyPI holds an older release parked to reserve the name (#31)
- docs: add pygraphics newcomer guide (#30)
- Docs: build with other modules through manifests and apply scripts, not cmods
- CircuitPython: compile the build stamp there too (#29)
- manifest: name this repo's C module with c_module() (MicroPython 1.29)
- Every pygraphics build says which pygraphics it is (#28)
- Cold-eyes #23: record the four pure-only entry points, tier the platform claims, and put MicroPython in CI
- Drop Python 3.10
- Remove the Documentation placeholder: it cannot release the orphan
- Restore the Documentation path to release the orphaned queued run
- --dry-run now checks the anchors it claims it would insert after
- --status exits nonzero when the tree is not in the applied state
- Make tests/_env.py and the parity tool importable on MicroPython
- Describe the aggregator workspace by role, not by repo name
- ci: bump the actions group across 1 directory with 2 updates (#19)
- docs theme: the header bar takes a deeper cyan
- docs theme: the Instrument palette
- docs theme: extra.css is now synced from dotgithub
- docs theme: drop the dead .color-swatch rule
- docs(theme): consolidate every color into the token blocks

## v0.0.38 (2026-08-29)


## v0.0.38.dev1 (2026-08-29)

- Adopt publishing-v6 (MIP second-publication race fix)
- Fix stale and broken claims in README and installation docs
- Grant publishing-v5's permission ceiling (assets + OIDC)
- Adopt publishing-v5 and release-PR automation (Phase 1 batch 1)
- Use direct WebAssembly host for documentation demos
