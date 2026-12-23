"""Original bounded scheduling for explicitly identified modern model pairs."""

from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from pathlib import Path
import hashlib
import json

from .binary import FormatError
from .bundle import asset_path
from .concurrency import available_memory, discard_pool, process_pool, resolve_execution
from .identity import asset_guid
from .input_files import decode_control, read_input
from .modern_model import preflight_model12_1_resources
from .modern_model_bundle import convert_modern_model_bundle

PATH_OPTIONS = {
    'vg',
    'external',
    'native_physics',
    'material_map_file',
    'external_model_contract_file',
    'surface_mapping_file',
}
VALUE_OPTIONS = {
    'asset_name',
    'weight_profile',
    'metadata_profile',
    'event_policy',
    'compression_error',
    'datapoint_basis',
}


def _convert_job(options):
    # A fixed callable and explicit option allowlist: no arbitrary entry points,
    # command execution, executable paths or nested worker settings from JSON.
    outputs, receipt = convert_modern_model_bundle(**options)
    outputs.pop('conversion.json', None)
    return outputs, receipt


def convert_modern_model_batch(plan_file, *, workers=None, backend=None):
    """Return one deterministic bundle; publication happens only after all jobs."""
    plan_path = Path(plan_file).resolve()
    plan_raw = read_input(plan_path, 16 * 1024**2)
    plan = decode_control(plan_raw)
    if set(plan) != {'schema', 'jobs'} or plan['schema'] != 'original-modern-model-batch-v1':
        raise FormatError('Expected an explicit original-modern-model-batch-v1 plan')
    rows = plan['jobs']
    if not isinstance(rows, list) or not rows:
        raise FormatError('Modern model batch requires at least one job')
    memory = available_memory()
    retained_budget = min(2 * 1024**3, memory // 4) if memory is not None else 128 * 1024**2
    inputs = {str(plan_path): hashlib.sha256(plan_raw).hexdigest()}
    options = []
    names = set()
    identities = set()
    largest = 0
    expanded = 0
    forecast_total = 0
    for row in rows:
        if not isinstance(row, dict) or 'source' not in row or set(row) - ({'source'} | PATH_OPTIONS | VALUE_OPTIONS):
            raise FormatError('Modern batch job contains unknown controls or no source')
        job = {}
        for key, value in row.items():
            if key in PATH_OPTIONS or key == 'source':
                if not isinstance(value, str) or not value or '\0' in value:
                    raise FormatError('Modern batch input path must be a nonempty string')
                path = Path(value)
                job[key] = str((plan_path.parent / path).resolve())
            else:
                job[key] = value
        source = Path(job['source'])
        vg = Path(job.get('vg', source.with_suffix('.vg')))
        job['vg'] = str(vg)
        name = job.get('asset_name', f'mdl/{source.stem}.rmdl')
        if not isinstance(name, str):
            raise FormatError('Modern batch asset_name must be a string')
        name = asset_path(name)
        if not name.startswith('mdl/') or not name.endswith('.rmdl'):
            raise FormatError('Modern batch model identity must use mdl/ and .rmdl')
        guid = asset_guid(name)
        if name.casefold() in names or guid in identities:
            raise FormatError('Modern batch contains duplicate or colliding target model identities')
        names.add(name.casefold())
        identities.add(guid)
        job['asset_name'] = name
        locations = []
        input_size = 0
        for key in ('source', *sorted(PATH_OPTIONS)):
            if key not in job:
                continue
            location = Path(job[key])
            if not location.is_file():
                raise FormatError('Modern batch input is missing')
            # Read exactly the measured size (detects growth during the batch); memory is admitted below.
            limit = location.stat().st_size
            input_size += location.stat().st_size
            locations.append((key, location, limit))
        # Admit memory before reading any potentially large model or geometry.
        resolve_execution(1, 'serial', 1, input_size)
        size = 0
        source_raw = None
        vg_size = 0
        for key, location, limit in locations:
            raw = read_input(location, limit)
            digest = hashlib.sha256(raw).hexdigest()
            previous = inputs.get(str(location))
            if previous is not None and previous != digest:
                raise FormatError('Shared modern batch input changed during preflight')
            inputs[str(location)] = digest
            size += len(raw)
            if key == 'external_model_contract_file':
                from .model_contracts import verify_external_model_contract

                proof = decode_control(raw)
                verify_external_model_contract(proof)
                for entry in proof['inputs']:
                    dependency = str(Path(entry['path']).resolve())
                    expected = entry['sha256']
                    if dependency in inputs and inputs[dependency] != expected:
                        raise FormatError('Modern batch dependency contract conflicts with another input hash')
                    inputs[dependency] = expected
            if key == 'source':
                source_raw = raw
            elif key == 'vg':
                vg_size = len(raw)
            if key != 'source':
                del raw
        forecast = preflight_model12_1_resources(source_raw, vg_bytes=vg_size)
        del source_raw
        work = max(forecast['estimated_peak_decode_bytes'], 64 * size)
        if job.get('event_policy', 'preserve') != 'preserve':
            work += 192 * 1024**2
        largest = max(largest, size)
        expanded = max(expanded, work)
        forecast_total += work
        if forecast_total > retained_budget:
            raise FormatError('Modern batch aggregate forecast exceeds its retained-memory allowance; split the plan')
        options.append(job)
    settings = resolve_execution(workers, backend, len(options), largest, expanded_work_bytes=expanded)
    results = {}
    retained = 0
    peak = 0

    def accept(index, result):
        nonlocal retained
        payloads, receipt = result
        charge = sum(len(raw) for raw in payloads.values()) + len(json.dumps(receipt).encode('utf-8'))
        if retained + charge > retained_budget:
            raise FormatError('Modern batch output exceeds its retained-memory allowance')
        for location, digest in receipt.get('inputs', {}).items():
            if location in inputs and inputs[location] != digest:
                raise FormatError('Modern batch worker observed changed source/control inputs')
            inputs[location] = digest
        retained += charge
        results[index] = (payloads, receipt)

    if settings['backend'] == 'serial':
        for index, job in enumerate(options):
            accept(index, _convert_job(job))
        peak = 1
    else:
        if settings['backend'] == 'thread':
            pool, shared = ThreadPoolExecutor(max_workers=settings['workers'], thread_name_prefix='modern-model'), False
        else:
            # Borrow the port run's spawn pool; in-flight work stays bounded by settings['workers'].
            pool, shared = process_pool(settings['workers'])
        pending = {}
        next_job = 0
        try:
            while next_job < len(options) or pending:
                while next_job < len(options) and len(pending) < settings['workers']:
                    pending[pool.submit(_convert_job, options[next_job])] = next_job
                    next_job += 1
                peak = max(peak, len(pending))
                done, _ = wait(pending, return_when=FIRST_COMPLETED)
                for future in done:
                    accept(pending.pop(future), future.result())
        except BaseException:
            for future in pending:
                future.cancel()
            discard_pool(pool)
            raise
        if not shared:
            pool.shutdown(wait=True)
    # Every read, including dependencies discovered inside ownership contracts,
    # must still match before any caller may publish the merged output.
    for location, digest in inputs.items():
        if hashlib.sha256(read_input(location)).hexdigest() != digest:
            raise FormatError('Modern batch source/control changed; no output was published')
    outputs = {}
    jobs = {}
    for index in range(len(options)):
        payloads, receipt = results[index]
        if set(outputs) & set(payloads):
            raise FormatError('Modern batch output paths overlap')
        outputs.update(payloads)
        jobs[f'job-{index:04d}'] = receipt
    settings.update(
        {
            'jobs': len(options),
            'maximum_in_flight': peak,
            'retained_output_bytes': retained,
            'retained_output_budget_bytes': retained_budget,
            'aggregate_forecast_bytes': forecast_total,
        }
    )
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3',
        'inputs': inputs,
        'jobs': jobs,
        'packaging_ready': False,
        'report': {'role': 'modern-model-batch', 'execution': settings, 'runtime_validation': 'not performed'},
        'outputs': {
            name: {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()} for name, raw in outputs.items()
        },
    }
    outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode('utf-8')
    return outputs, receipt
