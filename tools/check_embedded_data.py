#!/usr/bin/env python3
"""Inspect release programs for original-cartridge bytes and build paths.

  check_embedded_data.py --exe Game.exe --image original.vb --build-dir build \
      --game-root title --json embedded-data.json

The read-only original image is indexed at EVERY 16-byte position. Fills,
small alphabets, arithmetic counters and simple bit masks do not identify game
content and are ignored. A portable C helper performs the linear exact-byte
scan; it is built from the adjacent source into an explicit tool cache, never
into the source tree. Pass --tool-cache to share it between title builds.

Matches include file offsets, sections/symbols and available source evidence.
An executable section alone is NOT an exemption. Generated instruction/source
membership does NOT prove a function is dead. Such matches remain REVIEW, as do
unexplained matches; they are not automatically failed or silently approved.
An exact source data initializer in its linked object, a complete original
image, or an actual build/input path is a failure. Exit 1 means that evidence
was found; exit 0 means PASS and exit 2 means REVIEW. Unclassified matches
cannot silently become a passed package check. No matching nontrivial 16-byte content is a bounded byte check,
not a claim about shorter/common constants or unprovided BIOS images. Package
member checks separately exclude image/BIOS files from the release archive.
"""
from __future__ import annotations

import argparse
import bisect
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys

WINDOW = 16
ENGINE = Path(__file__).resolve().parents[1]


def digest(path):
    value = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def read_cache(build):
    path = build / 'CMakeCache.txt'
    if not path.is_file():
        return {}
    return dict(re.findall(r'^([^#/\s:][^:\r\n=]*):[^=\r\n]+=(.*)$',
                           path.read_text(encoding='utf-8'), re.MULTILINE))


def helper(cache, compiler):
    source = Path(__file__).with_name('embedded_scan.c')
    if not compiler:
        native = Path('C:/msys64/mingw64/bin/gcc.exe')
        compiler = str(native) if os.name == 'nt' and native.is_file() else (
            shutil.which('cc') or shutil.which('gcc') or shutil.which('clang'))
    if not compiler:
        raise SystemExit('Supply a native C compiler with --compiler')
    compiler = shutil.which(str(compiler)) or str(Path(compiler).resolve(strict=True))
    identity = hashlib.sha256(source.read_bytes() + compiler.encode()
                              + sys.platform.encode() + platform.machine().encode()).hexdigest()[:20]
    cache.mkdir(parents=True, exist_ok=True)
    program = cache / ('embedded-scan-' + identity + ('.exe' if os.name == 'nt' else ''))
    if not program.is_file():
        temporary = program.with_name(program.stem + '-' + str(os.getpid()) + program.suffix)
        command = [compiler, '-std=c99', '-O2', str(source), '-o', str(temporary)]
        if os.name == 'nt':
            command.append('-municode')
        subprocess.run(command, check=True)
        temporary.replace(program)
    return program, {'source_sha256': digest(source), 'compiler': compiler,
                     'program_sha256': digest(program)}


def native_matches(tool, image, program):
    result = subprocess.run([str(tool), str(image), str(program)], check=True,
                            stdout=subprocess.PIPE, text=True)
    matches, statistics = [], {}
    for line in result.stdout.splitlines():
        values = line.split('\t')
        if values[0] == 'S' and len(values) == 3:
            statistics = dict(eligible_image_windows=int(values[1]),
                              unique_image_windows=int(values[2]))
        elif values[0] == 'M' and len(values) == 5:
            matches.append(dict(program_offset=int(values[1]), image_offset=int(values[2]),
                                length=int(values[3]), equivalent_seed_positions=int(values[4])))
        else:
            raise SystemExit('Malformed native matcher output')
    return matches, statistics


def cstring(blob, offset, end):
    if not 0 <= offset < end <= len(blob):
        return ''
    stop = blob.find(b'\0', offset, end)
    return blob[offset:stop if stop >= 0 else end].decode('utf-8', 'replace')


def layout(blob):
    """File-backed PE/ELF sections and symbols; unsupported metadata exempts nothing."""
    sections, symbols = [], []
    endian, kind = 'little', 'unknown'
    try:
        def unpack(fmt, at):
            return struct.unpack_from(fmt, blob, at)
        if blob[:2] == b'MZ':
            pe, = unpack('<I', 0x3c)
            if blob[pe:pe + 4] != b'PE\0\0':
                return kind, endian, [], []
            coff = pe + 4
            _, count, _, symtab, nsyms, optional, _ = unpack('<HHIIIHH', coff)
            strings = symtab + nsyms * 18
            string_end = strings + unpack('<I', strings)[0] if symtab else 0
            table = coff + 20 + optional
            for index in range(count):
                at = table + index * 40
                raw_name = blob[at:at + 8].split(b'\0', 1)[0].decode('ascii', 'replace')
                if raw_name.startswith('/') and raw_name[1:].isdigit() and symtab:
                    raw_name = cstring(blob, strings + int(raw_name[1:]), string_end)
                virtual_size, address, size, offset = unpack('<IIII', at + 8)
                flags, = unpack('<I', at + 36)
                if offset + size > len(blob):
                    raise ValueError('PE section outside file')
                sections.append(dict(name=raw_name, offset=offset, size=size,
                                     address=address, executable=bool(flags & 0x20000000)))
            index = 0
            while symtab and index < nsyms:
                at = symtab + index * 18
                zero, string_at = unpack('<II', at)
                name = cstring(blob, strings + string_at, string_end) if not zero else (
                    blob[at:at + 8].split(b'\0', 1)[0].decode('utf-8', 'replace'))
                value, section, typ, storage, auxiliaries = unpack('<IhHBB', at + 8)
                if 0 < section <= len(sections) and storage in (2, 3) and not name.startswith('.'):
                    target = sections[section - 1]
                    if value < target['size']:
                        function = typ & 0x30 == 0x20
                        size = unpack('<I', at + 22)[0] if function and auxiliaries else 0
                        symbols.append(dict(name=name, offset=target['offset'] + value, size=size,
                                            section=section - 1, kind='function' if function else 'object'))
                index += 1 + auxiliaries
            kind = 'PE'
        elif blob[:4] == b'\x7fELF':
            wide = blob[4] == 2
            order = '<' if blob[5] == 1 else '>'
            endian = 'little' if order == '<' else 'big'
            if blob[4] not in (1, 2) or blob[5] not in (1, 2):
                raise ValueError('Unsupported ELF encoding')
            table, = unpack(order + ('Q' if wide else 'I'), 40 if wide else 32)
            entry, count, strings_index = unpack(order + 'HHH', 58 if wide else 46)
            headers = [unpack(order + ('IIQQQQIIQQ' if wide else 'IIIIIIIIII'), table + i * entry)
                       for i in range(count)]
            strings_header = headers[strings_index]
            for header in headers:
                name, typ, flags, address, offset, size, link, _, _, stride = header
                if typ != 8 and offset + size > len(blob):
                    raise ValueError('ELF section outside file')
                sections.append(dict(name=cstring(blob, strings_header[4] + name,
                                                  strings_header[4] + strings_header[5]),
                                     offset=offset, size=0 if typ == 8 else size,
                                     address=address, executable=bool(flags & 4)))
            for header in headers:
                if header[1] not in (2, 11) or not header[9]:
                    continue
                names = headers[header[6]]
                for at in range(header[4], header[4] + header[5], header[9]):
                    if wide:
                        name, info, _, section, value, size = unpack(order + 'IBBHQQ', at)
                    else:
                        name, value, size, info, _, section = unpack(order + 'IIIBBH', at)
                    if not 0 < section < len(sections) or info & 15 not in (1, 2):
                        continue
                    target = sections[section]
                    relative = value - target['address']
                    if 0 <= relative < target['size']:
                        symbols.append(dict(name=cstring(blob, names[4] + name, names[4] + names[5]),
                                            offset=target['offset'] + relative, size=size, section=section,
                                            kind='function' if info & 15 == 2 else 'object'))
            kind = 'ELF'
        # A zero COFF size is common. Infer a search bound, never proof of code.
        for section_index, section in enumerate(sections):
            group = sorted((s for s in symbols if s['section'] == section_index), key=lambda s: s['offset'])
            starts = sorted({s['offset'] for s in group})
            for symbol in group:
                after = bisect.bisect_right(starts, symbol['offset'])
                inferred = starts[after] if after < len(starts) else section['offset'] + section['size']
                symbol['end'] = min(section['offset'] + section['size'],
                                    symbol['offset'] + symbol['size'] if symbol['size'] else inferred)
                symbol['exact_size'] = bool(symbol['size'])
        return kind, endian, sections, symbols
    except (IndexError, ValueError, struct.error, OverflowError):
        return 'unknown/malformed', endian, [], []


def source_files(game, generated):
    files = []
    for root, folders in [(ENGINE, ['runtime/src', 'runtime/include']), (game, ['src'])]:
        if not root:
            continue
        tracked = subprocess.check_output(['git', '-C', str(root), 'ls-files', '-z', *folders])
        files.extend(root / os.fsdecode(name) for name in tracked.split(b'\0') if name)
    if game and (game / 'game-build.json').is_file():
        metadata = json.loads((game / 'game-build.json').read_text(encoding='utf-8'))
        files += [generated / name for item in metadata.get('generators', []) for name in item.get('outputs', [])]
    return [p for p in files if p.is_file() and p.suffix in ('.c', '.cpp', '.h', '.inc')]


def source_arrays(files, endian):
    arrays = {}
    pattern = re.compile(r'\b(?:const\s+)?(u?int(?:8|16|32|64)_t|unsigned\s+char|char)\s+'
                         r'(\w+)\s*\[[^]]*\]\s*=\s*\{([^{}]*)\}\s*;', re.S)
    for path in files:
        text = path.read_text(encoding='utf-8', errors='replace')
        for match in pattern.finditer(text):
            typ, name, body = match.groups()
            width = int(re.search(r'\d+', typ).group()) // 8 if re.search(r'\d+', typ) else 1
            body = re.sub(r'/\*.*?\*/|//[^\n]*', '', body, flags=re.S)
            tokens = [token.strip() for token in body.split(',') if token.strip()]
            if not tokens or any(not re.fullmatch(r'-?(?:0[xX][0-9a-fA-F]+|[0-9]+)[uUlL]*', t) for t in tokens):
                continue
            values = []
            for token in tokens:
                token = re.sub(r'[uUlL]+$', '', token)
                negative = token.startswith('-')
                literal = token[1:] if negative else token
                base = 16 if literal.lower().startswith('0x') else 8 if len(literal) > 1 and literal[0] == '0' else 10
                value = int(literal, base) * (-1 if negative else 1)
                values.append((value & ((1 << (width * 8)) - 1)).to_bytes(width, endian))
            payload = b''.join(values)
            if len(payload) >= WINDOW:
                arrays.setdefault(name, []).append(dict(file=str(path), line=text.count('\n', 0, match.start()) + 1,
                                                       payload=payload))
    return arrays


def generated_functions(directory, wanted):
    result = {}
    if not wanted:
        return result
    pattern = re.compile(r'/\* (vb_fn_[0-9A-Fa-f]{8}): 0x([0-9A-Fa-f]+)\.\.0x([0-9A-Fa-f]+) \*/')
    for path in sorted(set(directory.glob('*_full.c')) | set(directory.glob('*_part_*.c'))):
        with path.open(encoding='utf-8') as stream:
            for number, line in enumerate(stream, 1):
                match = pattern.search(line)
                if match and match[1] in wanted:
                    result[match[1]] = dict(file=str(path), line=number,
                                           guest_start=int(match[2], 16), guest_end=int(match[3], 16))
    return result


def path_hits(blob, paths):
    hits, lowered = [], blob.lower()
    # Require an actual printable path component, not a random three-byte
    # drive prefix in native instructions or compressed resources.
    prefixes = ('c:/users/', 'c:\\users\\', 'f:/', 'f:\\', 'g:/', 'g:\\')
    for encoding in ('ascii', 'utf-16-le', 'utf-16-be'):
        width = 1 if encoding == 'ascii' else 2
        for prefix in prefixes:
            needle = prefix.encode(encoding)
            at = lowered.find(needle)
            while at >= 0:
                end = at + len(needle)
                while end + width <= len(blob):
                    unit = blob[end:end + width]
                    value = unit[0] if width == 1 else int.from_bytes(unit, 'little' if encoding.endswith('le') else 'big')
                    if not 32 <= value < 127 or chr(value) in '"<>|':
                        break
                    end += width
                path = blob[at:end].decode(encoding)
                # A full input/build path is also checked exactly below.
                # Bare F:/ or G:/ byte coincidences grant no path finding.
                if prefix.startswith('c:') or (len(path) >= 8 and
                        (re.search(r'[\\/]', path[3:]) or re.search(r'\.[A-Za-z0-9]{1,8}$', path))):
                    hits.append(dict(offset=at, encoding=encoding, path=path))
                at = lowered.find(needle, at + len(needle))
    for path in paths:
        for form in {str(path), str(path).replace('\\', '/'), str(path).replace('/', '\\')}:
            if len(form) < 8:
                continue
            for encoding in ('utf-8', 'utf-16-le', 'utf-16-be'):
                needle = form.encode(encoding).lower()
                at = lowered.find(needle)
                while at >= 0:
                    hits.append(dict(offset=at, encoding=encoding, path=form))
                    at = lowered.find(needle, at + len(needle))
    return list({(h['offset'], h['encoding'], h['path']): h for h in hits}.values())


def inspect(program, image, image_bytes, tool, generated, files, forbidden_paths):
    matches, statistics = native_matches(tool, image, program)
    blob = program.read_bytes()
    kind, endian, sections, symbols = layout(blob)
    functions = generated_functions(generated, {
        name.group(0) for symbol in symbols if (name := re.search(r'vb_fn_[0-9A-Fa-f]{8}', symbol['name']))}) if matches else {}
    arrays = source_arrays(files, endian) if matches else {}
    by_offset = sorted(symbols, key=lambda s: s['offset'])
    starts = [s['offset'] for s in by_offset]
    for match in matches:
        offset, original, length = match['program_offset'], match['image_offset'], match['length']
        section = next((s for s in sections if s['offset'] <= offset < s['offset'] + s['size']), None)
        match['section'] = section['name'] if section else '<headers, overlay or unknown>'
        match['section_executable'] = section['executable'] if section else None
        match['classification'], match['evidence'] = 'unresolved', []
        last = bisect.bisect_right(starts, offset)
        # Equal-address aliases and the nearest bounded symbols, not all text.
        nearby = [s for s in by_offset[max(0, last - 16):last] if offset < s['end']]
        match['symbols'] = [{k: s[k] for k in ('name', 'offset', 'end', 'kind', 'exact_size')} for s in nearby]
        for symbol in nearby:
            native = re.search(r'vb_fn_[0-9A-Fa-f]{8}', symbol['name'])
            if symbol['kind'] == 'function' and native and native[0] in functions:
                source = dict(functions[native[0]])
                physical = source['guest_start'] & 0x07ffffff
                first = physical - 0x07000000
                if len(image_bytes) & (len(image_bytes) - 1) == 0:
                    first &= len(image_bytes) - 1
                if physical >= 0x07000000 and first <= original and original + length <= first + source['guest_end'] - source['guest_start'] and offset + length <= symbol['end']:
                    if match['classification'] == 'unresolved':
                        match['classification'] = 'generated_instruction_candidate'
                    source['note'] = 'Generated instruction correspondence; source/section membership does not prove deadness.'
                    match['evidence'].append(source)
            if symbol['kind'] != 'object':
                continue
            name = symbol['name'].lstrip('_')
            internal = re.match(r'ZL[0-9]+(.+)', name)
            if internal:
                name = internal[1]
            relative = offset - symbol['offset']
            for source in arrays.get(name, []):
                available = min(length, len(source['payload']) - relative)
                if relative >= 0 and available >= WINDOW and source['payload'][relative:relative + available] == image_bytes[original:original + available]:
                    match['classification'] = 'source_data_initializer'
                    match['evidence'].append(dict(file=source['file'], line=source['line'],
                                                  object=name, object_offset=relative, verified_bytes=available))
        if original == 0 and length >= len(image_bytes):
            match['classification'] = 'complete_original_image'
        match['program_offset_hex'] = hex(offset)
        match['image_offset_hex'] = hex(original)
    paths = path_hits(blob, forbidden_paths)
    failed = bool(paths) or any(m['classification'] in ('source_data_initializer', 'complete_original_image') for m in matches)
    result = 'FAIL' if failed else 'REVIEW' if matches else 'PASS'
    return dict(binary=str(program), binary_sha256=digest(program), format=kind,
                result=result, window=WINDOW, statistics=statistics, matches=matches, forbidden_paths=paths)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--exe', required=True, type=Path, action='append')
    parser.add_argument('--image', '--rom', type=Path)
    parser.add_argument('--build-dir', required=True, type=Path)
    parser.add_argument('--game-root', type=Path)
    parser.add_argument('--generated-dir', type=Path)
    parser.add_argument('--tool-cache', type=Path)
    parser.add_argument('--compiler', type=Path)
    parser.add_argument('--forbid-path', type=Path, action='append', default=[])
    parser.add_argument('--json', type=Path)
    args = parser.parse_args()
    build = args.build_dir.resolve()
    cache = read_cache(build)
    image = args.image or (Path(cache['VBRECOMP_ROM']) if cache.get('VBRECOMP_ROM') else None)
    if not image:
        parser.error('Supply the original image with --image, or its configured --build-dir')
    image = image.resolve(strict=True)
    game = args.game_root or (Path(cache['CMAKE_HOME_DIRECTORY']) if cache.get('CMAKE_HOME_DIRECTORY') else None)
    game = game.resolve() if game else None
    image_sha = digest(image)
    if game and (game / 'game-build.json').is_file():
        expected = json.loads((game / 'game-build.json').read_text(encoding='utf-8'))['sha256']
        if image_sha != expected:
            raise SystemExit('The supplied original image differs from the declared title identity')
    generated = (args.generated_dir or Path(cache.get('VBRECOMP_GENERATED_DIR', str(build / 'generated')))).resolve()
    tool, recipe = helper((args.tool_cache or build / 'tool-cache').resolve(), args.compiler)
    paths = [image, image.parent, build, *args.forbid_path]
    files = source_files(game, generated)
    image_bytes = image.read_bytes()
    results = [inspect(path.resolve(strict=True), image, image_bytes, tool, generated, files, paths) for path in args.exe]
    report = dict(image=str(image), image_sha256=image_sha, helper=recipe, programs=results,
                  limits='16-byte nontrivial matches only; repeated seeds use one verified original offset. '
                         'REVIEW matches require source interpretation and are not declared dead or assets automatically.')
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    for result in results:
        print(f"{Path(result['binary']).name}: {result['result']}; {len(result['matches'])} exact image runs, "
              f"{len(result['forbidden_paths'])} forbidden paths")
        for match in result['matches']:
            print(f"  program {match['program_offset_hex']} +{match['length']} = image "
                  f"{match['image_offset_hex']}; {match['section']}; {match['classification']}")
            for evidence in match['evidence']:
                print(f"    source {evidence['file']}:{evidence['line']}")
        for found in result['forbidden_paths']:
            print(f"  path at {hex(found['offset'])} ({found['encoding']}): {found['path']}")
    return 1 if any(row['result'] == 'FAIL' for row in results) else (
        2 if any(row['result'] == 'REVIEW' for row in results) else 0)


if __name__ == '__main__':
    raise SystemExit(main())
