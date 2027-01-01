"""Generate a title in the build tree from its unchanged original cartridge."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "external/shared-cores/recomp-platform-core"))
from recomp_project import project_data

ENGINE = Path(__file__).resolve().parents[1]


def generated_path(root, relative):
    path = (root / relative).resolve()
    if not path.is_relative_to(root) or path == root:
        raise ValueError('Generator output must stay inside the generated directory')
    return path


def prepare_inputs(game_root, rom, output, data):
    values = dict(game=str(game_root), rom=str(rom), generated=str(output),
                  engine=str(ENGINE))
    for index, generator in enumerate(data.get('generators', [])):
        script = (game_root / generator['script']).resolve(strict=True)
        if not script.is_relative_to(game_root):
            raise ValueError('A title generator must belong to the title')
        inputs = [script]
        for name in generator.get('inputs', []):
            source = (game_root / name).resolve(strict=True)
            if not source.is_relative_to(game_root):
                raise ValueError('Generator inputs must belong to the title')
            inputs.append(source)
        outputs = [generated_path(output, name) for name in generator['outputs']]
        if not outputs:
            raise ValueError('A title generator must declare its outputs')
        arguments = [argument.format_map(values) for argument in generator.get('args', [])]
        recipe = hashlib.sha256(rom.read_bytes())
        recipe.update((output / 'recipe.sha256').read_bytes())
        recipe.update(json.dumps(generator, sort_keys=True).encode())
        for source in inputs:
            recipe.update(source.relative_to(game_root).as_posix().encode())
            recipe.update(source.read_bytes())
        stamp = output / f'generator-{index}.sha256'
        digest = recipe.hexdigest()
        if (stamp.is_file() and stamp.read_text(encoding='utf-8') == digest
                and all(path.is_file() for path in outputs)):
            continue
        subprocess.run([sys.executable, '-u', str(script), *arguments],
                       cwd=game_root, check=True)
        if not all(path.is_file() for path in outputs):
            raise ValueError('Title generator did not produce its declared outputs')
        stamp.write_text(digest, encoding='utf-8')


def prepare(game_root, rom, output):
    data = project_data(game_root, 'game-build.json')
    module = data['module']
    if not re.fullmatch(r'[A-Za-z_][A-Za-z_0-9]*', module):
        raise ValueError('Invalid cartridge module name')
    digest = hashlib.sha256(rom.read_bytes()).hexdigest()
    if digest != data['sha256']:
        raise ValueError('Unsupported cartridge revision')
    seeds = game_root / (module + '.toml')
    recipe = hashlib.sha256(digest.encode() + seeds.read_bytes())
    for source in sorted((ENGINE / 'recompiler').rglob('*.py')):
        recipe.update(source.relative_to(ENGINE).as_posix().encode())
        recipe.update(source.read_bytes())
    output.mkdir(parents=True, exist_ok=True)
    stamp = output / 'recipe.sha256'
    if (stamp.is_file() and stamp.read_text() == recipe.hexdigest()
            and (output / (module + '_dispatch.c')).is_file()
            and (output / (module + '_sources.cmake')).is_file()):
        print('Cartridge code is current:', module)
    else:
        subprocess.run([sys.executable, '-u', '-m', 'recompiler.cli.vbrecomp_codegen',
                        '--rom', str(rom), '--module', module, '--out', str(output),
                        '--seeds-toml', str(seeds)], cwd=ENGINE, check=True)
        stamp.write_text(recipe.hexdigest(), encoding='utf-8')
    prepare_inputs(game_root, rom, output, data)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game-root', required=True, type=Path)
    parser.add_argument('--rom', required=True, type=Path)
    parser.add_argument('--out', required=True, type=Path)
    args = parser.parse_args()
    prepare(args.game_root.resolve(), args.rom.resolve(strict=True), args.out.resolve())
