"""Build the paired TF|2 exposure shaders for a separate offline S3 profile.

Each input points at an extracted shaders/fxc folder or its package root.
The output is a new directory. Mounting the pair would affect all scenes
in that renderer, so this command never mounts it or edits a game.
"""

import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

if __package__:
    from .source_bloom import add_games, chunks, game_shaders, instructions, read_vcs, retail_checksum, write_vcs
else:
    from source_bloom import add_games, chunks, game_shaders, instructions, read_vcs, retail_checksum, write_vcs


# Whole-archive SHA-256 from the installed frontend packages. These pins also
# identify each single-program permutation, its literal constants and ABI.
METER = 'logluminance_ps40.vcs'
ADAPT = 'exposure_adaptation_ps40.vcs'
ARCHIVES = {
    METER: (
        'a90f973193b2be53368b33049ed4a2678c7b1546dc666f4175d92c36f52ef8e6',
        '08b96de75a15fcdf4edd38146cb070e93abb20d8ff96bccc397a9077aa8aa427',
    ),
    ADAPT: (
        'd3e83337fc90c54546b0fe16f5795ee3c36fdbb6f3d217624be6bc1a1b20c418',
        '2c3d9237c5256babe810deea67068c405ec73a5d24f588ac852186db9a539fe8',
    ),
}


def _read(folder, name, digest):
    path = Path(folder) / name
    if not path.is_file():
        path = Path(folder) / 'shaders' / 'fxc' / name
    if path.stat().st_size > 8192 or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError(f'Unsupported frontend shader archive {path}')
    header, records = read_vcs(path)
    if len(records) != 1 or records[0][0] != 0:
        raise ValueError(f'Expected a single permutation at index 0 in {path}')
    return header, records[0][1]


def _translate(name, source, target):
    original = dict(chunks(source))
    native = chunks(target)
    version, ops = instructions(dict(native)[b'SHDR'])
    _, src = instructions(original[b'SHDR'])
    if name == METER:
        # Keep S3 viewport scaling at cb2[44].xy and its sample. TF|2
        # meters log2(max(0.001, dot(rgb, float3(.299, .587, .114)))).
        ops = ops[:14] + src[14:]
    else:
        # The source converts log-mean luminance to linear and evaluates
        # its nonlinear response. Preserve the native exposure compensation,
        # snap, forced history cb2[41].y, t60, rate and clamp instructions.
        ops = ops[:8] + src[8:15] + ops[14:]
    words = version + [word for op in ops for word in op]
    words[1] = len(words)
    # The translated instructions have the source opcode sequence and
    # temporary count. Keep S3 reflection, signatures and register layout.
    replacements = {b'SHDR': struct.pack(f'<{len(words)}I', *words), b'STAT': original[b'STAT']}
    out = bytearray(target[: 32 + 4 * len(native)])
    for index, (tag, payload) in enumerate(native):
        payload = replacements.get(tag, payload)
        struct.pack_into('<I', out, 32 + 4 * index, len(out))
        out.extend(tag + struct.pack('<I', len(payload)) + payload)
    struct.pack_into('<I', out, 24, len(out))
    out[4:20] = retail_checksum(out)
    return bytes(out)


def build(source_dir, target_dir, output_dir):
    root = Path(output_dir).absolute()
    if root.exists() or root.is_symlink():
        raise FileExistsError(f'Use a new offline output directory: {root}')
    programs = {}
    report = {}
    for name, (source_hash, target_hash) in ARCHIVES.items():
        _, source = _read(source_dir, name, source_hash)
        header, target = _read(target_dir, name, target_hash)
        translated = _translate(name, source, target)
        programs[name] = (header, [(0, translated)])
        report[name] = dict(
            sourceVcsSha256=source_hash,
            targetVcsSha256=target_hash,
            shaderSha256=hashlib.sha256(translated).hexdigest(),
        )
    # Publish both halves together. A single replaced pass would interpret
    # its input in the wrong luminance space.
    root.parent.mkdir(parents=True, exist_ok=True)
    with rut_scratch.TemporaryDirectory(dir=root.parent, prefix='.exposure-') as scratch:
        stage = Path(scratch) / 'pair'
        for name, (header, records) in programs.items():
            write_vcs(stage / 'shaders' / 'fxc' / name, header, records)
        stage.rename(root)
    return dict(
        schema='resource-source-exposure-v1',
        output=str(root),
        programs=report,
        scope='offline pair, renderer-wide if mounted',
    )


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest='action', required=True)
    action = actions.add_parser('build')
    for flag in ('--source-dir', '--target-dir', '--output-dir'):
        action.add_argument(flag, metavar='FOLDER', type=Path, required=True)
    add_games(actions.add_parser('from-games', help='Build the pair from the installed games'))
    args = parser.parse_args(argv)
    if args.action == 'from-games':
        with rut_scratch.TemporaryDirectory(prefix='exposure-') as scratch:
            folders = game_shaders(args, Path(scratch), *(f'shaders/fxc/{name}' for name in ARCHIVES))
            result = build(*folders, args.output_dir)
    else:
        result = build(args.source_dir, args.target_dir, args.output_dir)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
