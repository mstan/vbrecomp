<p align="center"><img src="docs/vbrecomp-logo.png" alt="VBRecomp" width="600"></p>

# vbrecomp

Static V810 (Nintendo Virtual Boy) → C recompiler + runtime + Beetle VB
oracle harness.

V810 cartridge ROM → C → native executable.

Generated code is the default execution path. In every build, player builds
included, a counted V810 interpreter fallback handles uncompiled ROM entry
points, RAM code and mod-patched code, then resumes native dispatch; the exit
report lists each miss entry as a coverage lead.
Independent cosimulation, deterministic TCP control, trace comparison and
save persistence are described in [development parity](docs/PARITY.md).

This repo holds the **framework**: the Python recompiler, the C/C++
runtime skeleton, the developer TCP server and debug ring buffers
(wtrace / fntrace / frame ring), the VIP / VSU / IRQ / timer hardware
simulation, and the Beetle VB libretro-driven oracle binary. It does
NOT contain any game ROM or game-specific generated C.

Game hosts can integrate recomp-ui and install ROM-preserving `.vbmod` packages.
The renderer and trusted-plugin APIs keep game-specific enhancements outside
VIP emulation. See [mod packages and custom renderers](docs/MODS.md).

To build a runnable cart, this framework is consumed by a per-game
"recomp" repo — e.g. [`MarioTennisVirtualBoyRecomp`](https://github.com/mstan/MarioTennisVirtualBoyRecomp).
The title pins this engine as `vbrecomp/` and supplies metadata and game hooks.
The [shared build driver](docs/TITLE_BUILD.md) accepts the original cartridge
wherever the player keeps it and generates code inside the build tree.

## Repo layout

```
recompiler/          Python V810→C recompiler tool
runtime/             C/C++ runtime + TCP debug server + ring buffers
                     (wtrace, fntrace, frame snapshots)
tools/               Python probes that talk to the runtime over TCP
                     (_ping, _wtrace_summary, _wram_diff, _fntrace_walk,
                      _worlds_decode, _framebuf_diff, _vip_diff, …)
docs/                Architecture, hardware notes, instruction status
games/               Per-game TOML configs (example files committed;
                     each real game also lives in its own per-game repo)
```

External directories (NOT in this repo — provided by the consuming
per-game repo, all gitignored at that level):

```
roms/                The cart ROM. © the cart publisher; never committed.
build/generated/     Recompiler output; regenerate locally, never commit.
beetle-vb/           Clean upstream clone of mednafen-vb-libretro.
                     Any dependency changes belong on an owned fork,
                     pinned by commit; builds never patch a working tree.
build/               CMake build dir.
```

## Platform support

The runtime builds and runs natively on **Windows (MSVC/MinGW)**, **macOS
(Apple Silicon & Intel)**, and **Linux**. There is no fiber/coroutine
dependency — the recompiled code yields cooperatively via a step-budget
counter — so no platform-specific scheduler shim is required. SDL2 provides
the window, audio, and `SDL_GameController` gamepad input on every platform
(`brew install sdl2` on macOS, the distro `libsdl2-dev` on Linux, the vendored
dev pack on Windows). Fullscreen toggles with F11 / Alt+Enter / Cmd+F.

## Build (standalone, no game)

```bash
python -m unittest discover recompiler/tests
# macOS/Linux: -G Ninja; Windows/MSYS2 as documented in the per-game README
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target vb-runtime
./build/runtime/vb-runtime --port 4390      # vb-runtime.exe on Windows
python tools/_ping.py --port 4390
```

A bare `cmake -S . -B build` is a development configuration: `VBRECOMP_DEBUG_TOOLS=ON`
(TCP debug server and development/debug wtrace/fntrace rings), `VBRECOMP_CPUHOOK=OFF`,
and build type Debug on single-config generators. The shared driver defaults
to quick player builds with no TCP server or debug rings; `--development`
enables both for review controls. CPU-hook recording remains off.
`--profile release` selects optimized player builds. Packaging builds that
profile and refuses quick trees. HLE is the default, with named `lle` and
`qa-stop` build selections. See [title builds](docs/TITLE_BUILD.md).

The commands above produce a generic `vb-runtime` linked against `no_game_linked.c`.
Pass `--rom <cartridge>` to execute entirely through the counted interpreter
fallback (no generated code is linked); the TCP server supports runtime
development without generated game code. Game hosts link generated dispatch and
use the same fallback for any miss.
The generic host requires an explicit, unique `--save PATH` for each cartridge
to load or persist native SRAM. It leaves existing default save files untouched.
Named game hosts retain automatic per-game native saves.

Initialize shared dependencies with `git submodule update --init --recursive`.
Local execution snapshots use rbengine's standalone snapshot ring. F7 opens
the twelve-slot thumbnail browser; F8 opens the rewind filmstrip. F5/F6 quick
save/load `--state-file PATH`. Interactive rewind defaults to 32 snapshots
every six frames and can be configured in Settings.
Snapshots are specific to the current build. See [local state](docs/LOCAL_STATE.md)
for state coverage, native-save protection and deterministic replay. Netplay is
not implemented.

## Build with a game

See the consuming per-game repo's README, e.g.
[`MarioTennisVirtualBoyRecomp`](https://github.com/mstan/MarioTennisVirtualBoyRecomp).

## Read these first

- [CLAUDE.md](CLAUDE.md) — project constitution. Read at session start.
- [PRINCIPLES.md](PRINCIPLES.md) — system-agnostic recomp rules.
- [DEBUG.md](DEBUG.md) — debug loop contract.
- [TCP.md](TCP.md) — debug server protocol (wtrace + fntrace included).
- [PLAN.md](PLAN.md) — phased milestones (P1 ✓ … P4 ✓ for Mario's Tennis).
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — how the pieces fit.
- [docs/HARDWARE_NOTES.md](docs/HARDWARE_NOTES.md) — V810 / VB facts.
- [docs/INSTRUCTION_STATUS.md](docs/INSTRUCTION_STATUS.md) — opcode coverage.

## Sibling projects

vbrecomp shares conventions with [`psxrecomp`](https://github.com/mstan/psxrecomp),
[`snesrecomp`](https://github.com/mstan/snesrecomp),
[`nesrecomp`](https://github.com/mstan/nesrecomp), and
[`segagenesisrecomp`](https://github.com/mstan/segagenesisrecomp). See
[LICENSE](LICENSE) for attribution.

## Licence

MIT (see [LICENSE](LICENSE)). The cart ROMs and any data derived from
them remain © their original publishers and are never included in
this repo or any of its per-game consumers' histories.

---

<p align="center">
  <sub><b>R.A.I.D. — Retro AI Development</b> · a Discord for AI-assisted retro reverse-engineering, decomp &amp; recomp</sub>
</p>

<p align="center">
  <a href="https://discord.gg/Ad9BwSzctP"><img src=".github/raid-discord.png" alt="Join the Retro AI Development (R.A.I.D.) Discord" width="200"></a>
</p>
