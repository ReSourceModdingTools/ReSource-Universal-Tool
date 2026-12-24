"""Original standalone animation-library conversion orchestration."""

import hashlib
import json
from pathlib import Path
from .animations import (
    model_sequence_names,
    convert_model_sequences,
    parse_rseq,
    embedded_sequence_names,
    convert_embedded_model_sequences,
)
from .bundle import asset_path, sequence_paths
from .binary import FormatError
from .identity import asset_guid
from .input_files import read_input
from .rigs import parse_skeleton, seed_model54, attach_sequences, engine_sequence_order


def convert_rig_bundle(
    source,
    *,
    asset_name=None,
    adapt_slide=False,
    embedded_profile=None,
    workers=1,
    backend=None,
    hierarchy_mode='reject',
    hierarchy_position_tolerance=0.01,
    hierarchy_angular_tolerance=0.001,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
):
    source = Path(source)
    data = read_input(source)
    skeleton = parse_skeleton(data)
    name = asset_path(asset_name or f'mdl/{source.stem}.rrig')
    if not name.endswith('.rrig'):
        raise FormatError('Rig asset name must end in .rrig')
    labels = (
        embedded_sequence_names(data, source_profile=embedded_profile)
        if embedded_profile
        else model_sequence_names(data)
    )
    original_count = len(labels)
    if len(set(labels)) != len(labels):
        raise FormatError('Duplicate sequence labels prevent identity preservation')
    paths = sequence_paths(labels, 'animseq/' + name[:-5])
    inputs = {str(source.resolve()): hashlib.sha256(data).hexdigest()}
    ani = source.with_suffix('.ani')
    external = read_input(ani) if ani.is_file() else None
    if external is not None:
        inputs[str(ani.resolve())] = hashlib.sha256(external).hexdigest()
    if embedded_profile:
        codec_report = {}
        sequences = convert_embedded_model_sequences(
            data,
            source_profile=embedded_profile,
            external=external,
            event_policy=event_policy,
            datapoint_basis=datapoint_basis,
            compression_error=compression_error,
            conversion_report=codec_report,
        )
        execution = {
            'backend': 'serial',
            'workers': 1,
            'datapoint_basis': datapoint_basis,
            'compression_error': compression_error,
            'event_policy': event_policy,
            'conversion_report': codec_report,
        }
    else:
        from .sequence_execution import execute_sequences

        sequences, execution = execute_sequences(
            data,
            len(skeleton.bones),
            external_ani=external,
            layer_guids=[asset_guid(path) for path in paths],
            workers=workers,
            backend=backend,
            hierarchy_mode=hierarchy_mode,
            hierarchy_position_tolerance=hierarchy_position_tolerance,
            hierarchy_angular_tolerance=hierarchy_angular_tolerance,
            event_policy=event_policy,
            datapoint_basis=datapoint_basis,
            compression_error=compression_error,
        )
    if set(sequences) != {label + '.rseq' for label in labels}:
        raise FormatError('Sequence identity mismatch in animation library')
    if adapt_slide:
        if embedded_profile:
            raise FormatError('Slide adaptation currently requires source studio nodes, not an embedded target bank')
        from .adaptations import append_viewmodel_slide

        sequences, labels = append_viewmodel_slide(data, sequences, labels, len(skeleton.bones))
        paths = sequence_paths(labels, 'animseq/' + name[:-5])
    slide_count = len(labels) - original_count
    extra_provenance = {}
    bank_report = {}
    if not embedded_profile:
        from .animation_bank import complete_source_bank

        labels, sequences, paths, extra_provenance, bank_report = complete_source_bank(
            data,
            len(skeleton.bones),
            labels,
            sequences,
            'animseq/' + name[:-5],
            external_ani=external,
            hierarchy_mode=hierarchy_mode,
            hierarchy_position_tolerance=hierarchy_position_tolerance,
            hierarchy_angular_tolerance=hierarchy_angular_tolerance,
            event_policy=event_policy,
            datapoint_basis=datapoint_basis,
            compression_error=compression_error,
        )
    order = engine_sequence_order(paths)
    rig = attach_sequences(
        seed_model54(data, skeleton.version, rig=True, name=name),
        data,
        skeleton.version,
        list(range(original_count)),
        order,
    )
    parse_skeleton(rig, 54)
    outputs = {name: bytes(rig)}
    for label, path in zip(labels, paths):
        raw = sequences[label + '.rseq']
        parse_rseq(raw, len(skeleton.bones))
        outputs[path] = raw
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3',
        'inputs': inputs,
        'report': {
            'role': 'animation-library',
            'datapoint_basis': datapoint_basis,
            'compression_error': compression_error,
            'event_policy': event_policy,
            'bones': len(skeleton.bones),
            'sequence_execution': execution,
            'sequences_preserved': original_count,
            'generated_slide_sequences': slide_count,
            'animation_preservation': bank_report,
            'runtime_validation': 'not performed',
        },
        'rig': name,
        'packaging_contract': {'rig': {'$sequences': [paths[i] for i in order]}},
        'sequences': [
            {
                'source_index': i if i < original_count else None,
                'sequence_identity': i,
                'kind': 'authored-sequence' if i < original_count else 'generated-slide',
                **extra_provenance.get(labels[i], {}),
                'label': labels[i],
                'path': paths[i],
                'guid': f'{asset_guid(paths[i]):016X}',
            }
            for i in order
        ],
        'outputs': {p: {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()} for p, raw in outputs.items()},
    }
    outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
    return outputs, receipt
