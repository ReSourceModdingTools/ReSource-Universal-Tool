"""Original explicit modern geometry-only conversion; no model inference."""

import hashlib
import json
from pathlib import Path

from .binary import FormatError
from .bundle import asset_path
from .concurrency import resolve_execution
from .format_profiles import limit
from .input_files import read_input
from .modern_geometry import convert_vg12_1, validate_shared_vg1


def convert_geometry_bundle(
    source,
    *,
    source_profile,
    bone_count=None,
    bone_remap=None,
    mesh_metadata=None,
    metadata_source,
    metadata_profile,
    weight_profile,
    asset_name=None,
):
    name = asset_path(asset_name or f'mdl/{Path(source).stem}.vg')
    if not name.startswith('mdl/') or not name.endswith('.vg'):
        raise FormatError('Geometry identity must be a relative mdl/ path ending in .vg')
    if (bone_remap is None) != (mesh_metadata is None):
        raise FormatError('Provide both explicit metadata files, or extract both from the matching RMDL')
    automatic = bone_remap is None
    sources = [
        Path(p).resolve()
        for p in ((source, metadata_source) if automatic else (source, metadata_source, bone_remap, mesh_metadata))
    ]
    sizes = [p.stat().st_size for p in sources]
    if any(size > limit('file_bytes') for size in sizes[:2]):
        raise FormatError('Geometry or model is larger than its int32 offsets reach')
    if not automatic and (sizes[2] > limit('bones') or sizes[3] > limit('mesh_metadata_bytes')):
        raise FormatError('Pairing metadata is larger than a skeleton palette or a mesh table can be')
    admission = resolve_execution(1, 'serial', 1, expanded_work_bytes=8 * sum(sizes))
    buffers = [read_input(path, maximum=size) for path, size in zip(sources, sizes)]
    hashes = [hashlib.sha256(raw).hexdigest() for raw in buffers]
    extraction = None
    if automatic:
        from .modern_geometry_metadata import extract_vg12_1_metadata

        extracted = extract_vg12_1_metadata(buffers[1], source_profile='apex-v12.1-rmdl')
        if bone_count is not None and bone_count != extracted['bone_count']:
            raise FormatError('Declared skeleton size differs from the selected RMDL metadata')
        bone_count = extracted['bone_count']
        palette, metadata = extracted['bone_remap'], extracted['mesh_metadata']
        extraction = extracted['provenance']
    else:
        if bone_count is None:
            raise FormatError('Explicit metadata files require a declared skeleton size')
        palette, metadata = buffers[2], buffers[3]
    converted, report = convert_vg12_1(
        buffers[0],
        source_profile=source_profile,
        bone_remap=palette,
        mesh_metadata=metadata,
        bone_count=bone_count,
        metadata_profile=metadata_profile,
        metadata_source_sha256=hashes[1],
        weight_profile=weight_profile,
    )
    validate_shared_vg1(
        converted, bone_count=bone_count, weight_profile=weight_profile, metadata_profile=metadata_profile
    )
    for path, size, digest in zip(sources, sizes, hashes):
        if hashlib.sha256(read_input(path, maximum=size)).hexdigest() != digest:
            raise FormatError('Geometry pairing input changed during conversion')
    report.update(
        role='geometry-only',
        bones=bone_count,
        resource_admission=admission,
        metadata_extraction=extraction,
        packaging_ready=False,
        pairing='Caller-declared matching RMDL and extracted metadata; hashes bind supplied files, not a cryptographic source pairing',
        required_external_assets=['matching target-compatible model metadata'],
        runtime_validation='not performed',
    )
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3',
        'inputs': dict(zip(map(str, sources), hashes)),
        'report': report,
        'packaging_entries': [],
        'outputs': {name: {'size': len(converted), 'sha256': hashlib.sha256(converted).hexdigest()}},
    }
    return {name: converted, 'conversion.json': (json.dumps(receipt, indent=2) + '\n').encode()}, receipt
