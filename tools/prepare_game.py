"""Generate a title in the build tree from its unchanged original cartridge."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ENGINE = Path(__file__).resolve().parents[1]


def prepare(game_root, rom, output):
    data = json.loads((game_root / 'game-build.json').read_text(encoding='utf-8'))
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
        return
    subprocess.run([sys.executable, '-u', '-m', 'recompiler.cli.vbrecomp_codegen',
                    '--rom', str(rom), '--module', module, '--out', str(output),
                    '--seeds-toml', str(seeds)], cwd=ENGINE, check=True)
    stamp.write_text(recipe.hexdigest(), encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game-root', required=True, type=Path)
    parser.add_argument('--rom', required=True, type=Path)
    parser.add_argument('--out', required=True, type=Path)
    args = parser.parse_args()
    prepare(args.game_root.resolve(), args.rom.resolve(strict=True), args.out.resolve())
