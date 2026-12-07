# Title metadata

The title's top-level CMake file includes `cmake/VbGame.cmake` and calls
`vb_add_game()`. The engine owns generation, compiler policy, source groups,
test target wiring, artwork/mod staging and packaging. Titles supply data,
their own hook bodies and any cartridge-specific data generator.

## Identity and hook sources

`game-build.json` requires `module`, `id`, `title`, `executable`, `sha256`,
`crc32`, `region`, `players`, `internal_scale` and `cover`. Current titles use
4x internal scale. This is a presentation default; existing saved choices remain
authoritative. Compiler quality is always the engine's quick/review/release selection.
Use `--profile review --development` for optimized native QA with TCP controls;
player packages require `--profile release` with developer tools and rings off.

- `module` names the generated C module and its `<module>.toml` discovery data.
- `sha256` and `crc32` identify the unchanged supported cartridge.
- `sources` lists title-relative hook source files linked into the runtime.
- `identity_sources` lists additional headers or data that bind snapshots to the
  current title implementation. Metadata and listed hook sources are also hashed.
- `netplay` is a build-time capability, false unless the title provides its own
  gameplay hooks. The engine owns network hosting, transport and mod adoption.
- `branch_rules: true` makes runtime branch-rule hooks available to title mods
  in PLAYER and developer builds. Developer TCP editing remains developer-only.

The obsolete `ui_option` and `rom_option` mirror fields are not needed. The
shared frontend and original-ROM argument are engine properties.

## Widescreen and Display

A title that implements a wider projection declares:

```json
"widescreen": {
  "package": "title-widescreen",
  "version": "1.0.0",
  "description": "Extend the supported gameplay view."
}
```

The engine supplies the Widescreen catalog, default-on selection, Fit to screen,
16:9, 21:9 and 32:9 options. Off restores the native 384x224 picture. It initializes
the shared presentation implementation from source-local `VB_GAME_WIDESCREEN_*`
definitions. The title registers its scene capture/classification/projection and
any entity-bound hooks through `presentation.h`. It carries no private catalog
or aspect parser. Keep an existing package/version when preserving saved choices.

Every title receives the shared Display feature without metadata: Single eye
(default), Stacked, Red/cyan anaglyph and Side by side. Runtime initialization
creates the shared catalogs in the writable mod directory.

## Derived title data

`generators` declares scripts that derive title-specific data from the player's
original ROM. The shared `prepare_game.py` runs them after cartridge code exists.
Each entry has `script`, `args`, `inputs` and `outputs`:

```json
"generators": [{
  "script": "tools/derive_text.py",
  "args": ["--rom", "{rom}", "--generated-dir", "{generated}"],
  "inputs": ["text/translation.json"],
  "outputs": ["translated_text.h"]
}]
```

Arguments support `{rom}`, `{game}`, `{engine}` and `{generated}`. Scripts and
inputs stay inside the title; outputs stay inside the build tree's generated
directory. The engine stamps the declared inputs, script, original ROM and code
generation recipe, so unchanged data is reused. Declared inputs trigger CMake
reconfiguration, and generated outputs join the runtime's snapshot identity.

The generator does not build or package the game. The single mod packer processes
each current `mods/*/manifest.toml`. Original cartridge asset bytes must be read
from the player's image at runtime, rather than emitted into compiled data.
`VbRomHashPatch` and `vb_rom_patch_select_hashed()` provide deferred SHA guards:
after the host verifies the ROM, the engine captures original spans for exact
transactional application and restoration. Committed custom text remains title
data; original source spans do not need to be compiled into a program.

## Reusable hook bodies and developer tests

`libraries` is an optional array of `{name, sources}` source groups. The engine
creates a static library with shared compiler/include policy and links it into
the runtime. This lets existing title test bodies reuse gameplay hooks without
duplicating a build pipeline.

`tests` is optional and used only with `BUILD_TESTING` enabled. Each item names
`name` and `sources`; the target is `<name>-test`. Optional fields are:

- `libraries`: source-group target names to link.
- `runtime_sources`: filenames under the engine's `runtime/src`.
- `definitions`: compile definitions specific to the test body.
- `args`: CTest arguments, supporting `{game}`, `{engine}`, `{generated}` and
  `{build}` path substitutions.
- `register: false`: build a manual fixture tool without registering a CTest
  command that lacks its externally supplied inputs.
- `generated: true`: include this title's code from `VBRECOMP_GENERATED_DIR`.
  Such targets additionally require `VBRECOMP_BUILD_GENERATED_TESTS=ON`.

The ordinary build driver disables tests. These declarations preserve existing
developer targets; they do not add a suite or an acceptance gate to player builds.
