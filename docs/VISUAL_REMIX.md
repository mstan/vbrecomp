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
- Mode `RECOMP_REMIX_MODE_2D` for both.
- **Frame only.** Each context gets the finished picture of its eye and an
  empty sprite list and layer list every frame. See "Limits and safety" for why.
- The two eyes stay a pair. If the core returns nothing for one eye, or the
  two come back with different sizes, that present shows both eyes unremixed.
- The remixed eyes are then joined exactly like ordinary ones (the anaglyph mix
  included) and the runtime menu is drawn over the result. The picture may be
  larger than the one handed in; its place and size in the window stay those of
  the ordinary picture.
- With no remix package enabled: nothing is created, logged or observed. The
  present-time hook is one check.

`vip.c`, `vip_raster.c`, `vip_gpu_raster.cpp`, `renderer.c` and `viewport.c`
are not changed, and the adapter does not read them or guest memory: it sees
only the pixels the host was about to join and upload. Activation is the
ordinary trusted-plugin route of the mod runtime, which is not changed either.

## Limits and safety

- Presentation only. Nothing here reads or writes guest memory, advances a
  device, or is saved in a state. TCP `screenshot` without `host` and
  `source_dump` see the unmodified picture. A `host: 1` screenshot and the
  frame capture mode record what the window shows, remix included.
- **No sprite or layer list.** A Virtual Boy picture is built from up to 32
  worlds and 1024 objects, and the drawn frame sits in a double buffer while
  the game already rewrites object and character memory for the next one. The
  interface offers 5 layers and 128 sprites. The only correct description of
  the displayed frame is the per-pixel source record of `renderer.h`, which a
  title has to switch on at startup and which does not have the shape of a
  sprite list. So the adapter submits the frame alone.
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
  receives, empty lists every frame, single-eye presents, other picture sizes,
  a core that returns a larger or translucent picture, mismatched eyes, a
  declined frame, device loss on either eye, a half-failed activation, and
  shutdown. It links the adapter with nothing else of the runtime.
- `vb-visual-remix-stub`: the default link. Notice path and untouched version
  text.
- `vb-visual-remix-sample`: the public sample core, malformed, missing and
  mismatched packages, and the whole route through the real mod runtime,
  including the network rule.
- `vb-visual-remix-refusal`: the real mod runtime with no remix code linked
  refuses an enabled remix package.
- `vb-visual-remix-core`: the same adapter test against
  `RECOMP_REMIX_CORE_DIR` when one is given.
