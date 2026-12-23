"""Original source-bound MODEL ownership of rigs and direct sequences."""

import hashlib
from pathlib import Path

from .binary import FormatError
from .bundle import asset_path
from .identity import asset_guid
from .input_files import read_input
from .rig_contracts import _manifest_records, read_dependency_arrays, MAX_METADATA


def load_external_model_contract(dependency_metadata, *, asset_manifest, owner_name, asset_versions=(10, 12)):
    """Inspect inert export records; ARIG sequence arrays remain separate owners."""
    if (
        not isinstance(asset_versions, (tuple, list))
        or not asset_versions
        or any(type(v) is not int or v not in (10, 12) for v in asset_versions)
    ):
        raise FormatError('Model contract requires explicit native model asset versions10 and/or12')
    if not isinstance(owner_name, str):
        raise FormatError('Model owner must be an asset path')
    owner_name = asset_path(owner_name)
    if not owner_name.casefold().endswith('.rmdl'):
        raise FormatError('Model owner must end in .rmdl')
    paths = [Path(dependency_metadata).resolve(), Path(asset_manifest).resolve()]
    if paths[0] == paths[1]:
        raise FormatError('Model metadata and export report must be separate files')
    buffers = [read_input(path, MAX_METADATA) for path in paths]
    records = _manifest_records(buffers[1])
    owner = records.get(owner_name.casefold())
    if owner is None or owner['type'] != 'mdl_' or owner['asset_version'] not in asset_versions:
        raise FormatError('Export report does not prove the selected model owner/profile')
    arrays = read_dependency_arrays(buffers[0], allowed_keys=('rigs', 'seqs'))

    def references(key, suffix, kind):
        rows = []
        identities = {}
        for index, value in enumerate(arrays[key]):
            name = asset_path(value)
            if not name.casefold().endswith(suffix):
                raise FormatError('Model dependency requires ' + suffix + ' suffix')
            guid = f'0x{asset_guid(name):016X}'
            if guid in identities and identities[guid] != name.casefold():
                raise FormatError('Model dependency paths collide under their native GUID')
            identities[guid] = name.casefold()
            record = records.get(name.casefold())
            if record is not None and (record['type'] != kind or record['guid'] != guid):
                raise FormatError('Model dependency conflicts with its exported asset role')
            rows.append(
                {
                    'source_index': index,
                    'path': name,
                    'guid': guid,
                    'asset_version': record['asset_version'] if record else None,
                    'identity_proof': (
                        'exported asset name/GUID' if record else 'GUID derived from original model dependency name'
                    ),
                }
            )
        return rows

    return {
        'schema': 1,
        'kind': 'external-model-animation-contract',
        'owner': owner,
        'rigs': references('rigs', '.rrig', 'arig'),
        'sequences': references('seqs', '.rseq', 'aseq'),
        'ordered_animation_identities_resolved': True,
        'dependency_payload_closure_verified': False,
        'asset_versions': list(asset_versions),
        'dependency_metadata': str(paths[0]),
        'asset_manifest': str(paths[1]),
        'inputs': [
            {'path': str(path), 'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()}
            for path, raw in zip(paths, buffers)
        ],
        'ownership': 'MODEL owns ordered rig and direct sequence references; each ARIG owns its own sequence array.',
        'provenance_scope': 'Caller-selected coherent exports; no cryptographic exporter attestation.',
        'runtime_validation': 'not performed',
    }


def verify_external_model_contract(contract):
    if not isinstance(contract, dict) or contract.get('kind') != 'external-model-animation-contract':
        raise FormatError('Expected an original external model animation contract')
    try:
        expected = load_external_model_contract(
            contract['dependency_metadata'],
            asset_manifest=contract['asset_manifest'],
            owner_name=contract['owner']['path'],
            asset_versions=contract['asset_versions'],
        )
    except (KeyError, TypeError) as error:
        raise FormatError('Malformed external model contract') from error
    if expected != contract:
        raise FormatError('External model ownership or input hashes changed')
    return True
