"""One original-cartridge build command for every Virtual Boy title and host."""
import argparse
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

ENGINE = Path(__file__).resolve().parents[1]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--game-root', required=True, type=Path)
    p.add_argument('--rom', required=True, type=Path)
    p.add_argument('--build', type=Path)
    p.add_argument('--ui', type=Path)
    p.add_argument('--profile', choices=['quick', 'review', 'release'], default='quick',
                   help='review retains optimized Release flags; add --development for QA controls')
    p.add_argument('--execution', choices=['hle', 'lle', 'qa-stop'], default='hle')
    p.add_argument('--development', action='store_true')
    p.add_argument('--no-ui', action='store_true')
    p.add_argument('--jobs', type=int, default=3)
    p.add_argument('--toolchain', type=Path)
    p.add_argument('--arch', choices=['arm64', 'x86_64', 'universal'])
    p.add_argument('--visual-remix', action='store_true',
                   help='build the optional Visual Remix adapter (docs/VISUAL_REMIX.md)')
    p.add_argument('--remix-core-dir', type=Path,
                   help='remix core source tree to link; implies --visual-remix')
    args = p.parse_args()
    if args.jobs < 1:
        p.error('--jobs must be positive')
    if args.profile == 'release' and (args.development or args.execution != 'hle'):
        p.error('Release builds use HLE with developer tools and rings off')
    root = args.game_root.resolve(strict=True)
    rom = args.rom.resolve(strict=True)
    build = (args.build or root / ('build-' + args.profile)).resolve()
    ui = (args.ui or root / 'recomp-ui').resolve()
    data = json.loads((root / 'game-build.json').read_text(encoding='utf-8'))
    build.mkdir(parents=True, exist_ok=True)
    environment = os.environ.copy()
    if 'CCACHE_DIR' not in environment:
        cache = Path(environment.get('XDG_CACHE_HOME',
                     environment.get('LOCALAPPDATA', str(Path.home() / '.cache'))))
        environment['CCACHE_DIR'] = str(cache / 'vbrecomp' / 'ccache')
    configure = [shutil.which('cmake') or 'cmake', '-S', str(root), '-B', str(build), '-G', 'Ninja',
                 '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF',
                 '-DVBRECOMP_ROOT=' + str(ENGINE), '-DRECOMP_UI_ROOT=' + str(ui),
                 '-DCMAKE_PROJECT_INCLUDE=' + str(ENGINE / 'cmake/VbBuildProfile.cmake'),
                 '-DVBRECOMP_ROM=' + str(rom),
                 '-DVBRECOMP_GENERATED_DIR=' + str(build / 'generated'),
                 '-DVBRECOMP_BUILD_PROFILE=' + args.profile,
                 '-DVBRECOMP_EXECUTION_PROFILE=' + args.execution,
                 '-DVBRECOMP_DEBUG_TOOLS=' + ('ON' if args.development else 'OFF'),
                 '-DVBRECOMP_DEBUG_RINGS=AUTO', '-DVBRECOMP_CPUHOOK=OFF',
                 '-DVBRECOMP_UI=' + ('OFF' if args.no_ui else 'ON'),
                 '-DPython3_EXECUTABLE=' + sys.executable,
                 '-DBEETLE_VB_ROOT=' + str(build / 'oracle-not-requested')]
    remix_core = args.remix_core_dir.resolve(strict=True) if args.remix_core_dir else None
    configure += ['-DVBRECOMP_VISUAL_REMIX=' + ('ON' if args.visual_remix or remix_core else 'OFF'),
                  '-DRECOMP_REMIX_CORE_DIR=' + (str(remix_core) if remix_core else '')]
    if data.get('ui_option'):
        configure.append('-D' + data['ui_option'] + '=' + ('OFF' if args.no_ui else 'ON'))
    if data.get('rom_option'):
        configure.append('-D' + data['rom_option'] + '=' + str(rom))
    if platform.system() == 'Windows':
        toolchain = (args.toolchain or Path('C:/msys64/mingw64/bin')).resolve(strict=True)
        environment['PATH'] = str(toolchain) + os.pathsep + environment['PATH']
        configure[0] = str(toolchain / 'cmake.exe')
        configure += ['-DCMAKE_C_COMPILER=' + str(toolchain / 'gcc.exe'),
                      '-DCMAKE_CXX_COMPILER=' + str(toolchain / 'g++.exe'),
                      '-DCMAKE_MAKE_PROGRAM=' + str(toolchain / 'ninja.exe')]
    elif args.arch:
        if platform.system() != 'Darwin':
            p.error('--arch is a macOS option')
        configure.append('-DCMAKE_OSX_ARCHITECTURES=' +
                         ('x86_64;arm64' if args.arch == 'universal' else args.arch))
    subprocess.run([sys.executable, str(ENGINE / 'tools/prepare_game.py'), '--game-root', str(root),
                    '--rom', str(rom), '--out', str(build / 'generated')], env=environment, check=True)
    subprocess.run(configure, env=environment, check=True)
    subprocess.run([configure[0], '--build', str(build), '--parallel', str(args.jobs)],
                   env=environment, check=True)
    for target in data.get('extra_targets', []):
        subprocess.run([configure[0], '--build', str(build), '--target', target,
                        '--parallel', str(args.jobs)], env=environment, check=True)
    if platform.system() == 'Windows':
        from release_common import copy_dll_closure
        runtime = build / 'vbrecomp/runtime'
        copy_dll_closure(runtime / (data.get('executable', root.name) + '.exe'), runtime, toolchain)
    print('Built', root.name, args.profile, args.execution, 'in', build)


if __name__ == '__main__':
    main()
