"""Build an optimized player package from committed title and dependency sources.

This stages a local archive only. Publication is a separate owner action.
"""
import argparse
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tomllib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "external/shared-cores/recomp-platform-core"))
from recomp_project import checkout, project_data

from release_common import (archive_stage, dependency_notices, staging,
                            git, validate_cache, validate_sources,
                            copy_dll_closure, verify_members)
from package_platforms import make_appimage, make_macos_app, record_payload

ENGINE = Path(__file__).resolve().parents[1]


def stage_declared_mods(root, build, payload):
    """A reused build may contain retired packages; only declared sources ship."""
    packages = payload / 'mods/packages'
    packages.mkdir(parents=True)
    for manifest in sorted((root / 'mods').glob('*/manifest.toml')):
        data = tomllib.loads(manifest.read_text(encoding='utf-8'))
        package, version = data['id'], data['version']
        if not all(re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]*', part)
                   and part not in ('.', '..') for part in (package, version)):
            raise SystemExit('Invalid package identity: ' + str(manifest))
        archive = build / 'mod-packages' / f'{package}-{version}.vbmod'
        expected = {}
        for source in sorted(manifest.parent.rglob('*')):
            if source.is_symlink():
                raise SystemExit('A package source cannot be a symlink: ' + str(source))
            if source.is_file():
                expected[source.relative_to(manifest.parent).as_posix()] = source
        verify_members(archive, expected)
        shutil.copy2(archive, payload / archive.name)
        destination = packages / package / version
        for relative, source in expected.items():
            target = destination / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, target)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--game-root', type=Path, required=True)
    p.add_argument('--rom', type=Path)
    p.add_argument('--build', type=Path)
    p.add_argument('--ui', type=Path)
    p.add_argument('--out', type=Path, required=True)
    p.add_argument('--version', help='Release version; defaults to title metadata or VERSION')
    p.add_argument('--skip-build', action='store_true')
    p.add_argument('--jobs', type=int, default=3)
    p.add_argument('--toolchain', type=Path)
    p.add_argument('--arch', choices=['arm64', 'x86_64', 'universal'])
    args = p.parse_args()
    root = args.game_root.resolve(strict=True)
    build = (args.build or root / 'build-release').resolve()
    ui = checkout(root, 'recomp-ui', args.ui)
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
    validate_cache((build / 'CMakeCache.txt').read_text(encoding='utf-8'),
                   flags=[('VBRECOMP_UI', 'ON')],
                   paths=[('CMAKE_HOME_DIRECTORY', root), ('VBRECOMP_ROOT', ENGINE),
                          ('RECOMP_UI_ROOT', ui)])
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
    data = project_data(root, 'game-build.json')
    executable = data.get('executable', root.name) + ('.exe' if os.name == 'nt' else '')
    data = dict(data, executable=executable)
    runtime = build / 'vbrecomp/runtime'
    output = args.out.resolve()
    version = args.version or data.get('version')
    if not version and (root / 'VERSION').is_file():
        version = (root / 'VERSION').read_text(encoding='utf-8').strip()
    if not version or not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+(?:[-+][A-Za-z0-9.-]+)?', version):
        p.error('Supply a release version with --version X.Y.Z')
    with staging(output, 'vb-package-') as stage:
        payload = stage / 'payload'
        payload.mkdir()
        for name in (executable, 'assets'):
            source = runtime / name
            if not source.exists():
                raise SystemExit('Missing package input: ' + name)
            if source.is_dir():
                shutil.copytree(source, payload / name)
            else:
                shutil.copy2(source, payload / name)
        stage_declared_mods(root, build, payload)
        dependency_notices(ENGINE, payload, ui=ui)
        title_notices = [p for p in root.iterdir() if p.is_file() and
                         p.name.upper().startswith(('LICENSE', 'COPYING', 'NOTICE'))]
        if not title_notices:
            raise SystemExit('Missing title license notice')
        for notice in title_notices:
            target = payload / 'licenses/title' / notice.name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(notice, target)
        stem = f'{root.name}-{version}'
        if platform.system() == 'Darwin':
            applications = stage / 'applications'
            applications.mkdir()
            make_macos_app(payload, applications / (data['title'] + '.app'), data, version)
            archive_stage(applications, output / (stem + '-macos.zip'))
        elif platform.system() == 'Linux':
            image = output / (stem + '-linux-' + platform.machine() + '.AppImage')
            tools = make_appimage(payload, stage / 'AppDir', image, data,
                                  build / 'packaging-tools', ENGINE / 'assets/release-icon.svg')
            record_payload(stage / 'AppDir', image, tools)
        else:
            copy_dll_closure(payload / executable, payload,
                             args.toolchain or Path('C:/msys64/mingw64/bin'), (runtime,))
            archive_stage(payload, output / (stem + '-windows.zip'))


if __name__ == '__main__':
    main()
