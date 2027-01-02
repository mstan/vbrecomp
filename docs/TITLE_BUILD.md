# Shared title builds

Every title uses the same original-ROM build driver on Windows, Linux and
macOS. Initialize the recursive submodules first. Python 3.11+, CMake, Ninja,
a C/C++ compiler and SDL2 development files are required. On Windows use
PowerShell and MinGW; on Linux install your distribution's SDL2 development
package; on macOS install CMake, Ninja and SDL2 with Homebrew.

From the title checkout:

```sh
python vbrecomp/tools/build_game.py --game-root . --rom /path/to/original.vb
```

On Windows the adapter accepts `-GameRoot . -Rom <original.vb>`:
`vbrecomp/tools/build_game.ps1`. Linux and macOS may invoke
`bash vbrecomp/tools/build_game.sh` with the same arguments as the Python
driver. A nonstandard Homebrew prefix can be supplied in `CMAKE_PREFIX_PATH`.
macOS builds accept `--arch arm64`, `--arch x86_64` or `--arch universal`;
the installed SDL2 must support the requested architectures.

The engine owns `VBRECOMP_BUILD_PROFILE`: `quick` is the default and uses
lighter optimization for iteration and review; `release` uses the compiler's
full Release optimization. Titles never choose a compiler profile. Both use
native HLE by default and keep the counted interpreter fallback linked.
`--execution lle` selects the interpreter reference build and disables native
device shortcuts; `--execution qa-stop` is a deliberate developer build that
stops on a dispatch miss. Neither is a player package. Runtime switches do
not select LLE in an HLE build.

Player builds have no debug rings or TCP listener. `--development` enables
both, and supports the runtime's dedicated pause/resume controls. CPU-hook
recording stays off unless explicitly configured for development. A bare
standalone CMake configure retains its Debug/developer configuration.

Gameplay input recording is separate: its visible Diagnostics mod remains
available in player builds, is enabled by default and honors a saved on/off
choice. It does not require developer rings or the listener.

`--build` chooses a reusable build directory. Generated cartridge code and
its input recipe are written under that tree, never into tracked source.
The original cartridge is read-only input. Unchanged generation is reused;
the shared compiler cache uses `CCACHE_DIR` when ccache is installed.
`--ui` can select a development UI checkout. The driver's engine location
provides the explicit engine override used to review a pending engine PR;
committed title pins still name default-branch commits and must be updated
to the merged engine commit before a title PR merges.

A title's top-level CMake includes `cmake/VbGame.cmake` and calls
`vb_add_game()`. `game-build.json` declares identity, original-ROM hash and
CRC, region, controller count, internal scale, artwork, netplay opt-in and
hook/identity source paths. The engine discovers `mods/*/manifest.toml`,
packs and stages them, and provides the Mods page and cover copy.
Title-specific hooks and source content stay in the title.
Optional Widescreen, derived-data generators, reusable hook source groups and
existing developer tests use the [metadata extension points](TITLE_METADATA.md).

The local packaging entry is `tools/package_game.py --game-root <title>
--rom <original.vb> --version <X.Y.Z> --out <directory>`. Choose an unused
release version. It builds the optimized release
setting. `--skip-build` still rejects a quick, diagnostic or LLE tree.
Packaging does not publish. Published packages require committed default
sources and the normal source/archive review. Linux uses a single-file AppImage
and writable per-user configuration, mods and saves. It holds every library the
game loads that an Ubuntu 22.04 desktop may lack. Build it on Ubuntu 22.04, or
the package check refuses it. Windows uses a ZIP. macOS packaging
creates an `.app` ZIP and additionally needs `dylibbundler` and `codesign`.
The macOS source path requires validation on a Mac before shipping an asset.
