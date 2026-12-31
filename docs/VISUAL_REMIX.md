# Visual Remix

Visual Remix is an optional presentation adapter for
[recomp-remix-api](https://github.com/RetroPortingToolKit/recomp-remix-api).
A remix changes the finished picture only. It is off by default twice over: the
adapter is not compiled unless a build asks for it, and a build that has it does
nothing until a player enables a remix package on the Mods page.

## Building

```sh
python vbrecomp/tools/build_game.py --game-root . --rom /path/to/original.vb --visual-remix
```

or, for a plain CMake configure, `-DVBRECOMP_VISUAL_REMIX=ON`. Add
`--remix-core-dir <path>` (CMake: `-DRECOMP_REMIX_CORE_DIR=<path>`) to link a
core.

The option needs the `external/shared-cores/recomp-remix-api` submodule. No
other build needs it, and it is not part of the shared-core list in
`cmake/VbSharedServices.cmake` or `shared-core-pins.json`. If it is missing,
configuring stops with the command to run:

```sh
git submodule update --init external/shared-cores/recomp-remix-api
```

A build without the option contains none of the adapter and needs no extra
checkout. With the option, one of three implementations is linked at build time:

| Setting | Linked | Effect |
| --- | --- | --- |
| (default) | `recomp-remix-api::stub` | No core. An enabled remix package prints one notice and the game runs normally. |
| `VBRECOMP_REMIX_SAMPLE_CORE=ON` | `recomp-remix-api::sample_core` | Small public CPU sample, for tests. |
| `RECOMP_REMIX_CORE_DIR=<path>` | the core at that path | A core built from that source tree. A wrong path stops configuring. |

Configuring prints which one was chosen, for example
`vbrecomp: Visual Remix linked: recomp-remix-api::stub`. There is no runtime
library loading, no search path, no environment variable, no `vbrecomp.cfg` key
and no command-line switch of the game.

License note: the adapter and its tests are MIT like the rest of the engine.
The game executable also contains the package manager under PolyForm
Noncommercial 1.0.0 (`runtime/licenses/snes-mod-runtime.txt`) and Blip_Buffer
under LGPL 2.1 or later. Neither is GPL, so a core under another license can be
linked, but a build you distribute still has to meet both: noncommercial use,
and the LGPL terms for Blip_Buffer.

## Packages

A remix is a data-only `.vbmod` package: a normal `manifest.toml` plus a
`remix.json` (and its data files) at the package root, as described in
recomp-remix-api's `docs/REMIX_PACKAGE_FORMAT.md`. The manifest names the
trusted plugin `vbrecomp.visual_remix`:

```toml
[[target]]
game_id = "marios-tennis"
rom_sha256 = "..."

[[feature]]
id = "visual-remix"
name = "Visual Remix"
group = "Video"
default_enabled = false

[[plugin]]
feature = "visual-remix"
id = "vbrecomp.visual_remix"
```

The usual package rules in [MODS.md](MODS.md) apply unchanged: the target must
match the game ID and the SHA-256 of the original ROM, the archive carries no
code, and an executable built without the adapter refuses the enabled package
before the game starts ("The executable does not provide this trusted plugin")
instead of ignoring it.

The `game_id` in `remix.json` is the title's `id` from `game-build.json`, the
same one the mod catalog is bound to. The remix core checks it again and fails
closed on a malformed file, an unsupported version or a path that leaves the
package. Each such failure prints one line and the game runs normally.

## What the adapter does

The Virtual Boy shows a left and a right eye picture. The host renders each eye
on its own (384x224, or wider with Widescreen) and only afterwards joins them
according to the Display mode: single eye, stacked, side by side or red/cyan
anaglyph. The adapter works on the eye pictures, before they are joined:

- One remix context per eye, left and right. Both are created from the same
  package and the same `remix.json`. If either cannot be created, neither is.
  In single-eye mode only the left context receives pictures.
- Mode `RECOMP_REMIX_MODE_3D` for both.
- **Picture and depth.** Each context gets the finished picture of its eye and,
  with it, the stereo depth of every pixel of that same picture and the mask of
  its unlit pixels. See "Stereo depth" and "Black stays black" below. No sprite,
  layer or draw list; "Limits and safety" says why.
- The two eyes stay a pair. If the core returns nothing for one eye, or the
  two come back with different sizes, that present shows both eyes unremixed.
- The remixed eyes are then joined exactly like ordinary ones (the anaglyph mix
  included) and the runtime menu is drawn over the result. The picture may be
  larger than the one handed in; its place and size in the window stay those of
  the ordinary picture.
- With no remix package enabled: nothing is created, logged or observed. The
  present-time hook is one check.

`vip.c`, `vip_raster.c`, `vip_gpu_raster.cpp` and `renderer.c` are not changed.
`viewport.c` can also record parallax while it replays a frame, see below. The
adapter reads the captured inputs of finished drawing and the displayed
framebuffer, never the guest memory a game is working on. Activation is the
ordinary trusted-plugin route of the mod runtime, which is not changed either.

## Stereo depth

The Virtual Boy has no depth buffer, but its two pictures are drawn from facts
about depth: every world, background row and object says how far apart the two
eyes see it. `vb_remix_depth.cpp` turns that into the depth of each pixel.

- While a remix is active, `viewport.c` keeps the inputs of each drawn block of
  eight rows, as it already does for Widescreen and the GPU raster. At a present
  the displayed frame is replayed from them, once per eye shown, in the drawing
  order and with the transparency of the hardware. The replay records which
  world won each pixel and its parallax: right eye position minus left eye
  position, in native pixels.

  | Drawn by | Parallax |
  | --- | --- |
  | Normal world | `2 * (GP - MP)` |
  | H-bias world | the same, minus the difference of the row's two bias values |
  | Affine world | `2 * GP - MP` of the row |
  | Object | `2 * JP` |
  | Sprite added by a Widescreen mod | distance to the same sprite of the other eye |

- **Checked, not assumed.** The replay counts only if its picture equals the
  displayed framebuffer pixel for pixel, in every eye shown. The wide picture of
  a Widescreen mod is that replay itself.
- Parallax maps to depth by a fixed rule, so a surface keeps its depth from
  frame to frame and has the same one in both eyes. Zero, the plane of the
  screen, is depth 0.125. What stands out of the screen goes down to 0 at -32
  pixels, what lies behind it goes up to 1 at +32. The rule is a choice: the
  hardware gives distances between the eyes, not meters.
- Pixels no world drew (the backdrop) have depth 1. One that touches a drawn
  pixel, corners included, takes the nearest depth it touches, so that a core
  which filters depth does not see the far plane at the edge of the art.
- Black pixels that a world did draw are part of that world. They cover what is
  behind them, exactly as they do on the hardware.
- **Flat pictures.** Depth is 0 everywhere, in both eyes, when all drawn pixels
  have the same parallax (menus and notices), when nothing is drawn, when the
  game changed the framebuffer itself, while video or override artwork is
  shown, and until the first complete frame after the remix was switched on.
- Colors play no part in any of this. A color mod changes the picture only.

## Black stays black

On this display black is not a color. Level 0 of the framebuffer lights no LED,
so the pixel is simply dark, and games use that: the backdrop is dark, and edges
and unused strips are hidden in the dark. Fog or light on such a pixel would
light something the hardware never shows.

The adapter therefore submits every pixel at level 0 in `hud_mask_argb`, the
protected mask of the interface. The core leaves those pixels as they are and
works on the lit ones only. The levels come from the displayed framebuffer, or
from the replay for a wide picture. That holds for flat pictures and for frames
a game painted itself too. It never looks at the finished color, so a color mod
does not change which pixels count as unlit. Pictures that are not VIP drawing
(video, override artwork) have no mask.

A near depth for unlit pixels instead of the mask was tried and is worse: light
and filters still put a grey edge around the art.

## Why depth and not layers

The layer list of the interface holds 5 layers, a
frame can use 32 worlds, and one H-bias world, affine world or object group can
span many depths. Layers would have to merge worlds and would lose the parallax
inside them. Depth describes every pixel of the finished picture as it is.

## Limits and safety

- Presentation only. Nothing here reads or writes guest memory, advances a
  device, or is saved in a state. TCP `screenshot` without `host` and
  `source_dump` see the unmodified picture. A `host: 1` screenshot and the
  frame capture mode record what the window shows, remix included.
- **No status bar mask.** Only unlit pixels are protected. Nothing in the hardware state says that a world is a status
  bar, and the adapter does not guess from position or colors. A status bar is
  usually drawn at or in front of the screen plane, so it gets a near depth.
- **No sprite or layer list**, see "Stereo depth".
- Games that draw into the framebuffer themselves have flat pictures.
- Tried in one game, Virtual Boy Wario Land: title, opening scenes and the first
  stage, with one eye, with both eyes, and with its Widescreen and color mods,
  on macOS and Windows, with a package that uses strong fog.
  Other games are not tested.
- The depth costs one extra replay per eye and present on the CPU, on top of
  the core. Without an active remix nothing is replayed or captured for it.
- **CPU picture only.** While a remix package is enabled the host uses the CPU
  picture instead of the high resolution GPU raster, the same way it does for a
  color renderer or the anaglyph mode. The eye pictures a core receives are at
  native resolution. The Internal resolution setting has no effect meanwhile.
- A pack cannot tell the two eyes apart. The interface has no eye field, so
  the same `remix.json` drives both contexts.
- The save state and rewind browser draws its own panel, which is not remixed.
- The Window scale setting sizes the window from the uploaded picture, so with
  a core that returns a larger picture one scale step is a larger window.
- Network matches: the engine negotiates the mod set between racers, so an
  enabled remix package is accepted there like any other. The remix itself
  never activates in a network match; one line says it is off. The runtime
  menu already refuses to change mods during a match.
- Like every package, an enabled remix package is part of the mod identity,
  which save states check. A state made with a different package selection is
  refused by that existing rule. Cartridge saves are not affected.
- If the core loses its GPU device, the adapter logs
  `[vb_remix] Visual Remix disabled after GPU device loss. Running normally.`
  once, drops the remix for both eyes and keeps presenting the normal picture.
- The engine shows no build or game version to the player, so nothing gains a
  core tag. `vb_remix::format_build_version` is there for a title that does:
  with a core it appends `+<tag>`, with no core it returns the caller's text
  untouched. The network lobby's compatibility string is deliberately left
  alone.
- The remix contexts are destroyed before the window and its renderer.
- The notices above go to stderr only. There is no Mods page notice yet.

## Tests

`runtime/tests/visual_remix` builds with the option and `BUILD_TESTING=ON` and
runs under `ctest`:

- `vb-visual-remix-capture`: a recording core. One context per eye, what each
  receives, one depth per picture, a flat one when there is none, the unlit
  mask, single-eye presents, other picture sizes,
  a core that returns a larger or translucent picture, mismatched eyes, a
  declined frame, device loss on either eye, a half-failed activation, and
  shutdown. It links the adapter with nothing else of the runtime.
- `vb-visual-remix-depth`: the depth from the real replay in `viewport.c`. Each
  kind of world draws a marker, and its depth has to match the distance between
  the marker in the left and the right picture. The unlit mask has to match the
  displayed levels exactly. Also the displayed buffer and
  not the hidden one, a framebuffer changed by the game, flat pictures, and a
  wide picture with moved and added sprites. `vb-viewport-jobs` checks that
  recording parallax changes no other output.
- `vb-visual-remix-stub`: the default link. Notice path and untouched version
  text.
- `vb-visual-remix-sample`: the public sample core, malformed, missing and
  mismatched packages, and the whole route through the real mod runtime,
  including the network rule.
- `vb-visual-remix-refusal`: the real mod runtime with no remix code linked
  refuses an enabled remix package.
- `vb-visual-remix-core`: the same adapter test against
  `RECOMP_REMIX_CORE_DIR` when one is given.
