"""Build an optimized player package from committed title and dependency sources.

This stages a local archive only. Publication is a separate owner action.
"""
import argparse
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

from release_common import (archive_stage, dependency_notices, staging,
                            git, validate_cache, validate_sources)

ENGINE = Path(__file__).resolve().parents[1]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--game-root', type=Path, required=True)
    p.add_argument('--rom', type=Path)
    p.add_argument('--build', type=Path)
    p.add_argument('--ui', type=Path)
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--skip-build', action='store_true')
    p.add_argument('--jobs', type=int, default=3)
    p.add_argument('--toolchain', type=Path)
    p.add_argument('--arch', choices=['arm64', 'x86_64', 'universal'])
    args = p.parse_args()
    root = args.game_root.resolve(strict=True)
    build = (args.build or root / 'build-release').resolve()
    ui = (args.ui or root / 'recomp-ui').resolve()
    if not args.skip_build:
        if not args.rom:
            p.error('Supply the original cartridge with --rom')
        command = [sys.executable, str(ENGINE / 'tools/build_game.py'), '--game-root', str(root),
                   '--rom', str(args.rom), '--build', str(build), '--ui', str(ui),
                   '--profile', 'release', '--jobs', str(args.jobs)]
        if args.toolchain:
            command += ['--toolchain', str(args.toolchain)]
        if args.arch:
            command += ['--arch', args.arch]
        subprocess.run(command, check=True)
    validate_cache((build / 'CMakeCache.txt').read_text(encoding='utf-8'))
    validate_sources(root, [('vbrecomp', ENGINE), ('recomp-ui', ui)])
    # Detached recursive submodules are expected; their commits must still be
    # on the remote default lineage. A clean side branch is not release source.
    for tree in (root, ENGINE, ui):
        remote = git(tree, 'ls-remote', '--symref', 'origin', 'HEAD')
        default = next((line.split()[1] for line in remote.splitlines() if line.startswith('ref: ')), None)
        if not default or not default.startswith('refs/heads/'):
            raise SystemExit('Cannot determine release source default branch')
        branch = default[len('refs/heads/'):]
        git(tree, 'fetch', '--no-tags', 'origin', branch)
        if subprocess.run(['git', '-C', str(tree), 'merge-base', '--is-ancestor', 'HEAD', 'FETCH_HEAD']).returncode:
            raise SystemExit('Release source is not on its remote default branch: ' + tree.name)
    data = json.loads((root / 'game-build.json').read_text(encoding='utf-8'))
    executable = data.get('executable', root.name) + ('.exe' if os.name == 'nt' else '')
    runtime = build / 'vbrecomp/runtime'
    output = args.out.resolve()
    version = (root / 'VERSION').read_text(encoding='utf-8').strip()
    with staging(output, 'vb-package-') as stage:
        for name in (executable, 'assets', 'mods'):
            source = runtime / name
            if not source.exists():
                raise SystemExit('Missing package input: ' + name)
            if source.is_dir():
                shutil.copytree(source, stage / name)
            else:
                shutil.copy2(source, stage / name)
        for pattern in ('*.vbmod', '*.dll'):
            for source in runtime.glob(pattern):
                shutil.copy2(source, stage / source.name)
        if platform.system() == 'Darwin':
            # SDL and every non-system dylib travel with the executable.
            subprocess.run(['dylibbundler', '-cd', '-b', '-x', str(stage / executable),
                            '-d', str(stage / 'libs'), '-p', '@executable_path/libs'], check=True)
            subprocess.run(['codesign', '--force', '--sign', '-', str(stage / executable)], check=True)
        elif platform.system() == 'Linux':
            # Keep the executable portable within the supported Linux ABI;
            # a launcher script sets library lookup without a machine path.
            libraries = subprocess.check_output(['ldd', str(runtime / executable)], text=True)
            import re
            for name, source in re.findall(r'^\s*(\S+) => (/\S+)', libraries, re.MULTILINE):
                if name.startswith(('libSDL2', 'libstdc++', 'libgcc_s')):
                    target = stage / 'libs' / name
                    target.parent.mkdir(exist_ok=True)
                    shutil.copy2(source, target)
            launch = stage / 'Play.sh'
            launch.write_text('#!/bin/sh\ncd -- "$(dirname -- "$0")" || exit 1\n'
                              'export LD_LIBRARY_PATH="$PWD/libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"\n'
                              f'exec "./{executable}" "$@"\n', encoding='utf-8')
            launch.chmod(0o755)
        dependency_notices(ENGINE, stage)
        shutil.copy2(root / 'LICENSE.md', stage / 'licenses/title.txt')
        archive_stage(stage, output / f'{root.name}-{version}-{platform.system().lower()}.zip')


if __name__ == '__main__':
    main()
