"""Preserve authored global animations that have no source sequence wrapper."""

from .animations import (
    OUTPUT_BUDGET_MAX,
    inspect_source_animation_references,
    convert_unreferenced_model_animations,
    preflight_model_animation_resources,
)
from .binary import FormatError
from .bundle import sequence_paths
from .concurrency import resolve_execution


def complete_source_bank(
    data,
    bones,
    labels,
    sequences,
    prefix,
    *,
    external_ani=None,
    output_budget_bytes=OUTPUT_BUDGET_MAX,
    hierarchy_mode='reject',
    hierarchy_position_tolerance=0.01,
    hierarchy_angular_tolerance=0.001,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None
):
    if type(output_budget_bytes) is not int or not 0 < output_budget_bytes <= OUTPUT_BUDGET_MAX:
        raise FormatError('Invalid complete animation bank output budget')
    retained = sum(len(raw) for raw in sequences.values())
    if retained > output_budget_bytes:
        raise FormatError('Authored animation outputs exceed the complete bank output budget')
    audit = inspect_source_animation_references(data)
    admission = None
    if audit['unreferenced_animation_indices']:
        estimate = preflight_model_animation_resources(data, sequence_indices=[], include_unreferenced=True)
        admission = resolve_execution(
            1,
            'serial',
            1,
            len(data) + len(external_ani or b''),
            expanded_work_bytes=estimate['estimated_peak_decode_bytes'],
        )
    codec_report = {}
    remaining = output_budget_bytes - retained
    if audit['unreferenced_animation_indices'] and not remaining:
        raise FormatError('No output budget remains for unreferenced global animations')
    rows = convert_unreferenced_model_animations(
        data,
        bones,
        external_ani=external_ani,
        output_budget_bytes=max(1, remaining),
        hierarchy_mode=hierarchy_mode,
        hierarchy_position_tolerance=hierarchy_position_tolerance,
        hierarchy_angular_tolerance=hierarchy_angular_tolerance,
        conversion_report=codec_report,
        event_policy=event_policy,
        datapoint_basis=datapoint_basis,
        compression_error=compression_error,
    )
    labels = list(labels)
    sequences = dict(sequences)
    provenance = {}
    for row in rows:
        label = row['output_label']
        if label in labels or label + '.rseq' in sequences:
            raise FormatError('Generated unreferenced animation label collides with an existing sequence')
        labels.append(label)
        sequences[label + '.rseq'] = row['rseq']
        retained += len(row['rseq'])
        if retained > output_budget_bytes:
            raise FormatError('Complete animation bank output budget exceeded')
        provenance[label] = {
            'kind': 'unreferenced-global-animation',
            'source_animation_index': row['source_animation_index'],
            'original_animation_name': row['original_animation_name'],
        }
    expected = set(audit['unreferenced_animation_indices'])
    if {row['source_animation_index'] for row in rows} != expected or len(rows) != len(expected):
        raise FormatError('Not every unreferenced global animation was preserved')
    report = {
        'datapoint_basis': datapoint_basis,
        'compression_error': compression_error,
        'event_policy': event_policy,
        'source_global_animations': audit['animation_count'],
        'referenced_global_animation_indices': audit['referenced_animation_indices'],
        'preserved_unreferenced_animation_indices': sorted(expected),
        'preserved_unreferenced_animations': len(rows),
        'unreferenced_codec_report': codec_report,
        'complete_bank_output_bytes': retained,
        'complete_bank_output_budget_bytes': output_budget_bytes,
        'unreferenced_resource_admission': admission,
    }
    return labels, sequences, sequence_paths(labels, prefix), provenance, report
