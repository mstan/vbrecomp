"""Native package layouts used by the single Virtual Boy packager."""
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import shlex
import shutil
import subprocess
import urllib.request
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
    cache.mkdir(parents=True, exist_ok=True)
    tool = cache / 'appimagetool.AppImage'
    expected = APPIMAGE_TOOLS[arch]
    if not tool.is_file() or file_sha(tool) != expected:
        url = ('https://github.com/AppImage/appimagetool/releases/download/' +
               APPIMAGE_TOOL_VERSION + '/appimagetool-' + arch + '.AppImage')
        temporary = cache / 'download.part'
        with urllib.request.urlopen(url) as source, temporary.open('wb') as target:
            shutil.copyfileobj(source, target)
        if file_sha(temporary) != expected:
            temporary.unlink()
            raise SystemExit('AppImage build-tool checksum mismatch')
        temporary.replace(tool)
    tool.chmod(0o755)
    # Reuse the tool's pinned type-2 runtime rather than letting appimagetool
    # download a different runtime at each build. --appimage-offset needs no FUSE.
    offset = int(subprocess.check_output([str(tool), '--appimage-offset'], text=True).strip())
    runtime = cache / 'runtime'
    with tool.open('rb') as source:
        prefix = source.read(offset)
    if not prefix.startswith(b'\x7fELF') or offset < 4096:
        raise SystemExit('Invalid AppImage build-tool runtime')
    runtime.write_bytes(prefix)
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


def make_appimage(payload, appdir, output, data, cache, icon):
    appdir.mkdir(parents=True)
    binaries = appdir / 'usr/bin'
    libraries = appdir / 'usr/lib'
    shutil.copytree(payload, binaries)
    libraries.mkdir(parents=True)
    linked = subprocess.check_output(['ldd', str(binaries / data['executable'])], text=True)
    if 'not found' in linked:
        raise SystemExit('Missing Linux runtime dependency:\n' + linked)
    import re
    for name, source in re.findall(r'^\s*(\S+) => (/\S+)', linked, re.MULTILINE):
        if name.startswith(('libSDL2', 'libstdc++', 'libgcc_s')):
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
    subprocess.run([str(tool), '--runtime-file', str(runtime), '--no-appstream',
                    str(appdir), str(output)], env=environment, cwd=cache, check=True)
    output.chmod(0o755)
    return {'appimagetool': APPIMAGE_TOOL_VERSION, 'tool_sha256': file_sha(tool),
            'runtime_sha256': file_sha(runtime), **notices}


def make_macos_app(payload, application, data, version):
    contents = application / 'Contents'
    binaries = contents / 'MacOS'
    shutil.copytree(payload, binaries)
    frameworks = contents / 'Frameworks'
    frameworks.mkdir()
    subprocess.run(['dylibbundler', '-cd', '-b', '-x', str(binaries / data['executable']),
                    '-d', str(frameworks), '-p', '@executable_path/../Frameworks'], check=True)
    launcher = binaries / 'Play'
    launcher.write_text(profile_launcher(data['executable'], data['id'], macos=True), encoding='utf-8')
    launcher.chmod(0o755)
    metadata = {'CFBundleExecutable': 'Play', 'CFBundleIdentifier': 'org.retroportingtoolkit.vbrecomp.' + data['id'],
                'CFBundleName': data['title'], 'CFBundleDisplayName': data['title'],
                'CFBundlePackageType': 'APPL', 'CFBundleShortVersionString': version,
                'CFBundleVersion': version, 'NSHighResolutionCapable': True}
    with (contents / 'Info.plist').open('wb') as stream:
        plistlib.dump(metadata, stream)
    for library in sorted(frameworks.iterdir()):
        subprocess.run(['codesign', '--force', '--sign', '-', str(library)], check=True)
    subprocess.run(['codesign', '--force', '--sign', '-', str(binaries / data['executable'])], check=True)
    subprocess.run(['codesign', '--force', '--deep', '--sign', '-', str(application)], check=True)


def record_payload(payload, output, extra=None):
    rows = [{'path': p.relative_to(payload).as_posix(), 'bytes': p.stat().st_size,
             'sha256': file_sha(p)} for p in sorted(payload.rglob('*')) if p.is_file()]
    output.with_suffix(output.suffix + '.contents.json').write_text(
        json.dumps({'files': rows, **(extra or {})}, indent=2) + '\n', encoding='utf-8')
