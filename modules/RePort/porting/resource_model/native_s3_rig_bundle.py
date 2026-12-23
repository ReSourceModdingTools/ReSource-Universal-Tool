"""Original byte-exact S3 ARIG4/RSEQ7 assembly with external ownership proof."""

import hashlib
import json
import struct
from collections import deque
from pathlib import Path

from .animations import parse_rseq
from .binary import FormatError, Reader
from .bundle import asset_path
from .input_files import read_input
from .rig_contracts import load_external_rig_contract, verify_external_rig_contract
from .rigs import parse_skeleton
from .identity import asset_guid
from .concurrency import available_memory, memory_byte_budget, resolve_execution

MAX_TOTAL = memory_byte_budget()


def validate_native_sequence_indices(data, sequence_count):
    """Check native S3 absolute node tables without rewriting any bytes."""
    r = Reader(data)
    count = r.i32(252)
    r.count(count, 4, 0, 'node count')
    names, table = r.i32(260), r.i32(268)
    r.range(names, count * 4)
    r.range(table, count * 4)
    indices = set()
    for i in range(count):
        r.cstring(r.i32(names + i * 4))
        at = r.i32(table + i * 4)
        n = r.i32(at)
        if not 0 <= n <= count * count:
            raise FormatError('Native rig transition count exceeds its bounded profile')
        r.range(at + 4, n * 4)
        for j in range(n):
            target, sequence = r.unpack('<HH', at + 4 + j * 4)
            if target > count or sequence >= sequence_count:
                raise FormatError('Native rig transition exceeds authoritative node/sequence ownership')
            indices.add(sequence)
    return sorted(indices)


def preflight_native_sequence_resources(data, bones):
    """Read descriptor resource bounds before expanding any native channels."""
    r = Reader(data)
    r.range(0, 208)
    count = r.i32(56)
    table = r.i32(60)
    r.count(count, 4, 0, 'blend count')
    r.range(table, count * 4)
    seen = set()
    frames_total = auxiliary = rules_total = 0
    for index in range(count):
        at = r.i32(table + index * 4)
        if at in seen:
            continue
        seen.add(at)
        r.range(at, 52)
        frames, rules = r.i32(at + 16), r.i32(at + 36)
        # Expansion is bounded by the caller's measured-memory check on the returned estimate.
        if frames < 1 or rules < 0:
            raise FormatError('Native sequence duration/IK count is invalid')
        frames_total += frames
        rules_total += rules
        auxiliary += frames * (rules * 6 + (4 if r.i32(at + 28) else 0))
    estimate = frames_total * bones * 192 + auxiliary * 32 + rules_total * 2048
    if estimate > memory_byte_budget():
        raise FormatError('Native sequence duration/IK expansion exceeds the measured memory allowance')
    return {
        'unique_animations': len(seen),
        'total_animation_frames': frames_total,
        'estimated_expanded_work_bytes': estimate,
        'estimate_basis': 'Conservative 192 bytes per bone-frame, 32 per auxiliary scalar, 2048 per IK rule; not measured allocation.',
    }


def _file_size(path):
    path = Path(path)
    if not path.is_file():
        raise FormatError('Native rig input is not a regular file: ' + str(path))
    size = path.stat().st_size
    if size > 512 * 1024**2:
        raise FormatError('Native rig input exceeds its 512MiB byte limit')
    return size


def convert_native_rig_bundle(
    source, *, asset_name, source_profile='apex-s3-arig4', dependency_rson, asset_manifest, sequence_files=None
):
    """Preserve native bytes; require complete sequence/layer payload closure.

    sequence_files is an explicit asset-path mapping to a file or {path,external}
    file pair, or a selected root whose exact known asset paths are read. It is
    never used to search game directories or invent asset names.
    """
    if source_profile != 'apex-s3-arig4':
        raise FormatError('Native rig requires explicit apex-s3-arig4 profile')
    name = asset_path(asset_name)
    contract = load_external_rig_contract(dependency_rson, asset_manifest=asset_manifest, owner_name=name)
    path = Path(source).resolve()
    source_size = _file_size(path)
    retained_budget = available_memory()
    if retained_budget is None:
        raise FormatError('Cannot measure available memory for the native rig budget')

    def admit(size, expanded=0):
        return resolve_execution(1, 'serial', 1, size, expanded_work_bytes=expanded)

    admit(source_size)
    if source_size > retained_budget:
        raise FormatError('Native rig retained output exceeds available-memory budget')
    raw = read_input(path, source_size)
    if len(raw) < 548 or struct.unpack_from('<i', raw, 80)[0] != len(raw):
        raise FormatError('Native rig declared length must match the complete input buffer')
    skeleton = parse_skeleton(raw, 54)
    bones = len(skeleton.bones)
    try:
        source_identity = asset_path(skeleton.name.decode('ascii'))
    except (UnicodeError, ValueError) as error:
        raise FormatError('Native rig internal name lacks authoritative asset identity') from error
    if asset_guid(source_identity) != int(contract['owner']['guid'], 16):
        raise FormatError('Native rig internal asset identity does not match selected export owner')
    if struct.unpack_from('<i', raw, 184)[0] or struct.unpack_from('<i', raw, 192)[0]:
        raise FormatError('ARIG4 ownership requires external sequences, not an embedded model animation bank')
    inputs = {row['path']: row['sha256'] for row in contract['inputs']}
    input_rows = {row['path']: dict(row) for row in contract['inputs']}
    total = sum(row['size'] for row in input_rows.values())

    def retain(file, data):
        nonlocal total
        resolved = str(Path(file).resolve())
        proof = {'path': resolved, 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
        if resolved in input_rows:
            if input_rows[resolved] != proof:
                raise FormatError('Native rig input changed while being assembled')
        else:
            total += len(data)
            if total > MAX_TOTAL:
                raise FormatError('Native rig input closure does not fit in available memory')
            input_rows[resolved] = proof
            inputs[resolved] = proof['sha256']

    retain(path, raw)
    catalog = {row['guid']: row for row in contract['sequence_assets']}
    ordered = contract['sequences']
    required = {row['guid']: row for row in ordered}
    transition_indices = validate_native_sequence_indices(raw, len(ordered))
    if not set(required) <= set(catalog):
        raise FormatError(
            'Complete native sequence closure requires ASEQ identity/version records in the export report'
        )
    selected_root = None
    files = {}
    if isinstance(sequence_files, (str, Path)):
        selected_root = Path(sequence_files).resolve()
        if not selected_root.is_dir():
            raise FormatError('Selected native sequence root is not a directory')
    elif sequence_files is not None:
        if not isinstance(sequence_files, dict):
            raise FormatError('Native sequence files must be a bounded explicit asset-path mapping')
        known = {row['path'].casefold() for row in catalog.values()}
        for key, value in sequence_files.items():
            key = asset_path(key).casefold()
            if key in files or key not in known:
                raise FormatError('Unknown or duplicate native sequence mapping identity')
            if isinstance(value, (str, Path)):
                value = {'path': value}
            if not isinstance(value, dict) or set(value) - {'path', 'external'} or 'path' not in value:
                raise FormatError('Native sequence mapping requires path and optional external')
            if any(not isinstance(item, (str, Path)) for item in value.values()):
                raise FormatError('Native sequence file selections must be filesystem paths')
            files[key] = value
    outputs = {name: raw}
    retained_bytes = len(raw)
    sequence_rows = []
    queue = deque(required)
    scheduled = set(required)
    done = set()
    missing = []
    while queue:
        guid = queue.popleft()
        if guid in done:
            continue
        done.add(guid)
        record = catalog.get(guid)
        if record is None:
            raise FormatError('Native sequence layer GUID lacks an exported asset identity: ' + guid)
        if record['asset_version'] != 7:
            raise FormatError('Native S3 rig closure requires ASEQ7 assets')
        route = asset_path(record['path'])
        selection = files.get(route.casefold())
        if selection is None and selected_root is not None:
            selected = selected_root.joinpath(*route.split('/')).resolve()
            if not selected.is_relative_to(selected_root):
                raise FormatError('Native sequence path escapes the selected root')
            selection = {'path': selected}
        if selection is None or not Path(selection['path']).is_file():
            missing.append(route)
            continue
        size = _file_size(selection['path'])
        external_size = _file_size(selection['external']) if 'external' in selection else 0
        if retained_bytes + size > retained_budget:
            raise FormatError('Native rig retained output exceeds available-memory budget')
        admit(size + external_size, retained_bytes + 64 * (size + external_size))
        data = read_input(selection['path'], size)
        retain(selection['path'], data)
        external = None
        if 'external' in selection:
            external = read_input(selection['external'], external_size)
            retain(selection['external'], external)
        forecast = preflight_native_sequence_resources(data, bones)
        admit(
            size + external_size,
            forecast['estimated_expanded_work_bytes'] + retained_bytes + 64 * (size + external_size),
        )
        seq = parse_rseq(data, bones, external=external, input_season=3)
        layers = []
        for layer in seq.layers:
            if not layer.guid:
                raise FormatError(
                    'Native byte-exact layer has no authoritative GUID; numeric cache ownership is unresolved'
                )
            child = '0x%016X' % layer.guid
            layers.append(child)
            if child not in catalog:
                raise FormatError('Native sequence layer is outside the authoritative export closure: ' + child)
            if child not in scheduled:
                queue.append(child)
                scheduled.add(child)
        outputs[route] = data
        retained_bytes += len(data)
        if external is not None:
            raise FormatError(
                'External native sequence payload packaging ownership requires a verified target companion contract'
            )
        sequence_rows.append(
            {
                'path': route,
                'guid': guid,
                'asset_version': 7,
                'layer_guids': layers,
                'size': len(data),
                'sha256': hashlib.sha256(data).hexdigest(),
                'resource_forecast': forecast,
            }
        )
    if missing:
        raise FormatError(
            'Native rig sequence payload closure is incomplete: '
            + ', '.join(missing[:8])
            + (' ...' if len(missing) > 8 else '')
            + '; inspect identities with load_external_rig_contract'
        )
    # Keep the original ARIG array order, including repeated references.
    order = [row['path'] for row in ordered]
    entries = [{'_type': 'aseq', '_path': row['path']} for row in sequence_rows]
    entries.append({'_type': 'arig', '_path': name, '$sequences': order})
    verify_external_rig_contract(contract)
    for row in input_rows.values():
        checked = read_input(row['path'], row['size'])
        if len(checked) != row['size'] or hashlib.sha256(checked).hexdigest() != row['sha256']:
            raise FormatError('Native rig source/control input changed before assembly completed')
    warnings = [
        'Native ARIG and RSEQ bytes are unchanged; structural validation does not establish game playback.',
        'Consuming model ordered $animrigs ownership is a separate contract and is not fabricated here.',
    ]
    report = {
        'role': 'native-animation-rig',
        'source_profile': source_profile,
        'bones': bones,
        'source_bytes': len(raw),
        'source_sha256': hashlib.sha256(raw).hexdigest(),
        'source_header_include_fields': list(struct.unpack_from('<iii', raw, 344)),
        'raw_bytes_preserved': True,
        'ordered_sequence_references': len(order),
        'transition_source_indices': transition_indices,
        'unique_sequence_payloads': len(sequence_rows),
        'external_sequence_contract_resolved': True,
        'sequence_payload_closure_verified': True,
        'runtime_validation': 'not performed',
        'warnings': warnings,
        'retained_output_bytes': retained_bytes,
        'retained_output_budget_bytes': retained_budget,
        'provenance_scope': 'Caller-selected coherent export batch; input hashes and embedded asset names are checked, not cryptographic exporter attestation.',
    }
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3',
        'role': 'native-animation-rig',
        'rig': name,
        'source_profile': source_profile,
        'external_rig_contract': contract,
        'sequences': sequence_rows,
        'inputs': inputs,
        'input_details': list(input_rows.values()),
        'report': report,
        'packaging_ready': True,
        'external_sequence_contract_resolved': True,
        'packaging_contract': {'rig': {'$sequences': order}},
        'packaging_entries': entries,
        'outputs': {
            key: {'size': len(value), 'sha256': hashlib.sha256(value).hexdigest()} for key, value in outputs.items()
        },
    }
    outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode('utf8')
    return outputs, receipt
