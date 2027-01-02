"""One original-cartridge build command for every Virtual Boy title and host."""
import argparse
import os
from pathlib import Path
import platform
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "external/shared-cores/recomp-platform-core"))
from recomp_project import checkout, project_data
from recomp_build import build_command, build_environment, configuration, configure_command
from recomp_toolchain import cmake_compilers, executable, prepend_path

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
    p.add_argument('--jobs', type=int, default=os.getenv('CMAKE_BUILD_PARALLEL_LEVEL') or 3)
    p.add_argument('--toolchain', type=Path)
    p.add_argument('--arch', choices=['arm64', 'x86_64', 'universal'])
    args = p.parse_args()
    if args.jobs < 1:
        p.error('--jobs must be positive')
    if args.profile == 'release' and (args.development or args.execution != 'hle'):
        p.error('Release builds use HLE with developer tools and rings off')
    root = args.game_root.resolve(strict=True)
    rom = args.rom.resolve(strict=True)
    build = (args.build or root / ('build-' + args.profile)).resolve()
    ui = checkout(root, 'recomp-ui', args.ui)
    data = project_data(root, 'game-build.json')
    build.mkdir(parents=True, exist_ok=True)
    environment = build_environment(args.jobs)
    if 'CCACHE_DIR' not in environment:
        cache = Path(environment.get('XDG_CACHE_HOME',
                     environment.get('LOCALAPPDATA', str(Path.home() / '.cache'))))
        environment['CCACHE_DIR'] = str(cache / 'vbrecomp' / 'ccache')
    toolchain = None
    if platform.system() == 'Windows':
        toolchain = (args.toolchain or Path('C:/msys64/mingw64/bin')).resolve(strict=True)
        environment = prepend_path(environment, toolchain)
    cmake = executable('cmake', bin_dir=toolchain, env=environment)
    configure = ['-DBUILD_TESTING=OFF',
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
    if platform.system() == 'Linux':
        # libGL.so.1, which every desktop has, instead of libOpenGL.so.0.
        configure.append('-DOpenGL_GL_PREFERENCE=LEGACY')
    if data.get('ui_option'):
        configure.append('-D' + data['ui_option'] + '=' + ('OFF' if args.no_ui else 'ON'))
    if data.get('rom_option'):
        configure.append('-D' + data['rom_option'] + '=' + str(rom))
    if toolchain:
        configure += cmake_compilers(bin_dir=toolchain, build=build, cc='gcc.exe', cxx='g++.exe', ninja='ninja.exe')
    elif args.arch:
        if platform.system() != 'Darwin':
            p.error('--arch is a macOS option')
        configure.append('-DCMAKE_OSX_ARCHITECTURES=' +
                         ('x86_64;arm64' if args.arch == 'universal' else args.arch))
    subprocess.run([sys.executable, str(ENGINE / 'tools/prepare_game.py'), '--game-root', str(root),
                    '--rom', str(rom), '--out', str(build / 'generated')], env=environment, check=True)
    subprocess.run(configure_command(cmake, root, build, configure, config=configuration(args.profile),
                                     env=environment), env=environment, check=True)
    subprocess.run(build_command(cmake, build, jobs=args.jobs), env=environment, check=True)
    for target in data.get('extra_targets', []):
        subprocess.run(build_command(cmake, build, target, jobs=args.jobs), env=environment, check=True)
    if platform.system() == 'Windows':
        from release_common import copy_dll_closure
        runtime = build / 'vbrecomp/runtime'
        copy_dll_closure(runtime / (data.get('executable', root.name) + '.exe'), runtime, toolchain)
    print('Built', root.name, args.profile, args.execution, 'in', build)


if __name__ == '__main__':
    main()
