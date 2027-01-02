"""AppImage runtime notices, bound to the embedded runtime's source revision.

The known recipe pins libfuse/squashfuse source releases but installs other
libraries from Alpine without exact versions. The immutable notice references
below pin license TEXTS; they do not assert those distro library build versions.
"""
import hashlib
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import urllib.request


# Official upstream source revisions and exact content hashes. These are notice
# references, not guessed binary-version metadata for unversioned apk packages.
NOTICE_PINS = {
    'libfuse': ('libfuse/libfuse', '6d08472ea47db895748d5ca7d3daf032c3fefcf8', [
        ('LICENSE', 'b8832d9caaa075bbbd2aef24efa09f8b7ab66a832812d88c602da0c7b4397fad'),
        ('LGPL2.txt', 'dc626520dcd53a22f727af3ee42c770e56c97a64fe3adb063799d8ab032fe551'),
        ('GPL2.txt', '8177f97513213526df2cf6184d8ff986c675afb514d4e68a404010521b880643'),
        ('AUTHORS', 'fafe891ac0d23452355fe41d5e5538904fe5324b44cc03f519063e83deb9b0f8')]),
    'squashfuse': ('vasi/squashfuse', '775b4cc72ab47641637897f11ce0da15d5c1f115', [
        ('LICENSE', '9e909cc8a8ba27b1a649c964cf9eda37de911f3138c2b64e6d2f01703904ac13')]),
    'zstd': ('facebook/zstd', '794ea1b0afca0f020f4e57b6732332231fb23c70', [
        ('LICENSE', '7055266497633c9025b777c78eb7235af13922117480ed5c674677adc381c9d8'),
        ('lib/common/xxhash.h', '3b93d3e9d5ae536f05d25e8ff8717c105e2bcd151a802994d2e4870fde14b276')]),
    'zlib': ('madler/zlib', '51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf', [
        ('LICENSE', '845efc77857d485d91fb3e0b884aaa929368c717ae8186b66fe1ed2495753243')]),
    'mimalloc': ('microsoft/mimalloc', '8c532c32c3c96e5ba1f2283e032f69ead8add00f', [
        ('LICENSE', '19c99805e7a44a34b297a75d1edea9985e300066dfc024d5c99d4236d4573b5d')]),
    'appimagetool': ('AppImage/appimagetool', '8c8c91f762b412a19f4e8d2c4b35afb98f2d7c81', [
        ('LICENSE', 'd726eb47bb96b7e7f8971a1431575ab4fd8780b5d2efde3552c70ef71469015f')]),
}
# The project's own release; its web view of the repository refuses build tools (HTTP 401).
# Checked 2027-01-01: its COPYRIGHT has the bytes of commit 0784374d5614, pinned here before.
MUSL_RELEASE = '1.2.5'
MUSL_RELEASE_SHA256 = 'a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4'
MUSL_SHA256 = 'f9bc4423732350eb0b3f7ed7e91d530298476f8fec0c6c427a1c04ade22655af'


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _fetch(url, cache, expected=None, git_blob=None):
    """Small official source documents, or the release archive that holds one."""
    cache.mkdir(parents=True, exist_ok=True)
    target = cache / hashlib.sha256(url.encode()).hexdigest()
    request = urllib.request.Request(url, headers={'User-Agent': 'release-notice-fetcher'})
    if expected is not None and git_blob is None:
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'external/shared-cores/recomp-platform-core'))
        from recomp_toolchain import fetch_pinned
        return fetch_pinned(request, expected, target, max_bytes=2 * 1024 * 1024).read_bytes()

    # Repository metadata and Git blob identities use a different verification scheme.
    def valid(data):
        return ((expected is None or _sha(data) == expected) and
                (git_blob is None or hashlib.sha1(
                    b'blob ' + str(len(data)).encode() + b'\0' + data).hexdigest() == git_blob))
    if target.is_file():
        data = target.read_bytes()
        if valid(data):
            return data
    with urllib.request.urlopen(request) as response:
        data = response.read(2 * 1024 * 1024 + 1)
    if len(data) > 2 * 1024 * 1024:
        raise SystemExit('Unexpectedly large notice source: ' + url)
    if not valid(data):
        raise SystemExit('Notice source checksum mismatch: ' + url)
    temporary = target.with_name(target.name + '.' + str(os.getpid()) + '.part')
    temporary.write_bytes(data)
    temporary.replace(target)
    return data


def _source_notice_comments(data):
    text = data.decode('utf-8')
    comments = re.findall(r'/\*.*?\*/|(?:^[ \t]*//[^\n]*(?:\n|$))+', text, re.S | re.M)
    notices = [block for block in comments if re.search(
        r'copyright|licen[cs]e|public domain|unencumbered|permission is hereby', block, re.I)]
    if not notices:
        raise SystemExit('No source copyright/license comments found in a declared notice source')
    return ('\n\n'.join(notices) + '\n').encode('utf-8')


def appimage_runtime_notices(tool, runtime, destination, cache, tool_version):
    """Run only during normal packaging, after verifying the pinned tool."""
    if tool_version != '1.9.1':
        raise SystemExit('Unknown AppImage tool notice profile: ' + tool_version)
    destination, cache = Path(destination), Path(cache) / 'notice-sources'
    version = subprocess.check_output([str(tool), '--appimage-version'],
                                      stderr=subprocess.STDOUT, text=True)
    # Official runtime builds store the commit URL plus the short hash in
    # GIT_COMMIT; accept a bare hash too, but never an arbitrary repository URL.
    match = re.search(
        r'(?im)^AppImage runtime version:\s*'
        r'(?:https://github\.com/AppImage/type2-runtime/commit/)?'
        r'([0-9a-f]{7,40})\s*$', version.strip())
    if not match:
        raise SystemExit('Cannot identify the embedded AppImage runtime source revision: ' + version.strip())
    advertised = match[1].lower()
    repository = 'AppImage/type2-runtime'
    api = 'https://api.github.com/repos/' + repository
    commit = json.loads(_fetch(api + '/commits/' + advertised, cache))['sha']
    if not re.fullmatch(r'[0-9a-f]{40}', commit) or not commit.startswith(advertised):
        raise SystemExit('AppImage runtime source revision was not resolved unambiguously')
    tree = json.loads(_fetch(api + '/git/trees/' + commit + '?recursive=1', cache))
    if tree.get('truncated'):
        raise SystemExit('Incomplete AppImage runtime source tree')
    blobs = {row['path']: row['sha'] for row in tree['tree'] if row['type'] == 'blob'}
    sources = []

    def upstream(path):
        if path not in blobs:
            raise SystemExit('Unknown AppImage runtime recipe; missing ' + path)
        url = 'https://raw.githubusercontent.com/' + repository + '/' + commit + '/' + path
        data = _fetch(url, cache, git_blob=blobs[path])
        blob_sha = hashlib.sha1(b'blob ' + str(len(data)).encode() + b'\0' + data).hexdigest()
        if blob_sha != blobs[path]:
            raise SystemExit('AppImage runtime source differs from its recorded Git blob: ' + path)
        sources.append({'path': path, 'url': url, 'git_blob': blob_sha, 'sha256': _sha(data)})
        return data

    license_text = upstream('LICENSE')
    source_text = upstream('src/runtime/runtime.c')
    makefile = upstream('src/runtime/Makefile').decode('utf-8')
    installer = upstream('scripts/common/install-dependencies.sh').decode('utf-8')
    dockerfile = upstream('scripts/docker/Dockerfile').decode('utf-8')
    # This deliberately recognizes one reviewed source recipe, not every
    # possible runtime. A newly linked library cannot silently lose its notice.
    fuse = re.search(r'libfuse/releases/download/fuse-([0-9.]+)/', installer)
    squash = re.search(r'squashfuse/archive/(?:refs/tags/)?v?([0-9.]+)\.tar', installer)
    alpine = re.search(r'(?m)^FROM\s+alpine:([^\s]+)\s*$', dockerfile)
    if not (fuse and fuse[1] == '3.15.0' and squash and squash[1] == '0.5.2'
            and alpine and alpine[1] == '3.21'):
        raise SystemExit('Unknown AppImage runtime dependency recipe at ' + commit)
    line = re.search(r'(?m)^LIBS\s*[:?+]?=\s*([^\n]+)', makefile)
    if not line:
        raise SystemExit('AppImage runtime recipe has no identifiable linked-library list')
    tokens = line[1].split()
    if any(not re.fullmatch(r'-l[A-Za-z0-9_]+', token) for token in tokens):
        raise SystemExit('Unknown AppImage runtime library flags at ' + commit)
    linked = {token[2:] for token in tokens}
    required = {'squashfuse', 'squashfuse_ll', 'zstd', 'z', 'fuse3'}
    if not required <= linked or linked - required - {'mimalloc'}:
        raise SystemExit('Unknown AppImage runtime linked libraries: ' + ', '.join(sorted(linked)))
    documented = set(re.findall(r'(?m)^\*\s*([A-Za-z0-9_-]+)', license_text.decode('utf-8')))
    if documented - {'musl', 'libfuse', 'squashfuse', 'libzstd', 'zstd', 'zlib', 'mimalloc'}:
        raise SystemExit('Unknown AppImage runtime dependency license declaration')

    destination.mkdir(parents=True, exist_ok=True)
    notices = []

    def write(component, name, data, reference, revision, source_sha, version_basis):
        target = destination / component / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
        notices.append({'component': component, 'file': target.relative_to(destination).as_posix(),
                        'notice_sha256': _sha(data), 'source_url': reference,
                        'notice_source_revision': revision, 'source_sha256': source_sha,
                        'version_basis': version_basis})

    write('type2-runtime', 'LICENSE', license_text, sources[0]['url'], commit,
          _sha(license_text), 'Exact source revision advertised by the pinned embedded runtime')
    write('type2-runtime', 'SOURCE-NOTICES.txt', _source_notice_comments(source_text),
          sources[1]['url'], commit, _sha(source_text), 'Exact embedded runtime source comments')
    components = ['libfuse', 'squashfuse', 'zstd', 'zlib', 'appimagetool']
    if 'mimalloc' in linked:
        components.append('mimalloc')
    for component in components:
        repo, revision, files = NOTICE_PINS[component]
        if component == 'libfuse':
            basis = 'Runtime build recipe pins libfuse 3.15.0 source'
        elif component == 'squashfuse':
            basis = 'Runtime build recipe pins squashfuse 0.5.2 source'
        elif component == 'appimagetool':
            basis = 'Pinned build-tool 1.9.1 notice; tool payload is not included in the game AppImage'
        else:
            basis = 'Immutable upstream license-text reference; unversioned Alpine recipe does not identify compiled library version'
        for name, expected in files:
            url = 'https://raw.githubusercontent.com/' + repo + '/' + revision + '/' + name
            data = _fetch(url, cache, expected)
            notice = _source_notice_comments(data) if name.endswith('.h') else data
            write(component, 'XXHASH-NOTICES.txt' if name.endswith('.h') else name,
                  notice, url, revision, _sha(data), basis)
    musl_url = 'https://musl.libc.org/releases/musl-' + MUSL_RELEASE + '.tar.gz'
    with tarfile.open(fileobj=io.BytesIO(_fetch(musl_url, cache, MUSL_RELEASE_SHA256))) as archive:
        musl = archive.extractfile('musl-' + MUSL_RELEASE + '/COPYRIGHT').read()
    if _sha(musl) != MUSL_SHA256:
        raise SystemExit('Notice source checksum mismatch: ' + musl_url)
    write('musl', 'COPYRIGHT', musl, musl_url, MUSL_RELEASE, _sha(musl),
          'Immutable upstream license-text reference; unversioned Alpine recipe does not identify compiled library version')
    metadata = {'runtime_reported_revision': advertised, 'runtime_source_revision': commit,
                'runtime_input_sha256': _sha(Path(runtime).read_bytes()),
                'linked_libraries': sorted(linked), 'source_recipe': sources,
                'notices': notices,
                'limits': 'Distro library versions are not identified by the upstream build recipe. '
                          'Notice-source revision pins are not proof of compiled distro library versions.'}
    (destination / 'SOURCES.json').write_text(json.dumps(metadata, indent=2) + '\n', encoding='utf-8')
    return {'runtime_source_revision': commit, 'runtime_notices': notices}
