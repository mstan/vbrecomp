# Shared component notices

- vbrecomp and recomp-ui retain their own license texts.
- Shared audio, input, diagnostics, mod, presentation and persistence components
  retain the notices from their pinned source repositories under `dependencies/`.
- The VSU implementation derives from Beetle/Mednafen; see `Beetle-GPL-2.0.txt`.
- Blip_Buffer by Shay Green is LGPL 2.1 or later. Its source notice is retained in
  `runtime/src/Blip_Buffer.c` and `runtime/include/blip/` in the framework sources.
- Lato, Noto and OpenMoji retain the included font notices and license grants.
- MinGW CRT, GCC support libraries and winpthreads retain the grants in `crt/`,
  `gcc-libs/` and `winpthreads/` when those libraries are bundled.
- Each game's artwork retains its separate `assets/GAME-ART-NOTICE.md`.

Exact source dependency commits and notice hashes are recorded in the package's
`dependency-sources.json`.
