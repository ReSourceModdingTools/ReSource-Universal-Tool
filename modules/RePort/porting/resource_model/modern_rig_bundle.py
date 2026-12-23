"""Original loose modern-rig orchestration with exact source/control receipts."""

import hashlib
import json
import math
from pathlib import Path

from .binary import FormatError
from .bundle import asset_path
from .input_files import read_input, decode_control
from .modern_rigs import convert_modern_rig, parse_modern_rig, write_modern_rig
from .rigs import parse_skeleton
from .rig_contracts import verify_external_rig_contract
from .identity import asset_guid


def _sequence_order(value):
    if value is None:
        return None
    if not isinstance(value, (list, tuple)) or len(value) > 65536:
        raise FormatError('Sequence order must be a bounded list of original integer indices')
    result = list(value)
    if any(type(index) is not int or index < 0 for index in result) or len(set(result)) != len(result):
        raise FormatError('Sequence order contains an invalid, bool or duplicate original index')
    return result


def convert_modern_rig_bundle(
    source,
    *,
    input_season,
    output_season=3,
    asset_name=None,
    sequence_order=None,
    sequence_order_file=None,
    allow_unresolved_sequences=False,
    position_tolerance=0.01,
    angular_tolerance=0.001,
    external_contract=None,
    external_contract_file=None,
):
    """Return one loose rig plus conversion.json; never invent external GUIDs.

    A sequence order resolves numeric transitions only. It does not prove the
    external ARIG asset identity contract or make the result ready to package.
    """
    if type(output_season) is not int or output_season not in (3, 21):
        raise FormatError('Modern rig output season must be3 or21')
    if type(allow_unresolved_sequences) is not bool:
        raise FormatError('allow_unresolved_sequences must be a boolean')
    if sequence_order is not None and sequence_order_file is not None:
        raise FormatError('Supply sequence_order or sequence_order_file, not both')
    for tolerance in (position_tolerance, angular_tolerance):
        if type(tolerance) not in (int, float) or not math.isfinite(tolerance) or tolerance < 0:
            raise FormatError('Modern rig tolerances must be finite nonnegative numbers')
    path = Path(source)
    inputs = {}
    if external_contract is not None and external_contract_file is not None:
        raise FormatError('Supply external_contract or external_contract_file, not both')
    if external_contract_file is not None:
        contract_control = Path(external_contract_file)
        control_raw = read_input(contract_control, 16 * 1024**2)
        external_contract = decode_control(control_raw)
        inputs[str(contract_control.resolve())] = hashlib.sha256(control_raw).hexdigest()
    if external_contract is not None:
        verify_external_rig_contract(external_contract)
        external_contract = json.loads(json.dumps(external_contract))
        inputs.update({row['path']: row['sha256'] for row in external_contract['inputs']})
    name = asset_path(
        asset_name or (external_contract['owner']['path'] if external_contract else f'mdl/{path.stem}.rrig')
    )
    if not name.endswith('.rrig'):
        raise FormatError('Modern rig asset name must end in .rrig')
    order_file = None
    if sequence_order_file is not None:
        control = Path(sequence_order_file)
        raw = read_input(control, 16 * 1024**2)
        parsed = decode_control(raw)
        if set(parsed) != {'sequence_order'}:
            raise FormatError('Sequence order JSON requires exactly the sequence_order key')
        sequence_order = parsed['sequence_order']
        if sequence_order is None:
            raise FormatError('Sequence order JSON must contain an integer list, not null')
        order_file = str(control.resolve())
        inputs[order_file] = hashlib.sha256(raw).hexdigest()
    order = _sequence_order(sequence_order)
    if external_contract is not None:
        count = len(external_contract['sequences'])
        if order is None:
            order = list(range(count))
        if sorted(order) != list(range(count)):
            raise FormatError('External rig contract requires a complete permutation of original sequence identities')
    data = read_input(path)
    inputs[str(path.resolve())] = hashlib.sha256(data).hexdigest()
    native, source_report = convert_modern_rig(
        data,
        input_season=input_season,
        name=name,
        sequence_order=order,
        allow_unresolved_sequences=allow_unresolved_sequences,
    )
    if external_contract is not None:
        if asset_guid(source_report['source_name']) != int(external_contract['owner']['guid'], 16):
            raise FormatError('Modern source internal identity does not match external ARIG owner')
        source_report['external_sequence_guids'] = [row['guid'] for row in external_contract['sequences']]
        source_report['external_sequence_contract_resolved'] = True
        source_report['sequence_reference_source'] = (
            'Verified caller-selected native dependency export and asset report'
        )
    skeleton = parse_skeleton(native, 54)
    bones = len(skeleton.bones)
    if output_season == 21:
        raw, output_report = write_modern_rig(
            native, output_season=21, position_tolerance=position_tolerance, angular_tolerance=angular_tolerance
        )
        checked = parse_modern_rig(raw, input_season=21)
        if len(checked.bones) != bones:
            raise FormatError('Season21 rig validation changed bone count')
    else:
        raw = native
        output_report = {
            'target_profile': 'S3 RRIG8',
            'bones': bones,
            'sha256': hashlib.sha256(raw).hexdigest(),
            'native_validation': 'Original S3 skeleton parser',
            'runtime_validation': 'not performed',
        }
    report = {
        'role': 'modern-animation-rig',
        'route': 'modern-rrig-to-season21' if output_season == 21 else 'modern-rrig-to-s3',
        'bones': bones,
        'input_season': input_season,
        'output_season': output_season,
        'source_report': source_report,
        'output_report': output_report,
        'sequence_order': order,
        'sequence_order_file': order_file,
        'allow_unresolved_sequences': allow_unresolved_sequences,
        'position_tolerance': position_tolerance,
        'angular_tolerance': angular_tolerance,
        'packaging_ready': False,
        'external_sequence_contract_resolved': False,
        'runtime_validation': 'not performed',
    }
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3' if output_season == 3 else 'Apex season21',
        'inputs': inputs,
        'rig': name,
        'input_season': input_season,
        'output_season': output_season,
        'packaging_ready': False,
        'external_sequence_contract_resolved': False,
        'report': report,
        'outputs': {name: {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()}},
    }
    if external_contract is not None:
        verify_external_rig_contract(external_contract)
        if external_contract_file is not None:
            current = read_input(contract_control, len(control_raw))
            if current != control_raw:
                raise FormatError('External rig contract control changed during conversion')
        if read_input(path, len(data)) != data:
            raise FormatError('Modern rig source changed during external-contract conversion')
        links = [external_contract['sequences'][index]['path'] for index in order]
        receipt['external_rig_contract'] = external_contract
        receipt['external_sequence_contract_resolved'] = True
        receipt['packaging_contract'] = {'rig': {'$sequences': links}}
        report['external_sequence_contract_resolved'] = True
        report['sequence_payload_closure_verified'] = False
        report['external_dependency_count'] = len(set(row['guid'] for row in external_contract['sequences']))
        report['warnings'] = [
            'Ordered sequence identities are resolved, but converted target sequence payload closure is not supplied; output is not packaging-ready.'
        ]
    # Without external evidence there is deliberately no $sequences array.
    outputs = {name: raw, 'conversion.json': (json.dumps(receipt, indent=2) + '\n').encode('utf8')}
    return outputs, receipt
