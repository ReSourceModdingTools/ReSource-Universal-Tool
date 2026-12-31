"""Original bounded file orchestration for explicit RMDL12.1 model pairs."""

import hashlib
import json
import struct
from pathlib import Path

from .binary import FormatError
from .bundle import asset_path
from .format_profiles import limit
from .input_files import read_input, decode_control
from .concurrency import resolve_execution
from .modern_model import PROFILE, as_layout12_1, convert_model12_1, preflight_model12_1_resources
from .model_contracts import verify_external_model_contract


def convert_modern_model_bundle(
    source,
    *,
    source_profile=PROFILE,
    vg=None,
    asset_name=None,
    weight_profile='packed-three',
    metadata_profile='s3-texture-streaming-mesh48',
    external=None,
    native_physics=None,
    material_map=None,
    material_map_file=None,
    external_model_contract=None,
    external_model_contract_file=None,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
    surface_mapping=None,
    surface_mapping_file=None,
    omit_included_models=False,
):
    from .animations import validate_codec_controls

    validate_codec_controls(datapoint_basis, compression_error)
    if surface_mapping is not None and surface_mapping_file is not None:
        raise FormatError('Supply one surface mapping source')
    if source_profile != PROFILE:
        raise FormatError('Select explicit apex-v12.1-rmdl model profile')
    if material_map is not None and material_map_file is not None:
        raise FormatError('Supply one material map source')
    if external_model_contract is not None and external_model_contract_file is not None:
        raise FormatError('Supply one external MODEL contract source')
    source = Path(source).resolve()
    vg_path = Path(vg).resolve() if vg is not None else source.with_suffix('.vg')
    name = asset_path(asset_name or f'mdl/{source.stem}.rmdl')
    if not name.startswith('mdl/') or not name.endswith('.rmdl'):
        raise FormatError('Modern model identity requires a relative mdl/ path ending in .rmdl')
    if source == vg_path:
        raise FormatError('Model and geometry inputs must be separate files')
    paths = [source, vg_path]
    if external is not None:
        paths.append(Path(external).resolve())
    if native_physics is not None:
        paths.append(Path(native_physics).resolve())
    sizes = [path.stat().st_size for path in paths]
    if any(size > limit('file_bytes') for size in sizes):
        raise FormatError('Modern model input is larger than its int32 offsets reach')
    admission = resolve_execution(1, 'serial', 1, expanded_work_bytes=8 * sum(sizes))
    buffers = [read_input(path, maximum=size) for path, size in zip(paths, sizes)]
    inputs = {str(path): hashlib.sha256(raw).hexdigest() for path, raw in zip(paths, buffers)}
    unchanged = list(buffers)
    buffers[0], left_out = as_layout12_1(buffers[0])
    if omit_included_models and struct.unpack_from('<i', buffers[0], 324)[0] == -1:
        # The names of these models are in the archive the model came from, not in the model.
        buffers[0] = buffers[0][:324] + bytes(8) + buffers[0][332:]
        left_out['included_models'] = True
    external_raw = buffers[2] if external is not None else None
    physics_raw = buffers[2 + (external is not None)] if native_physics is not None else None
    forecast = preflight_model12_1_resources(buffers[0], vg_bytes=len(buffers[1]))
    admission = resolve_execution(
        1,
        'serial',
        1,
        expanded_work_bytes=forecast['estimated_peak_decode_bytes']
        + (192 * 1024**2 if event_policy != 'preserve' else 0)
        + 8 * len(external_raw or b'')
        + 40 * len(physics_raw or b''),
    )
    controls = []
    for path, kind in (
        (material_map_file, 'materials'),
        (external_model_contract_file, 'contract'),
        (surface_mapping_file, 'surfaces'),
    ):
        if path is None:
            continue
        location = Path(path).resolve()
        raw = read_input(location)
        parsed = decode_control(raw)
        inputs[str(location)] = hashlib.sha256(raw).hexdigest()
        controls.append((location, raw))
        if kind == 'materials':
            material_map = parsed
        elif kind == 'surfaces':
            surface_mapping = parsed
        else:
            external_model_contract = parsed
    if external_model_contract is not None:
        verify_external_model_contract(external_model_contract)
        external_model_contract = json.loads(json.dumps(external_model_contract))
        for row in external_model_contract['inputs']:
            inputs[row['path']] = row['sha256']
    native, geometry, report = convert_model12_1(
        buffers[0],
        buffers[1],
        source_profile=source_profile,
        weight_profile=weight_profile,
        metadata_profile=metadata_profile,
        external=external_raw,
        native_physics=physics_raw,
        name=name,
        material_map=material_map,
        external_model_contract=external_model_contract,
        event_policy=event_policy,
        datapoint_basis=datapoint_basis,
        compression_error=compression_error,
        surface_mapping=surface_mapping,
    )
    report['left_out'] = left_out
    outputs = {name: native, name[:-5] + '.vg': geometry}
    if report['physics'] is not None:
        details = report['physics']
        offset = details['source_offset']
        payload = buffers[0][offset : offset + details['size']] if offset is not None else physics_raw
        if (
            payload is None
            or len(payload) != details['size']
            or hashlib.sha256(payload).hexdigest() != details['sha256']
        ):
            raise FormatError('Exact native PHY companion does not match the converted model receipt')
        outputs[name[:-5] + '.phy'] = payload
    report['resource_admission'] = admission
    report['resource_forecast'] = forecast
    report['input_season_profile'] = 'RMDL12.1 / RSEQ7.1; explicit profile, not guessed from IDST54'
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3',
        'model': name,
        'inputs': inputs,
        'report': report,
        'packaging_ready': False,
        'dependency_payload_closure_verified': False,
        'outputs': {
            path: {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()} for path, raw in outputs.items()
        },
    }
    if external_model_contract is not None:
        receipt['external_model_contract'] = external_model_contract
        receipt['external_model_contract_resolved'] = True
        receipt['packaging_contract'] = {
            'model': {
                '$animrigs': [row['path'] for row in external_model_contract['rigs']],
                '$sequences': [row['path'] for row in external_model_contract['sequences']],
            }
        }
        report['external_animation_identities'] = {
            'rigs': external_model_contract['rigs'],
            'sequences': external_model_contract['sequences'],
        }
        verify_external_model_contract(external_model_contract)
    for path, raw in [*zip(paths, unchanged), *controls]:
        if read_input(path, maximum=len(raw)) != raw:
            raise FormatError('Modern model input/control changed during conversion')
    outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
    return outputs, receipt
