"""ReMDL adapter for the retained native datapoint/hierarchy animation codec."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import argparse
import json
import shutil
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[3]


def parser():
    result = argparse.ArgumentParser(
        description='Normalize native animation storage to S3 RLE while retaining supported metadata. Sampling is explicit.'
    )
    result.add_argument('--out', metavar='FOLDER', required=True, help='New output directory.')
    result.add_argument(
        '--rig', metavar='FILE.rrig|FILE.rmdl', type=Path, help='Matching RRIG, or the RMDL that has the skeleton. Required for loose RSEQ and models with externally owned rig metadata.'
    )
    result.add_argument(
        '--datapoint-mode',
        choices=['reject', 'sampled'],
        default='reject',
        help='Explicitly decode supported datapoint tracks to RLE.',
    )
    result.add_argument(
        '--hierarchy-mode',
        choices=['reject', 'valve2013-full-weight-sampled', 'valve2013-ramp-sampled'],
        default='reject',
        help='Explicit retained hierarchy bake profile; unsupported contexts are rejected.',
    )
    result.add_argument('input', metavar='FILE.rseq|FILE.mdl|FILE.rmdl', help='Native .rseq, .mdl or .rmdl file.')
    return result


def main(argv=None):
    args = parser().parse_args(argv)
    sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'modules/RePort/porting'))
    from resource_model.animations import parse_rseq, write_rseq, convert_model_sequences
    from resource_model.rigs import parse_skeleton, seed_model54
    from resource_model.identity import asset_guid
    from resource_model.binary import Reader
    from resource_model.input_files import read_input
    import universal_cleanup as cleanup

    source = cleanup.input_path(args.input)
    data = read_input(source)
    output = cleanup.checked(args.out)
    if output.exists():
        raise ValueError('Choose a new output directory; native inputs and previous outputs are preserved.')
    report = {
        'schema': 'resource-native-animation-normalization-v1',
        'source': str(source),
        'datapoint_mode': args.datapoint_mode,
        'hierarchy_mode': args.hierarchy_mode,
    }
    rig_path = cleanup.input_path(args.rig) if args.rig else None
    rig_data = read_input(rig_path) if rig_path else None
    extension = source.suffix.lower()
    model = data if extension in ('.mdl', '.rmdl') else None
    if rig_data is None and model is None:
        raise ValueError('Loose RSEQ normalization requires its matching --rig RRIG.')
    skeleton = parse_skeleton(rig_data if rig_data is not None else model)
    bones = len(skeleton.bones)
    rest = [
        {
            'position': bone.position,
            'quaternion': struct.unpack_from('<4f', bone.target_record, 44),
            'scale': bone.scale,
        }
        for bone in skeleton.bones
    ]
    if rig_data is None:
        # Reuse the codec's full relocation policy, including its refusal to
        # invent external include ownership or discard collision bindings.
        rig_data = bytes(
            seed_model54(
                model, rig=True, name='animrig/' + source.stem + '.rrig', animation_bank=skeleton.version == 54
            )
        )
    if struct.unpack_from('<i', rig_data, 4)[0] != 54:
        raise ValueError('An explicitly supplied matching rig must be an S3 RRIG or RMDL.')
    # A model has the skeleton the sequences need, but body parts too, so a copy of it is no rig file.
    is_rig = struct.unpack_from('<i', rig_data, 0xEC)[0] == 0
    sequences = []
    if extension == '.rseq':
        sequences.append(
            parse_rseq(data, bones, rest_pose=rest, datapoint_mode=args.datapoint_mode, conversion_report=report)
        )
    elif extension == '.rmdl':
        reader = Reader(data)
        count, table = reader.unpack('<ii', 0xC0)
        reader.slice(table, count * 208)
        for i in range(count):
            sequences.append(
                parse_rseq(
                    data,
                    bones,
                    base=table + i * 208,
                    rest_pose=rest,
                    datapoint_mode=args.datapoint_mode,
                    conversion_report=report,
                )
            )
    elif extension == '.mdl':
        reader = Reader(data)
        count, table = reader.unpack('<ii', 0xC0)
        reader.slice(table, count * 212)
        guids = {i: asset_guid(f'animseq/{source.stem}.sequence-{i:03}.rseq') for i in range(count)}
        converted = convert_model_sequences(
            data,
            bones,
            layer_guids=guids,
            hierarchy_mode=args.hierarchy_mode,
            conversion_report=report,
        )
        sequences = [parse_rseq(blob, bones) for blob in converted.values()]
    else:
        raise ValueError('Expected .rseq, .mdl or .rmdl input.')
    if not sequences:
        raise ValueError('The source has no animation sequences.')
    # Build every payload before publication. No failed partial bank is kept.
    files = {source.stem + '.rrig': rig_data} if is_rig else {}
    if not is_rig:
        report['rig'] = str(rig_path)
    entries = []
    for i, sequence in enumerate(sequences):
        name = f'{source.stem}.sequence-{i:03}.rseq'
        files[name] = write_rseq(sequence)
        entries.append(
            {
                'name': sequence.name,
                'path': name,
                'asset_path': f'animseq/{name}',
                'dependencies': [f'{layer.guid:016X}' for layer in sequence.layers],
            }
        )
    report['sequences'] = entries
    files[source.stem + '.normalization.json'] = json.dumps(report, indent=2).encode()
    total = sum(map(len, files.values()))
    output.mkdir(parents=True)
    # The user named this folder, so it is a result and never joins the retention of disposable builds.
    try:
        for name, payload in files.items():
            (output / name).write_bytes(payload)
    except BaseException:
        shutil.rmtree(output, ignore_errors=True)
        raise
    print(json.dumps({'output': str(output), 'sequences': len(sequences), 'bytes': total}))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
