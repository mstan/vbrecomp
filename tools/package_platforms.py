"""Native package layouts used by the single Virtual Boy packager."""
import hashlib
import json
import os
import sys
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "external/shared-cores/recomp-platform-core"))
import recomp_closure
from linux.appimage import embedded_runtime, fetch, pack_appdir
from macos.package_app import write_bundle_info, bundle_libraries, sign_app
from dependency_notices import appimage_runtime_notices


APPIMAGE_TOOL_VERSION = '1.9.1'
APPIMAGE_TOOLS = {
    'x86_64': 'ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0',
    'aarch64': 'f0837e7448a0c1e4e650a93bb3e85802546e60654ef287576f46c71c126a9158',
    'armhf': '42b61cba5495d8aaf418a5c9a015a49b85ad92efabcbd3c341f1540440e4e23d',
    'i686': '7ad9ff47c203aae0149b18f6df9e3018b2e2f470ea644a0413e3ded39e9e3bdb',
}


def file_sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def appimage_tool(cache):
    """A pinned public build dependency, downloaded outside the source tree."""
    arch = {'arm64': 'aarch64', 'armv7l': 'armhf', 'i386': 'i686'}.get(
        platform.machine(), platform.machine())
    if arch not in APPIMAGE_TOOLS:
        raise SystemExit('No AppImage build tool declared for ' + arch)
    cache = Path(cache) / ('appimagetool-' + APPIMAGE_TOOL_VERSION + '-' + arch)
    url = ('https://github.com/AppImage/appimagetool/releases/download/' +
           APPIMAGE_TOOL_VERSION + '/appimagetool-' + arch + '.AppImage')
    tool = fetch(cache, ('appimagetool.AppImage', url, APPIMAGE_TOOLS[arch]))
    # Reuse the tool's pinned type-2 runtime rather than letting appimagetool
    # download a different runtime at each build. --appimage-offset needs no FUSE.
    runtime = embedded_runtime(tool, cache / 'runtime')
    return tool, runtime, arch


def profile_launcher(executable, game_id, macos=False):
    """Bundled resources stay read-only; settings, saves and mods are writable."""
    if macos:
        location = 'payload=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)\n'
        profile = 'profile="$HOME/Library/Application Support/vbrecomp/' + game_id + '"\n'
        libraries = ''
    else:
        location = 'payload="$APPDIR/usr/bin"\n'
        profile = 'profile="${XDG_DATA_HOME:-$HOME/.local/share}/vbrecomp/' + game_id + '"\n'
        libraries = 'export LD_LIBRARY_PATH="$APPDIR/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"\n'
    return ('#!/bin/sh\nset -eu\n' + location + profile +
            'mkdir -p -- "$profile/mods/packages"\n'
            'if [ -d "$payload/mods/packages" ]; then\n'
            '  cp -R "$payload/mods/packages/." "$profile/mods/packages/"\nfi\n'
            'cd -- "$profile"\n' + libraries +
            'exec "$payload/"' + shlex.quote(executable) +
            ' --config "$profile/settings.cfg" --mods-dir "$profile/mods"'
            ' --save "$profile/progress.sav" --state-file "$profile/quick.state" "$@"\n')


def needed_libraries(path):
    """The libraries that one program or library names itself."""
    with Path(path).open('rb') as stream:
        return recomp_closure.read_program(stream, str(path)).needed


def packaged_libraries(program, linked):
    """What program loads, by name, without what every supported system has.

    linked is its ldd output. A system library finds its own libraries on the
    system. libstdc++ and libgcc are system libraries too: an older copy in the
    package stops the graphics driver of a newer system from loading.
    """
    if 'not found' in linked:
        raise SystemExit('Missing Linux runtime dependency:\n' + linked)
    found = dict(re.findall(r'^\s*(\S+) => (/\S+)', linked, re.MULTILINE))
    packaged, pending = {}, [program]
    while pending:
        for name in needed_libraries(pending.pop()):
            if name in found and name not in packaged and name not in recomp_closure.LINUX['system']:
                packaged[name] = found[name]
                pending.append(found[name])
    return packaged


def make_appimage(payload, appdir, output, data, cache, icon):
    appdir.mkdir(parents=True)
    binaries = appdir / 'usr/bin'
    libraries = appdir / 'usr/lib'
    shutil.copytree(payload, binaries)
    libraries.mkdir(parents=True)
    program = binaries / data['executable']
    linked = subprocess.check_output(['ldd', str(program)], text=True)
    for name, source in packaged_libraries(program, linked).items():
        shutil.copy2(source, libraries / name)
    launcher = appdir / 'AppRun'
    launcher.write_text(profile_launcher(data['executable'], data['id']), encoding='utf-8')
    launcher.chmod(0o755)
    shutil.copy2(icon, appdir / (data['id'] + '.svg'))
    shutil.copy2(icon, appdir / '.DirIcon')
    desktop = ('[Desktop Entry]\nType=Application\nName=' + data['title'].replace('\n', ' ') +
               '\nExec=' + data['executable'] + '\nIcon=' + data['id'] +
               '\nCategories=Game;\nTerminal=false\n')
    (appdir / (data['id'] + '.desktop')).write_text(desktop, encoding='utf-8')
    tool, runtime, arch = appimage_tool(cache)
    notices = appimage_runtime_notices(tool, runtime, binaries / 'licenses/appimage-runtime',
                                      cache, APPIMAGE_TOOL_VERSION)
    environment = dict(os.environ, ARCH=arch, APPIMAGE_EXTRACT_AND_RUN='1')
    pack_appdir(tool, runtime, appdir, output, no_appstream=True, extract_flag=False,
                env=environment, cwd=cache, replace=True)
    return {'appimagetool': APPIMAGE_TOOL_VERSION, 'tool_sha256': file_sha(tool),
            'runtime_sha256': file_sha(runtime), **notices}


def make_macos_app(payload, application, data, version):
    contents = application / 'Contents'
    binaries = contents / 'MacOS'
    shutil.copytree(payload, binaries)
    frameworks = contents / 'Frameworks'
    frameworks.mkdir()
    bundle_libraries(binaries / data['executable'], frameworks, overwrite=False)
    launcher = binaries / 'Play'
    launcher.write_text(profile_launcher(data['executable'], data['id'], macos=True), encoding='utf-8')
    launcher.chmod(0o755)
    write_bundle_info(application, data['title'], 'org.retroportingtoolkit.vbrecomp.' + data['id'],
                      'Play', version)
    sign_app(application, [*sorted(frameworks.iterdir()), binaries / data['executable']])


def record_payload(payload, output, extra=None):
    rows = [{'path': p.relative_to(payload).as_posix(), 'bytes': p.stat().st_size,
             'sha256': file_sha(p)} for p in sorted(payload.rglob('*')) if p.is_file()]
    output.with_suffix(output.suffix + '.contents.json').write_text(
        json.dumps({'files': rows, **(extra or {})}, indent=2) + '\n', encoding='utf-8')
