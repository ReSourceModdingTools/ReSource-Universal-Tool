"""Original loose-sequence conversion with explicit input format selection."""

import hashlib
import json
from pathlib import Path
from .animations import parse_rseq, write_rseq, required_animation_data_guids, apply_event_policy
from .binary import FormatError
from .bundle import asset_path
from .rest_pose import read_rest_pose
from .input_files import read_input


def convert_sequence_bundle(
    source,
    *,
    bone_count,
    input_season,
    external=None,
    asset_name=None,
    animation_data=None,
    rest_rig=None,
    datapoint_mode='reject',
    output_season=3,
    section_mode='preserve',
    datapoint_profile='converter',
    datapoint_tail='reject',
    datapoint_movement='dense',
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
):
    from .animations import validate_codec_controls

    validate_codec_controls(datapoint_basis, compression_error)
    if not isinstance(bone_count, int) or not 0 < bone_count <= 256:
        raise FormatError('S3 sequence conversion requires a skeleton bone count from 1 to 256')
    source = Path(source)
    data = read_input(source)
    name = asset_path(asset_name or f'animseq/{source.stem}.rseq')
    if not name.endswith('.rseq'):
        raise FormatError('Sequence asset name must end in .rseq')
    inputs = {str(source.resolve()): hashlib.sha256(data).hexdigest()}
    external_data = None
    if external is not None:
        external = Path(external)
        external_data = read_input(external)
        inputs[str(external.resolve())] = hashlib.sha256(external_data).hexdigest()
    assets = {}
    required = required_animation_data_guids(data, input_season=input_season)
    supplied = {}
    for guid, filename in (animation_data or {}).items():
        try:
            identity = int(guid, 16) if isinstance(guid, str) else int(guid)
        except (ValueError, TypeError) as error:
            raise FormatError('Animation data keys must be hexadecimal GUIDs') from error
        if not 0 <= identity < 1 << 64 or identity in supplied:
            raise FormatError('Invalid or duplicate animation data GUID')
        supplied[identity] = filename
    missing = required - set(supplied)
    if missing:
        raise FormatError('Missing animation data GUIDs: ' + ', '.join(f'{v:016X}' for v in sorted(missing)))
    for identity in sorted(required):
        filename = supplied[identity]
        path = Path(filename)
        raw = read_input(path)
        assets[identity] = raw
        inputs[str(path.resolve())] = hashlib.sha256(raw).hexdigest()
    pose = None
    if rest_rig is not None:
        rest_rig = Path(rest_rig)
        rig_data = read_input(rest_rig)
        inputs[str(rest_rig.resolve())] = hashlib.sha256(rig_data).hexdigest()
        pose = read_rest_pose(rig_data, bone_count)
    codec_report = {}
    parsed = parse_rseq(
        data,
        bone_count,
        input_season=input_season,
        external=external_data,
        animation_data=assets,
        rest_pose=pose,
        datapoint_mode=datapoint_mode,
        conversion_report=codec_report,
        section_mode=section_mode,
        datapoint_profile=datapoint_profile,
        datapoint_tail=datapoint_tail,
        datapoint_movement=datapoint_movement,
        datapoint_basis=datapoint_basis,
        compression_error=compression_error,
    )
    apply_event_policy(parsed, event_policy=event_policy, conversion_report=codec_report)
    converted = write_rseq(parsed, output_season=output_season)
    parse_rseq(converted, bone_count, input_season=output_season)
    receipt = {
        'schema': 1,
        'target': f'Apex S{output_season}',
        'inputs': inputs,
        'report': {
            'input_season': input_season,
            'bones': bone_count,
            'animations': len(parsed.animations),
            'blends': len(parsed.blends),
            'datapoint_basis': datapoint_basis,
            'compression_error': compression_error,
            'event_policy': event_policy,
            'datapoint_mode': datapoint_mode,
            'section_mode': section_mode,
            'codec_report': codec_report,
            'output_season': output_season,
            'datapoint_profile': datapoint_profile,
            'datapoint_tail': datapoint_tail,
            'datapoint_movement': datapoint_movement,
            'runtime_validation': 'not performed',
        },
        'outputs': {name: {'size': len(converted), 'sha256': hashlib.sha256(converted).hexdigest()}},
    }
    return {name: converted, 'conversion.json': (json.dumps(receipt, indent=2) + '\n').encode()}, receipt
