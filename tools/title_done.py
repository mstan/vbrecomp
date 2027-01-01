#!/usr/bin/env python3
"""Read the source-side Virtual Boy definition of done; never build or run a game.

Fetch the engine/UI/title defaults first. Run this on merged defaults for final
close-out. Runtime starts, individual owner results and package checks remain
separate evidence. One GitHub request per title identifies allowed PR branches.
Engine pins must contain the required M3 consolidation revision and belong to
the engine default lineage; later unrelated commits do not require a new pin.
"""
import argparse
import json
import sys
from pathlib import Path
import re
import subprocess

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "external/shared-cores/recomp-platform-core"))
from recomp_project import project_data

ENGINE = Path(__file__).resolve().parents[1]
# M3 consolidation/HLE changes, including title-neutral shared utilities.
# Advance only for required consolidation fixes, never for unrelated tip moves.
REQUIRED_ENGINE_REVISION = 'de44faa3d1999e3218d7d62aeb09bf6405cb878e'
PRIVATE_TOOLS = re.compile(r'^tools/(?:build(?:\.ps1|-linux\.sh|-macos\.sh|_mods\.py)|'
                           r'mod_packages\.py|package[^/]*|validate[^/]*|qualify[^/]*|'
                           r'play\.ps1|python\.ps1|capture_runtime[^/]*)$')


def git(root, *args):
    return subprocess.check_output(['git', '-C', str(root), *args], text=True).strip()


def ancestor(root, commit, ref):
    return bool(commit) and subprocess.run(
        ['git', '-C', str(root), 'merge-base', '--is-ancestor', commit, ref],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0


def pin(root, name):
    row = git(root, 'ls-tree', 'HEAD', name)
    match = re.match(r'160000 commit ([0-9a-f]{40})', row)
    return match.group(1) if match else ''


def check(root, args):
    files = git(root, 'ls-files').splitlines()
    data = project_data(root, 'game-build.json')
    cmake = (root / 'CMakeLists.txt').read_text(encoding='utf-8-sig')
    engine_pin, ui_pin = pin(root, 'vbrecomp'), pin(root, 'recomp-ui')
    ui = args.ui or root / 'recomp-ui'
    remote = git(root, 'remote', 'get-url', 'origin')
    slug = re.search(r'[:/]([^/:]+/[^/]+?)(?:\.git)?$', remote).group(1)
    default = git(root, 'symbolic-ref', '--short', 'refs/remotes/origin/HEAD').split('/', 1)[1]
    heads = {line.split('refs/heads/', 1)[1] for line in
             git(root, 'ls-remote', '--heads', 'origin').splitlines()}
    pulls = json.loads(subprocess.check_output(
        ['gh', 'api', f'repos/{slug}/pulls?state=open&per_page=100'], text=True))
    extras = sorted(heads - {default} - {item['head']['ref'] for item in pulls})
    private = [name for name in files if PRIVATE_TOOLS.match(name)]
    generated = [name for name in files if re.search(
        r'(^|/)generated/|_(?:full|dispatch|part_[0-9]+)\.c$', name)]
    legacy_mods = []
    for manifest in (root / 'mods').glob('*/manifest.toml'):
        text = manifest.read_text(encoding='utf-8')
        if re.search(r'(?i)widescreen|vb\.display\.anaglyph', text):
            legacy_mods.append(str(manifest.relative_to(root)))
    checks = {
        'default_source': ancestor(root, git(root, 'rev-parse', 'HEAD'), 'origin/' + default),
        'clean_source': not git(root, 'status', '--porcelain'),
        'branches': not extras,
        'engine_pin': ancestor(args.engine, engine_pin, args.engine_ref),
        'required_engine': ancestor(args.engine, REQUIRED_ENGINE_REVISION, engine_pin),
        'ui_pin': ancestor(ui, ui_pin, args.ui_ref),
        'thin_build': len(re.findall(r'^\s*vb_add_game\(', cmake, re.M)) == 1 and not
            re.search(r'add_subdirectory|target_compile|set_property|RECOMP_UI_ENABLE_MODS', cmake),
        'metadata': data.get('internal_scale') == 4 and 'ui_option' not in data,
        'private_tools': not private,
        'shared_presentation': not legacy_mods,
        'shared_notices': not any(name.startswith('assets/licenses/') for name in files),
        'cover': data.get('cover') in files,
        'generated': not generated,
        'no_pin_mirrors': not any(name.endswith('.pin') for name in files),
    }
    return {'title': data['title'], 'commit': git(root, 'rev-parse', 'HEAD'),
            'engine': engine_pin, 'minimum_engine_revision': REQUIRED_ENGINE_REVISION,
            'ui': ui_pin, 'checks': checks,
            'findings': {'branches': extras, 'private_tools': private,
                         'private_presentation': legacy_mods, 'generated': generated}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('titles', nargs='+', type=Path)
    parser.add_argument('--engine', type=Path, default=ENGINE)
    parser.add_argument('--engine-ref', default='origin/master',
                        help='engine default-lineage ref; title pins need not equal its tip')
    parser.add_argument('--ui', type=Path)
    parser.add_argument('--ui-ref', default='origin/master')
    parser.add_argument('--out', type=Path)
    args = parser.parse_args()
    results = [check(path.resolve(), args) for path in args.titles]
    text = json.dumps(results, indent=2) + '\n'
    if args.out:
        args.out.write_text(text, encoding='utf-8')
    print('Minimum required engine revision: ' + REQUIRED_ENGINE_REVISION)
    for result in results:
        failed = [key for key, value in result['checks'].items() if not value]
        print(result['title'] + ': ' + ('PASS' if not failed else 'OPEN: ' + ', '.join(failed)))
    raise SystemExit(any(not all(result['checks'].values()) for result in results))


if __name__ == '__main__':
    main()
