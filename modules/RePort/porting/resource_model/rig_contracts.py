"""Original inert readers for external ARIG sequence-identity contracts."""

import hashlib
import re
from pathlib import Path

from .binary import FormatError
from .concurrency import memory_byte_budget
from .bundle import asset_path
from .identity import asset_guid
from .input_files import read_input, decode_control
from .format_profiles import rpak_field_max

MAX_METADATA = memory_byte_budget()
# One asset references at most what the RPak asset-entry dependenciesCount field can hold.
MAX_REFERENCES = rpak_field_max('asset', 'dependencies_count')


def _route(value, suffix):
    if not isinstance(value, str) or not value:
        raise FormatError('External rig identity must be a bounded asset path')
    value = asset_path(value)
    if not value.casefold().endswith(suffix):
        raise FormatError('External rig identity requires ' + suffix + ' suffix')
    return value


def _guid(value):
    if not isinstance(value, str) or not re.fullmatch(r'(?:0[xX])?[0-9a-fA-F]{16}', value):
        raise FormatError('Exported asset GUID must contain exactly 16 hexadecimal digits')
    number = int(value, 16)
    if not number:
        raise FormatError('Exported asset GUID cannot be zero')
    return '0x%016X' % number


def read_dependency_arrays(data, *, allowed_keys=('seqs',)):
    """Read bounded key:[path ...] export metadata; never evaluate RSON."""
    if not isinstance(data, bytes) or len(data) > MAX_METADATA:
        raise FormatError('Dependency RSON exceeds its byte limit')
    try:
        text = data.decode('utf-8-sig')
    except UnicodeError as error:
        raise FormatError('Dependency RSON must be UTF-8') from error
    tokens = []
    i = 0
    while i < len(text):
        if text[i].isspace() or text[i] == ',':
            i += 1
            continue
        if text.startswith('//', i):
            end = text.find('\n', i + 2)
            i = len(text) if end < 0 else end + 1
            continue
        if text.startswith('/*', i):
            end = text.find('*/', i + 2)
            if end < 0:
                raise FormatError('Unclosed dependency RSON comment')
            i = end + 2
            continue
        if text[i] in ':[]':
            tokens.append(text[i])
            i += 1
        elif text[i] == '"':
            i += 1
            word = []
            while i < len(text) and text[i] != '"':
                if text[i] == '\\' and i + 1 < len(text) and text[i + 1] in ('"', '\\'):
                    i += 1
                word.append(text[i])
                i += 1
            if i == len(text):
                raise FormatError('Unclosed dependency RSON string')
            tokens.append(''.join(word))
            i += 1
        else:
            start = i
            while i < len(text) and not text[i].isspace() and text[i] not in ':[],"':
                i += 1
            tokens.append(text[start:i])
        if len(tokens) > 2 * MAX_REFERENCES + 32:
            raise FormatError('Dependency token budget exceeded')
    result = {}
    i = 0
    count = 0
    while i < len(tokens):
        key = tokens[i]
        i += 1
        if key not in allowed_keys or key in result:
            raise FormatError('Unknown or duplicate dependency array: ' + key)
        if tokens[i : i + 2] != [':', '[']:
            raise FormatError('Dependency array requires key: [ ... ]')
        i += 2
        values = []
        while i < len(tokens) and tokens[i] != ']':
            if tokens[i] in (':', '['):
                raise FormatError('Nested dependency RSON is not admitted')
            values.append(tokens[i])
            i += 1
            count += 1
            if count > MAX_REFERENCES:
                raise FormatError('Dependency reference count exceeds its limit')
        if i == len(tokens):
            raise FormatError('Unclosed dependency array')
        i += 1
        result[key] = values
    if set(result) != set(allowed_keys):
        raise FormatError('Dependency RSON is missing required arrays')
    return result


def _manifest_records(raw):
    value = decode_control(raw)
    if set(value) != {'schema', 'assets'} or value['schema'] != 'resource-port-export-v1':
        raise FormatError('Expected the native asset export-report schema')
    rows = value['assets']
    if not isinstance(rows, list) or not 0 < len(rows) <= MAX_REFERENCES:
        raise FormatError('Export report asset count exceeds bounded profile')
    records = {}
    guids = {}
    for row in rows:
        if not isinstance(row, dict) or set(row) != {'guid', 'type', 'version', 'name'}:
            raise FormatError('Invalid native export-report asset record')
        name = row['name']
        if not isinstance(name, str) or not name:
            raise FormatError('Invalid exported asset name')
        name = asset_path(name)
        guid = _guid(row['guid'])
        if type(row['version']) is not int or row['version'] < 0 or not isinstance(row['type'], str):
            raise FormatError('Invalid exported asset type/version')
        if asset_guid(name) != int(guid, 16):
            raise FormatError('Exported asset name/GUID identity mismatch: ' + name)
        key = name.casefold()
        if key in records or guid in guids:
            raise FormatError('Duplicate or aliased native export asset identity')
        records[key] = {'path': name, 'guid': guid, 'type': row['type'], 'asset_version': row['version']}
        guids[guid] = key
    return records


def _contract_arrays(raw, manifest, owner_name, asset_versions):
    owner_name = _route(owner_name, '.rrig')
    records = _manifest_records(manifest)
    owner = records.get(owner_name.casefold())
    if owner is None or owner['type'] != 'arig' or owner['asset_version'] not in asset_versions:
        raise FormatError('Export report does not prove the selected ARIG owner/profile')
    sequences = []
    identities = {}
    for index, name in enumerate(read_dependency_arrays(raw)['seqs']):
        name = _route(name, '.rseq')
        guid = '0x%016X' % asset_guid(name)
        if guid in identities and identities[guid] != name.casefold():
            raise FormatError('Sequence paths collide under the native GUID contract')
        identities[guid] = name.casefold()
        record = records.get(name.casefold())
        if record is not None and (record['type'] != 'aseq' or record['guid'] != guid):
            raise FormatError('Sequence identity has a conflicting exported asset record')
        sequences.append(
            {
                'source_index': index,
                'path': name,
                'guid': guid,
                'asset_version': record['asset_version'] if record else None,
                'identity_proof': (
                    'exported asset name/GUID' if record else 'GUID derived from authoritative dependency name'
                ),
            }
        )
    return owner, sequences, [row for row in records.values() if row['type'] == 'aseq']


def load_external_rig_contract(dependency_metadata, *, asset_manifest, owner_name, asset_versions=(4,)):
    if (
        not isinstance(asset_versions, (tuple, list))
        or not asset_versions
        or any(type(v) is not int or v not in (4, 5, 6, 7) for v in asset_versions)
    ):
        raise FormatError('Explicit ARIG asset versions must be selected from 4, 5, 6 and 7')
    paths = [Path(dependency_metadata).resolve(), Path(asset_manifest).resolve()]
    if paths[0] == paths[1]:
        raise FormatError('Dependency metadata and export report must be separate inputs')
    buffers = [read_input(path, MAX_METADATA) for path in paths]
    owner, sequences, catalog = _contract_arrays(*buffers, owner_name, asset_versions)
    return {
        'schema': 1,
        'kind': 'external-arig-sequence-contract',
        'owner': owner,
        'sequences': sequences,
        'ordered_sequence_identities_resolved': True,
        'sequence_payload_closure_verified': False,
        'sequence_assets': catalog,
        'asset_versions': list(asset_versions),
        'dependency_metadata': str(paths[0]),
        'asset_manifest': str(paths[1]),
        'inputs': [
            {'path': str(path), 'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()}
            for path, raw in zip(paths, buffers)
        ],
        'ownership': 'ARIG owns ordered sequences; consuming MODEL owns its separate ordered rig list.',
        'runtime_validation': 'not performed',
    }


def verify_external_rig_contract(contract):
    if not isinstance(contract, dict) or contract.get('kind') != 'external-arig-sequence-contract':
        raise FormatError('Expected an original external ARIG contract')
    try:
        expected = load_external_rig_contract(
            contract['dependency_metadata'],
            asset_manifest=contract['asset_manifest'],
            owner_name=contract['owner']['path'],
            asset_versions=contract['asset_versions'],
        )
    except (KeyError, TypeError) as error:
        raise FormatError('Incomplete external ARIG contract') from error
    if contract != expected:
        raise FormatError('External rig contract or input hashes changed; load a fresh contract')
    return True
