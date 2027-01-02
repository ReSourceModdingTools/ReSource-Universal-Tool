"""Original conversion orchestration; input files are never modified."""

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import uuid

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

from .animations import convert_model_sequences, model_sequence_names, parse_rseq
from .binary import FormatError
from .identity import asset_guid
from .identity import material_guid
from .companions import GEOMETRY
from .model import SOURCE_VERSIONS, convert_model, parse_model, embedded_companions
from .rigs import seed_model54, attach_sequences, engine_sequence_order, parse_skeleton
from .input_files import read_input
from .format_profiles import limit


def asset_path(value):
    value = value.replace('\\', '/')
    if (
        not value
        or not value.isascii()
        or ':' in value
        or '\0' in value
        or any(p in ('', '.', '..') for p in value.split('/'))
    ):
        raise FormatError('Asset path must be a relative ASCII path without traversal')
    reserved = {'CON', 'PRN', 'AUX', 'NUL', *[f'COM{i}' for i in range(1, 10)], *[f'LPT{i}' for i in range(1, 10)]}
    for part in value.split('/'):
        if (
            part.endswith((' ', '.'))
            or part.split('.')[0].upper() in reserved
            or any(ord(c) < 32 or c in '<>"|?*' for c in part)
        ):
            raise FormatError('Asset path contains a Windows-reserved filename')
    return value


def sequence_paths(labels, prefix):
    prefix = asset_path(prefix)
    result = []
    used = set()

    def named(slug, end):
        return f"{prefix}/{slug[: limit('file_name') - len(end)]}{end}"

    for index, label in enumerate(labels):
        slug = re.sub(r'[^a-zA-Z0-9_-]+', '_', label).strip('_') or 'sequence'
        if slug.upper() in {
            'CON',
            'PRN',
            'AUX',
            'NUL',
            *[f'COM{i}' for i in range(1, 10)],
            *[f'LPT{i}' for i in range(1, 10)],
        }:
            slug = 'sequence_' + slug
        path = named(slug, '.rseq')
        attempt = 0
        while path.casefold() in used:
            attempt += 1
            path = named(slug, f'_{index}_{attempt}.rseq')
        used.add(path.casefold())
        result.append(path)
    return result


def resolve_material_map(materials, mapping):
    """Resolve exact named identities; never guess an owner from a basename."""
    if not isinstance(mapping, dict):
        raise FormatError('Material map must be an object of source paths to target paths')

    def canonical(value):
        return value.replace('\\', '/').casefold()

    lookup = {}
    for source, target in mapping.items():
        if not isinstance(source, str) or not isinstance(target, str):
            raise FormatError('Material map keys and targets must be strings')
        key = canonical(source)
        if key in lookup:
            raise FormatError('Duplicate normalized material mapping')
        lookup[key] = asset_path(target)
    missing = [m for m in materials if canonical(m) not in lookup]
    if missing:
        raise FormatError('Material map lacks exact source identities: ' + ', '.join(missing))
    names = [lookup[canonical(m)] for m in materials]
    return names, [material_guid(name) for name in names]


def convert_bundle(
    source,
    *,
    asset_name=None,
    omit_physics=False,
    material_map=None,
    adapt_slide=False,
    native_physics=None,
    physics=None,
    workers=1,
    backend=None,
    preserve_compatible_physics=False,
    hierarchy_mode='reject',
    hierarchy_position_tolerance=0.01,
    hierarchy_angular_tolerance=0.001,
    collision_mapping=None,
    surface_manifest=None,
    collision_tolerance=0.001,
    surface_cache=None,
    source_surface_manifest=None,
    source_surface_cache=None,
    event_policy='preserve',
    datapoint_basis='preserve',
    compression_error=None,
    normal_tangent_profile='packed',
):
    source = Path(source)
    data = read_input(source)
    metadata = parse_model(data)
    catalog = None
    if surface_manifest is not None or surface_cache is not None:
        if collision_mapping is not None:
            raise FormatError('Choose an explicit collision mapping or a target surface catalog, not both')
        if metadata.version not in SOURCE_VERSIONS:
            raise FormatError('Automatic target surface mapping requires the collision of a Source model')
        from .collision import physics_file, source_collision
        from .collision_bvh2 import collision_mapping_for_target_query, source_faces
        from .project_surfaces import _load_catalogs

        collision = source_collision(data, read_input(physics) if physics else physics_file(source, data), position_tolerance=collision_tolerance)
        pertri = source_faces(data)
        if not collision.sections and not pertri.present:
            raise FormatError('Target surface catalog was supplied but the source has no referenced collision geometry')
        catalog = _load_catalogs(
            surface_manifest=surface_manifest,
            surface_cache=surface_cache,
            source_surface_manifest=source_surface_manifest,
            source_surface_cache=source_surface_cache,
        )
        collision_mapping = collision_mapping_for_target_query(
            collision,
            pertri,
            catalog,
            position_tolerance=collision_tolerance,
            source_catalog=catalog.get('source_catalog'),
        )
    elif source_surface_manifest is not None or source_surface_cache is not None:
        raise FormatError('Source surface proof requires a selected target surface manifest or cache')
    name = asset_path(asset_name or f'mdl/{source.stem}.rmdl')
    if not name.endswith('.rmdl'):
        raise FormatError('Model asset name must end in .rmdl')
    inputs = {str(source.resolve()): hashlib.sha256(data).hexdigest()}
    if preserve_compatible_physics and omit_physics:
        raise FormatError('Choose physics preservation or omission, not both')
    embedded_physics = embedded_companions(data).get('physics', b'')
    native_physics_data = read_input(native_physics) if native_physics is not None else None
    physics = Path(physics or source.with_suffix('.phy'))
    physics_data = b''
    if physics.is_file():
        physics_data = read_input(physics)
        inputs[str(physics.resolve())] = hashlib.sha256(physics_data).hexdigest()
    if preserve_compatible_physics and native_physics_data is None:
        if physics_data and embedded_physics and physics_data != embedded_physics:
            raise FormatError('Embedded and external physics disagree; select an authoritative payload explicitly')
        native_physics_data = physics_data or embedded_physics or None
    ragdoll_problem = None
    if omit_physics and native_physics_data is None:
        from .physics import ragdoll_physics

        native_physics_data, ragdoll_problem = ragdoll_physics(
            embedded_physics, physics_data, expected_checksum=metadata.checksum
        )
    keeps_ragdoll = omit_physics and native_physics is None and native_physics_data is not None
    physics_profile = 'apex-s3-phy20-id1'
    bound_physics_data, ragdoll_form_problem = native_physics_data, None
    if native_physics_data is not None:
        from .physics import inspect_physics, native_jointed_physics

        selected = inspect_physics(native_physics_data, expected_checksum=metadata.checksum)
        if selected['profile'] == 'valve-phy16-id0-vphy256':
            if not (preserve_compatible_physics or keeps_ragdoll):
                raise FormatError('Valve physics requires the explicit verified S3 compatibility preservation policy')
            bound_physics_data, physics_profile, ragdoll_form_problem = native_jointed_physics(
                native_physics_data, checksum=metadata.checksum
            )
    if physics_data and physics_data != native_physics_data and not omit_physics:
        raise FormatError('External PHY requires explicit compatibility preservation or --omit-physics')
    companions = {}
    for kind, suffixes in GEOMETRY:
        candidates = []
        for suffix in suffixes:
            path = source.with_suffix(suffix)
            if path.is_file():
                raw = read_input(path)
                digest = hashlib.sha256(raw).hexdigest()
                candidates.append((digest, raw))
                inputs[str(path.resolve())] = digest
        if len({digest for digest, raw in candidates}) > 1:
            raise FormatError(f'Ambiguous {kind} companions; choose one authoritative source')
        if candidates:
            companions[kind] = candidates[0][1]
    labels = model_sequence_names(data)
    original_count = len(labels)
    if len(set(labels)) != len(labels):
        raise FormatError('Duplicate source sequence labels require explicit identity handling')
    paths = sequence_paths(labels, 'animseq/' + name[4:-5] if name.startswith('mdl/') else 'animseq/' + name[:-5])
    from .sequence_execution import execute_sequences

    external_ani = companions.pop('external_ani', None)
    sequences, sequence_execution = execute_sequences(
        data,
        metadata.bone_count,
        external_ani=external_ani,
        layer_guids=[asset_guid(p) for p in paths],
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
        raise FormatError('Animation conversion did not preserve every source sequence identity')
    if adapt_slide:
        from .adaptations import append_viewmodel_slide

        sequences, labels = append_viewmodel_slide(data, sequences, labels, metadata.bone_count)
        paths = sequence_paths(labels, 'animseq/' + name[4:-5] if name.startswith('mdl/') else 'animseq/' + name[:-5])
    slide_count = len(labels) - original_count
    from .animation_bank import complete_source_bank

    labels, sequences, paths, extra_provenance, bank_report = complete_source_bank(
        data,
        metadata.bone_count,
        labels,
        sequences,
        'animseq/' + name[4:-5] if name.startswith('mdl/') else 'animseq/' + name[:-5],
        external_ani=external_ani,
        hierarchy_mode=hierarchy_mode,
        hierarchy_position_tolerance=hierarchy_position_tolerance,
        hierarchy_angular_tolerance=hierarchy_angular_tolerance,
        event_policy=event_policy,
        datapoint_basis=datapoint_basis,
        compression_error=compression_error,
    )
    material_options = {}
    if material_map is None:
        from .identity import material_guid
        from .material_search import model_material_names

        names = model_material_names(metadata, source)
        material_options = {'material_names': names, 'material_guids': [material_guid(n) for n in names]}
    else:
        material_names, guids = resolve_material_map(metadata.materials, material_map)
        material_options = {
            'material_names': material_names,
            'material_guids': guids,
            'replacement_material_map': material_map,
        }
    model, vg, report = convert_model(
        data,
        name=name,
        **companions,
        **material_options,
        collision_mapping=collision_mapping,
        physics=physics_data or embedded_physics,
        normal_tangent_profile=normal_tangent_profile,
        allow_physics_omission=omit_physics,
        detach_physics=bool(embedded_physics and embedded_physics == native_physics_data),
        allow_animation_omission=True,
    )
    if original_count:
        from .model import bind_default_sequence

        model = bind_default_sequence(model, sequences[labels[0] + '.rseq'])
        report['source_default_sequence'] = labels[0]
    outputs = {name: model, name[:-5] + '.vg': vg}
    if native_physics_data is not None:
        from .physics import bind_s3_physics

        if native_physics is not None:
            physics_path = Path(native_physics)
            inputs[str(physics_path.resolve())] = hashlib.sha256(native_physics_data).hexdigest()
        bound, payload, physics_report = bind_s3_physics(model, bound_physics_data, source_profile=physics_profile)
        outputs[name] = bound
        outputs[name[:-5] + '.phy'] = payload
        from .reporting import physics_summary

        report['native_physics_binding'] = physics_summary(physics_report)
        report['physics_omitted'] = bool(embedded_physics and embedded_physics != native_physics_data)
        report['physics_detached_preserved'] = embedded_physics == native_physics_data
    order = engine_sequence_order(paths)
    rig_name = name[:-5] + '.rrig'
    rig_source = data
    if collision_mapping is not None:
        # Model conversion above already parsed and rebound all source convex
        # geometry. Its animation-only companion must not carry model BVH refs.
        from .collision import clear_collision_references

        rig_source = clear_collision_references(data)
    if omit_physics and metadata.version in (52, 53) and collision_mapping is None:
        from .collision import omit_source_collision

        rig_source = omit_source_collision(rig_source)
    rig = attach_sequences(
        seed_model54(rig_source, metadata.version, rig=True, name=rig_name),
        data,
        metadata.version,
        list(range(original_count)),
        order,
    )
    parse_skeleton(rig, 54)
    outputs[rig_name] = bytes(rig)
    for label, path in zip(labels, paths):
        parse_rseq(sequences[label + '.rseq'], metadata.bone_count)
        outputs[path] = sequences[label + '.rseq']
    report['animation_storage'] = 'external RRIG/RSEQ bundle'
    report['detached_source_animation_descriptors'] = report.pop('source_animation_descriptors_omitted')
    report['detached_source_sequence_descriptors'] = report.pop('source_sequence_descriptors_omitted')
    report['animation_preservation'] = bank_report
    report['sequence_execution'] = sequence_execution
    report['event_policy'] = event_policy
    report['ragdoll_kept'] = keeps_ragdoll
    report['ragdoll_problem'] = ragdoll_problem
    report['ragdoll_form_problem'] = ragdoll_form_problem
    report['ragdoll_native_form'] = bound_physics_data is not native_physics_data
    report['external_physics_omitted'] = bool(physics_data) and physics_data != native_physics_data
    if native_physics_data is not None:
        report['physics_binding_policy'] = (
            'detached-source-physics'
            if embedded_physics == native_physics_data
            else 'preserved-native-companion' if physics_data == native_physics_data else 'explicit-native-binding'
        )
    report['sequences_preserved'] = original_count
    report['generated_slide_sequences'] = slide_count
    report['runtime_validation'] = 'not performed'
    report['material_map'] = material_map
    if catalog is not None:
        from .project_surfaces import _verify_catalog

        _verify_catalog(catalog)
        for item in catalog['inputs']:
            inputs[item['path']] = item['sha256']
        report['surface_catalog'] = {
            **catalog,
            'surface_ids': {name: entry['surface_id'] for name, entry in collision_mapping['surfaces'].items()},
            'scope': 'explicit IDs from selected operational catalog inputs; cached original paths are provenance only; engine runtime not observed',
        }
    manifest = {
        'schema': 1,
        'target': 'Apex Season 3',
        'inputs': inputs,
        'report': report,
        'model': name,
        'rig': rig_name,
        'packaging_contract': {'model': {'$animrigs': [rig_name]}, 'rig': {'$sequences': [paths[i] for i in order]}},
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
    outputs['conversion.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    return outputs, manifest


def publish_bundle(outputs, destination, held=None):
    """Publish a complete new directory, preserving inherited Windows access.

    held: {output: file} of bytes that were just read from a finished project. That file gets a second name instead of a copy.
    A converted file is replaced when it changes, never written into, so the projects stay independent."""
    held = held or {}
    destination = Path(destination).absolute()
    if destination.exists():
        raise FormatError('Output directory already exists; choose a new directory')
    destination.parent.mkdir(parents=True, exist_ok=True)
    stage = destination.parent / ('.' + destination.name + '-' + uuid.uuid4().hex)
    stage.mkdir()
    try:
        for relative, raw in outputs.items():
            path = stage.joinpath(*asset_path(relative).split('/'))
            path.parent.mkdir(parents=True, exist_ok=True)
            if relative in held:
                try:
                    os.link(held[relative], path)
                    continue
                except OSError:
                    pass  # A drive without hard links, or a file with as many names as it can have.
            path.write_bytes(raw)
        if destination.exists():
            raise FormatError('Output destination appeared during conversion')
        rut_scratch.publish(stage, destination)
    finally:
        if stage.exists():
            # Only our freshly created, verified staging directory is removed.
            if stage.resolve().parent != destination.parent.resolve() or stage.is_symlink():
                raise FormatError('Unexpected staging directory')
            shutil.rmtree(stage)
