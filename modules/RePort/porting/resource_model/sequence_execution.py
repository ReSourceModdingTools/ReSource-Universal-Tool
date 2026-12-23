"""Bounded original per-sequence execution for standalone model/library jobs."""

from concurrent.futures import ThreadPoolExecutor, as_completed
from .animations import (
    convert_model_sequences,
    model_sequence_names,
    preflight_model_animation_resources,
    event_policy_name,
)
from .concurrency import discard_pool, process_pool, resolve_execution
from .binary import FormatError, Reader
import math
from .format_profiles import studio, studio_shift_from


def _sequence_job(data, bone_count, external_ani, guids, indices, hierarchy_options):
    report = {}
    converted = convert_model_sequences(
        data,
        bone_count,
        external_ani=external_ani,
        layer_guids=guids,
        sequence_indices=indices,
        conversion_report=report,
        **hierarchy_options
    )
    return converted, report


def execute_sequences(
    data,
    bone_count,
    *,
    external_ani=None,
    layer_guids=None,
    workers=1,
    backend=None,
    hierarchy_mode='reject',
    hierarchy_position_tolerance=0.01,
    hierarchy_angular_tolerance=0.001,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None
):
    from .animations import validate_codec_controls

    validate_codec_controls(datapoint_basis, compression_error)
    event_policy_name(event_policy)
    Reader(data)  # Validate the bounded input type before an owning copy.
    data = bytes(data)
    resources = preflight_model_animation_resources(data)
    if resources['bone_count'] != bone_count:
        raise FormatError('Sequence and rig bone counts disagree in resource preflight')
    labels = model_sequence_names(data)
    if hierarchy_mode not in ('reject', 'valve2013-full-weight-sampled', 'valve2013-ramp-sampled'):
        raise FormatError('Unknown hierarchy conversion policy')
    for tolerance in (hierarchy_position_tolerance, hierarchy_angular_tolerance):
        if type(tolerance) not in (int, float) or not math.isfinite(tolerance) or tolerance <= 0:
            raise FormatError('Hierarchy tolerances must be finite positive numbers')
    hierarchy_options = {
        'datapoint_basis': datapoint_basis,
        'compression_error': compression_error,
        'event_policy': event_policy,
        'hierarchy_mode': hierarchy_mode,
        'hierarchy_position_tolerance': hierarchy_position_tolerance,
        'hierarchy_angular_tolerance': hierarchy_angular_tolerance,
    }
    if len(labels) != len(set(labels)):
        raise FormatError('Duplicate sequence labels prevent parallel identity validation')
    settings = resolve_execution(
        workers,
        backend,
        max(1, len(labels)),
        len(data) + len(external_ani or b''),
        expanded_work_bytes=resources['estimated_peak_decode_bytes']
        + (192 * 1024**2 if event_policy != 'preserve' else 0),
    )
    settings = {
        **settings,
        'animation_resource_estimate': resources,
        'datapoint_basis': datapoint_basis,
        'compression_error': compression_error,
        'event_policy': event_policy,
    }
    if workers is None and backend != 'serial':
        reader = Reader(data)
        version = reader.i32(4)
        count, table = reader.unpack('2i', studio('localanim_pair', version))
        stride = studio('animdesc_stride', version)
        work = 0
        for at in reader.array(table, count, stride, maximum=65536):
            frames = reader.i32(at + 16)
            if frames < 0 or frames > 1000000:
                raise FormatError('Invalid source animation duration in workload estimate')
            work += frames * bone_count
        cap = max(1, (work + 499999) // 500000)
        settings['workers'] = min(settings['workers'], cap)
        if settings['workers'] == 1:
            settings['backend'] = 'serial'
        settings['source_frame_bone_estimate'] = work
        settings['auto_worker_workload_cap'] = cap
    if not labels:
        converted, report = _sequence_job(data, bone_count, external_ani, layer_guids, None, hierarchy_options)
        return converted, {
            **settings,
            'workers': 1,
            'backend': 'serial',
            'sequence_jobs': 0,
            'conversion_report': report,
        }
    if settings['backend'] == 'serial':
        converted, report = _sequence_job(data, bone_count, external_ani, layer_guids, None, hierarchy_options)
        return converted, {**settings, 'sequence_jobs': len(labels), 'conversion_report': report}
    width = (len(labels) + settings['workers'] - 1) // settings['workers']
    chunks = [list(range(start, min(start + width, len(labels)))) for start in range(0, len(labels), width)]
    if settings['backend'] == 'thread':
        pool, shared = (
            ThreadPoolExecutor(max_workers=settings['workers'], thread_name_prefix='resource-sequence'),
            False,
        )
    else:
        pool, shared = process_pool(settings['workers'])
    futures = {}
    result = {}
    reports = {}
    retained = 0
    receipt_bytes = receipt_records = 0
    memory = settings.get('available_memory_bytes')
    budget = min(2 * 1024**3, int(memory * 0.25)) if memory else 128 * 1024**2
    try:
        for indices in chunks:
            futures[
                pool.submit(_sequence_job, data, bone_count, external_ani, layer_guids, indices, hierarchy_options)
            ] = indices
        for future in as_completed(futures):
            converted, report = future.result()
            expected = {labels[index] + '.rseq' for index in futures[future]}
            if set(converted) != expected or result.keys() & converted.keys():
                raise FormatError('Parallel sequence worker changed source identities')
            receipt_bytes += report.get('event_policy_receipt_bytes', 0)
            receipt_records += len(report.get('removed_events', []))
            if receipt_bytes > 64 * 1024**2 or receipt_records > 65536:
                raise FormatError('Parallel removed-event receipts exceed the aggregate resource budget')
            retained += sum(len(raw) for raw in converted.values())
            if retained > budget:
                raise FormatError('Parallel sequence output exceeds retained-memory budget')
            result.update(converted)
            reports[futures[future][0]] = {'source_indices': futures[future], 'report': report}
    except BaseException:
        for future in futures:
            future.cancel()
        discard_pool(pool)
        raise
    if not shared:
        pool.shutdown(wait=True)
    return {label + '.rseq': result[label + '.rseq'] for label in labels}, {
        **settings,
        'sequence_jobs': len(labels),
        'submitted_batches': len(chunks),
        'retained_output_bytes': retained,
        'conversion_report': {'batches': [reports[key] for key in sorted(reports)]},
    }
