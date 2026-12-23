"""Original bounded assembly of a modern rig and its owned sequence closure."""

from collections import deque
import heapq
from concurrent.futures import ThreadPoolExecutor, wait, FIRST_COMPLETED
import hashlib
import json
from pathlib import Path

from .animations import parse_rseq, write_rseq, required_animation_data_guids, apply_event_policy, event_policy_name
from .binary import Reader, FormatError
from .bundle import asset_path
from .concurrency import available_memory, discard_pool, process_pool, resolve_execution
from .identity import asset_guid
from .input_files import read_input, decode_control
from .modern_rig_bundle import convert_modern_rig_bundle
from .modern_rigs import write_modern_rig
from .rest_pose import read_rest_pose
from .rigs import parse_skeleton
from .rig_contracts import verify_external_rig_contract


def _offset(word):
    return (word // 2) * (32 if word & 1 else 2)


def preflight_modern_sequence(data, bones, season):
    """Read only ownership and descriptor fields before channel expansion."""
    r = Reader(data)
    compact = season >= 15
    latest = season >= 27
    r.range(0, 116 if latest else 112 if compact else 208)
    count = r.u16(40) if compact else r.i32(56)
    table = _offset(r.u16(42)) if compact else r.i32(60)
    if not 0 <= count <= 65536:
        raise FormatError('Modern sequence blend count exceeds its resource limit')
    r.range(table, count * (2 if compact else 4))
    seen = set()
    frames_total = auxiliary = rules_total = 0
    for i in range(count):
        at = _offset(r.u16(table + i * 2)) if compact else r.i32(table + i * 4)
        if at in seen:
            continue
        seen.add(at)
        r.range(at, 48 if latest else 40 if compact else 72 if season in (7, 8) else 64)
        frames = r.i32(at + 8 if compact else at + 16)
        rules = r.u16(at + (16 if latest else 20)) if compact else r.i32(at + 36)
        movement = r.u16(at + 14) if compact else r.i32(at + 28)
        if not 1 <= frames <= 1000000 or not 0 <= rules <= 65536:
            raise FormatError('Modern sequence frame/IK count exceeds its resource limit')
        frames_total += frames
        rules_total += rules
        auxiliary += frames * (rules * 6 + (4 if movement else 0))
    if rules_total > 65536 or auxiliary > 16000000:
        raise FormatError('Modern sequence auxiliary expansion exceeds its resource limit')
    layers = r.u16(78) if compact else r.i32(148)
    layer_table = _offset(r.u16(80)) if compact else r.i32(152)
    if not 0 <= layers <= 65536:
        raise FormatError('Modern sequence layer count exceeds its resource limit')
    r.range(layer_table, layers * 32)
    guids = []
    for i in range(layers):
        guid = r.u64(layer_table + i * 32)
        if not guid:
            raise FormatError('Modern sequence numeric-only layer lacks authoritative GUID ownership')
        guids.append('0x%016X' % guid)
    return {
        'layer_guids': guids,
        'frames': frames_total,
        'animations': len(seen),
        'layers': layers,
        'estimated_expanded_work_bytes': frames_total * bones * 192 + auxiliary * 32 + rules_total * 2048,
    }


def _convert_sequence_worker(payload):
    """Fixed spawn-safe producer; no caller-selected code or module imports."""
    report = {}
    options = dict(payload['codec_options'])
    event_policy = options.pop('event_policy', 'preserve')
    seq = parse_rseq(
        payload['data'],
        payload['bones'],
        input_season=payload['input_season'],
        external=payload['external'],
        animation_data=payload['animation_data'],
        rest_pose=payload['rest_pose'],
        conversion_report=report,
        **options
    )
    apply_event_policy(seq, event_policy=event_policy, conversion_report=report)
    converted = write_rseq(seq, output_season=payload['output_season'], maximum_bytes=payload['output_budget'])
    checked = parse_rseq(converted, payload['bones'], input_season=payload['output_season'])
    if [layer.guid for layer in checked.layers] != [layer.guid for layer in seq.layers]:
        raise FormatError('Modern sequence conversion changed authoritative layer GUIDs')
    return converted, {
        'codec_report': report,
        'animations': len(seq.animations),
        'blends': len(seq.blends),
        'layer_guids': ['0x%016X' % layer.guid for layer in checked.layers],
    }


def convert_modern_rig_project(
    source,
    *,
    input_season,
    output_season=3,
    asset_name=None,
    external_contract=None,
    external_contract_file=None,
    sequence_files=None,
    sequence_order=None,
    sequence_order_file=None,
    workers=1,
    backend=None,
    datapoint_mode='reject',
    section_mode='preserve',
    datapoint_profile='converter',
    datapoint_tail='reject',
    datapoint_movement='dense',
    animation_data=None,
    position_tolerance=0.01,
    angular_tolerance=0.001,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None
):
    from .animations import validate_codec_controls

    validate_codec_controls(datapoint_basis, compression_error)
    if (
        type(input_season) is not int
        or not 7 <= input_season <= 28
        or type(output_season) is not int
        or output_season not in (3, 21)
    ):
        raise FormatError('Modern rig project requires explicit input season7..28 and output3 or21')
    if (external_contract is None) == (external_contract_file is None):
        raise FormatError('Supply exactly one authoritative external rig contract or contract file')
    codec = {
        'datapoint_basis': datapoint_basis,
        'compression_error': compression_error,
        'event_policy': event_policy,
        'datapoint_mode': datapoint_mode,
        'section_mode': section_mode,
        'datapoint_profile': datapoint_profile,
        'datapoint_tail': datapoint_tail,
        'datapoint_movement': datapoint_movement,
    }
    event_policy_name(event_policy)
    for key, values in {
        'datapoint_mode': ('reject', 'sampled'),
        'section_mode': ('preserve', 'sampled'),
        'datapoint_profile': ('converter', 'template'),
        'datapoint_tail': ('reject', 'logical', 'padded'),
        'datapoint_movement': ('dense', 'sparse-hold'),
    }.items():
        if codec[key] not in values:
            raise FormatError('Invalid modern sequence codec option: ' + key)
    inputs = {}
    buffers = {}
    source_bytes = 0
    memory = available_memory()
    source_budget = min(2 * 1024**3, int(memory * 0.25)) if memory is not None else 128 * 1024**2
    retained_budget = source_budget

    def load(path):
        nonlocal source_bytes
        path = Path(path).resolve()
        key = str(path)
        if key in buffers:
            return buffers[key]
        if not path.is_file():
            raise FormatError('Modern project input is not a regular file: ' + key)
        size = path.stat().st_size
        admission = resolve_execution(1, 'serial', 1, size)
        if memory is None and admission['estimated_worker_bytes'] > 512 * 1024**2:
            raise FormatError('Modern input exceeds unknown-memory fallback allowance')
        if size > 512 * 1024**2 or source_bytes + size > source_budget or len(inputs) >= 8192:
            raise FormatError('Modern project source retention exceeds its file/byte/memory budget')
        raw = read_input(path, size)
        source_bytes += len(raw)
        buffers[key] = raw
        inputs[key] = {'path': key, 'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()}
        return raw

    if external_contract_file is not None:
        external_contract = decode_control(load(external_contract_file))
    verify_external_rig_contract(external_contract)
    contract = json.loads(json.dumps(external_contract))
    for row in contract['inputs']:
        if hashlib.sha256(load(row['path'])).hexdigest() != row['sha256']:
            raise FormatError('Modern rig contract input changed before project preflight')
    source_data = load(source)
    if sequence_order_file is not None:
        load(sequence_order_file)
    rig_outputs, rig_receipt = convert_modern_rig_bundle(
        source,
        input_season=input_season,
        output_season=3,
        asset_name=asset_name,
        external_contract=contract,
        sequence_order=sequence_order,
        sequence_order_file=sequence_order_file,
        position_tolerance=position_tolerance,
        angular_tolerance=angular_tolerance,
    )
    for file, sha in rig_receipt['inputs'].items():
        if hashlib.sha256(load(file)).hexdigest() != sha:
            raise FormatError('Modern rig normalization input changed during project preflight')
    rig_name = rig_receipt['rig']
    native = rig_outputs[rig_name]
    bones = len(parse_skeleton(native, 54).bones)
    rest = read_rest_pose(native, bones)
    catalog = {row['guid']: row for row in contract['sequence_assets']}
    catalog_names = {row['path'].casefold(): row for row in catalog.values()}
    root = None
    selections = {}
    if isinstance(sequence_files, (str, Path)):
        root = Path(sequence_files).resolve()
        if not root.is_dir():
            raise FormatError('Modern sequence root is not a directory')
    elif isinstance(sequence_files, dict) and len(sequence_files) <= 65536:
        for key, value in sequence_files.items():
            key = asset_path(key).casefold()
            if key not in catalog_names or key in selections:
                raise FormatError('Unknown or duplicate modern sequence mapping')
            if isinstance(value, (str, Path)):
                value = {'path': value}
            if (
                not isinstance(value, dict)
                or 'path' not in value
                or set(value) - {'path', 'external'}
                or any(not isinstance(v, (str, Path)) for v in value.values())
            ):
                raise FormatError('Modern sequence mapping requires path and optional external')
            selections[key] = value
    else:
        raise FormatError('Modern rig project requires explicit sequence files or a selected root')
    ordered = contract['sequences']
    scheduled = set(row['guid'] for row in ordered)
    queue = deque(dict.fromkeys(row['guid'] for row in ordered))
    jobs = {}
    job_order = []
    required_asqd = set()
    metadata_estimate = 0
    while queue:
        guid = queue.popleft()
        if guid in jobs:
            continue
        if len(jobs) >= 65536:
            raise FormatError('Modern sequence closure exceeds its count limit')
        record = catalog.get(guid)
        if record is None:
            raise FormatError('Modern sequence GUID lacks native export identity: ' + guid)
        route = asset_path(record['path'])
        selection = selections.get(route.casefold())
        if selection is None and root is not None:
            file = root.joinpath(*route.split('/')).resolve()
            if not file.is_relative_to(root):
                raise FormatError('Modern sequence path escapes selected root')
            selection = {'path': file}
        if selection is None:
            raise FormatError('Missing modern sequence payload: ' + route)
        data = load(selection['path'])
        external = load(selection['external']) if 'external' in selection else None
        estimate = preflight_modern_sequence(data, bones, input_season)
        metadata_estimate += estimate['layers'] * 128 + estimate['animations'] * 1024
        if metadata_estimate + source_bytes > source_budget:
            raise FormatError('Modern source ownership metadata exceeds its retained-memory budget')
        dependencies = list(dict.fromkeys(estimate['layer_guids']))
        for child in dependencies:
            if child not in catalog:
                raise FormatError('Modern layer dependency is outside authoritative export closure: ' + child)
            if child not in scheduled:
                queue.append(child)
                scheduled.add(child)
        required = required_animation_data_guids(data, input_season=input_season)
        required_asqd.update(required)
        jobs[guid] = {
            'path': route,
            'data': data,
            'external': external,
            'dependencies': dependencies,
            'forecast': estimate,
            'asqd': required,
            'source_asset_version': record['asset_version'],
        }
        job_order.append(guid)
    provided = {}
    if animation_data is not None and (not isinstance(animation_data, dict) or len(animation_data) > 65536):
        raise FormatError('ASQD mapping must be a bounded explicit GUID-to-file map')
    for key, file in (animation_data or {}).items():
        try:
            guid = int(key, 16) if isinstance(key, str) else key
        except ValueError as error:
            raise FormatError('Invalid ASQD GUID') from error
        if type(guid) is not int or not 0 < guid < 1 << 64 or guid in provided:
            raise FormatError('Invalid or duplicate ASQD GUID')
        provided[guid] = file
    if set(provided) != required_asqd:
        raise FormatError('ASQD mapping must cover exactly the source closure GUIDs')
    assets = {guid: load(file) for guid, file in provided.items()}
    # Prove a schedulable dependency graph before starting any CPU producer.
    dependents = {guid: [] for guid in jobs}
    remaining = {guid: len(job['dependencies']) for guid, job in jobs.items()}
    for guid, job in jobs.items():
        for child in job['dependencies']:
            dependents[child].append(guid)
    check = deque(guid for guid in job_order if not remaining[guid])
    degree = dict(remaining)
    visited = 0
    ready_width = len(check)
    while check:
        child = check.popleft()
        visited += 1
        for parent in dependents[child]:
            degree[parent] -= 1
            if not degree[parent]:
                check.append(parent)
        ready_width = max(ready_width, len(check))
    if visited != len(jobs):
        raise FormatError('Cyclic modern autolayer ownership has no admitted scheduling contract')

    def verify_inputs():
        for row in inputs.values():
            try:
                raw = read_input(row['path'], row['size'])
            except (OSError, ValueError) as error:
                raise FormatError('Modern project input changed; no output was published') from error
            if len(raw) != row['size'] or hashlib.sha256(raw).hexdigest() != row['sha256']:
                raise FormatError('Modern project input changed; no output was published')
        verify_external_rig_contract(contract)

    verify_inputs()
    largest = max(
        (len(j['data']) + len(j['external'] or b'') + sum(len(assets[g]) for g in j['asqd']) for j in jobs.values()),
        default=0,
    )
    expanded = max((j['forecast']['estimated_expanded_work_bytes'] for j in jobs.values()), default=0)
    settings = resolve_execution(
        workers,
        backend,
        max(1, len(jobs)),
        largest,
        expanded_work_bytes=expanded
        + source_bytes
        + metadata_estimate
        + (192 * 1024**2 if event_policy != 'preserve' else 0),
    )
    settings['dependency_frontier_cap'] = max(1, ready_width)
    settings['workers'] = min(settings['workers'], max(1, ready_width))
    if settings['workers'] == 1:
        settings['backend'] = 'serial'
    if workers is None and backend != 'serial':
        work = sum(j['forecast']['frames'] * bones for j in jobs.values())
        cap = max(1, (work + 499999) // 500000)
        settings['workers'] = min(settings['workers'], cap)
        settings['auto_worker_workload_cap'] = cap
        if settings['workers'] == 1:
            settings['backend'] = 'serial'
    if memory is None and settings['estimated_worker_bytes'] > 512 * 1024**2:
        raise FormatError('Modern sequence job exceeds unknown-memory fallback allowance')
    target_rig = (
        write_modern_rig(
            native, output_season=21, position_tolerance=position_tolerance, angular_tolerance=angular_tolerance
        )[0]
        if output_season == 21
        else native
    )
    results = {}
    # Ready jobs keyed by plan order: identical submission order to a plan scan,
    # without rescanning every job per completion.
    position = {guid: index for index, guid in enumerate(job_order)}
    ready = [(position[guid], guid) for guid in job_order if remaining[guid] == 0]
    heapq.heapify(ready)
    retained = len(target_rig)
    peak = 0
    completed = 0
    event_bytes = 0
    event_rows = 0
    if retained > retained_budget:
        raise FormatError('Modern rig output exceeds retained-memory allowance')

    def payload(guid):
        job = jobs[guid]
        return {
            'data': job['data'],
            'external': job['external'],
            'bones': bones,
            'input_season': input_season,
            'output_season': output_season,
            'animation_data': {g: assets[g] for g in job['asqd']},
            'rest_pose': rest,
            'codec_options': codec,
            'output_budget': min(512 * 1024**2, retained_budget),
        }

    def accept(guid, result):
        nonlocal retained, completed, event_bytes, event_rows
        data, report = result
        if report['layer_guids'] != jobs[guid]['forecast']['layer_guids']:
            raise FormatError('Converted sequence changed preflight layer ownership')
        details = report.get('codec_report', {})
        event_bytes += details.get('event_policy_receipt_bytes', 0)
        event_rows += len(details.get('removed_events', []))
        if event_bytes > 64 * 1024**2 or event_rows > 65536:
            raise FormatError('Modern project event receipt resource budget exceeded')
        charge = (
            len(json.dumps(report).encode('utf8'))
            + len(data)
            + jobs[guid]['forecast']['layers'] * 128
            + jobs[guid]['forecast']['animations'] * 1024
        )
        if retained + charge > retained_budget:
            raise FormatError('Modern converted output exceeds retained-memory allowance')
        retained += charge
        completed += 1
        results[guid] = (data, report)
        for parent in dependents[guid]:
            remaining[parent] -= 1
            if not remaining[parent]:
                heapq.heappush(ready, (position[parent], parent))

    pending = set(jobs)
    if settings['backend'] == 'serial':
        while pending:
            if not ready:
                raise FormatError('Modern dependency scheduler made no progress')
            guid = heapq.heappop(ready)[1]
            pending.remove(guid)
            accept(guid, _convert_sequence_worker(payload(guid)))
            peak = max(peak, 1)
    else:
        if settings['backend'] == 'thread':
            pool, shared = ThreadPoolExecutor(max_workers=settings['workers'], thread_name_prefix='modern-rseq'), False
        else:
            # Borrow the port run's spawn pool; in-flight work stays bounded by settings['workers'].
            pool, shared = process_pool(settings['workers'])
        inflight = {}
        try:
            while pending or inflight:
                while ready and len(inflight) < settings['workers']:
                    guid = heapq.heappop(ready)[1]
                    inflight[pool.submit(_convert_sequence_worker, payload(guid))] = guid
                    pending.remove(guid)
                peak = max(peak, len(inflight))
                if not inflight:
                    raise FormatError('Modern dependency scheduler made no progress')
                done, _ = wait(inflight, return_when=FIRST_COMPLETED)
                for future in done:
                    accept(inflight.pop(future), future.result())
        except BaseException:
            for future in inflight:
                future.cancel()
            discard_pool(pool)
            raise
        if not shared:
            pool.shutdown(wait=True)
    verify_inputs()
    outputs = {rig_name: target_rig}
    rows = []
    entries = []
    for guid in job_order:
        data, report = results[guid]
        job = jobs[guid]
        outputs[job['path']] = data
        rows.append(
            {
                'path': job['path'],
                'guid': guid,
                'source_asset_version': job['source_asset_version'],
                'layer_guids': report['layer_guids'],
                'conversion_report': report,
                'resource_forecast': job['forecast'],
            }
        )
        entries.append({'_type': 'aseq', '_path': job['path']})
    links = rig_receipt['packaging_contract']['rig']['$sequences']
    entries.append({'_type': 'arig', '_path': rig_name, '$sequences': links})
    settings.update(
        {
            'sequence_jobs': len(jobs),
            'completed_jobs': completed,
            'maximum_in_flight': peak,
            'retained_output_bytes': retained,
            'retained_output_budget_bytes': retained_budget,
            'source_retained_bytes': source_bytes,
            'assembly_order': 'authoritative owner order, then discovered layer dependencies',
        }
    )
    report = {
        'role': 'modern-rig-project',
        'bones': bones,
        'input_season': input_season,
        'output_season': output_season,
        'rig_report': rig_receipt['report'],
        'sequence_execution': settings,
        'codec_options': codec,
        'sequence_order': rig_receipt['report']['sequence_order'],
        'ordered_sequence_references': len(links),
        'unique_sequence_payloads': len(rows),
        'external_sequence_contract_resolved': True,
        'sequence_payload_closure_verified': True,
        'runtime_validation': 'not performed',
        'warnings': [
            'Source and output codec profiles are explicit; no actual modern game fixture or runtime validation is claimed.'
        ],
    }
    if output_season == 21:
        report['warnings'].append(
            'Season21 codec closure is complete; target package-writer/runtime support remains experimental and is not packaging-ready.'
        )
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3' if output_season == 3 else 'Apex season21',
        'role': 'modern-rig-project',
        'rig': rig_name,
        'input_season': input_season,
        'output_season': output_season,
        'external_rig_contract': contract,
        'inputs': {key: row['sha256'] for key, row in inputs.items()},
        'input_details': list(inputs.values()),
        'sequences': rows,
        'packaging_contract': {'rig': {'$sequences': links}},
        'packaging_entries': entries,
        'packaging_ready': output_season == 3,
        'external_sequence_contract_resolved': True,
        'sequence_payload_closure_verified': True,
        'report': report,
        'outputs': {
            name: {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()} for name, raw in outputs.items()
        },
    }
    outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode('utf8')
    return outputs, receipt
