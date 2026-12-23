"""Explicit Apex8 geometry route, preserving the admitted model payload."""

import hashlib
import json
from pathlib import Path
from .binary import FormatError
from .bundle import asset_path
from .model import convert_rmdl8


def convert_apex8_bundle(source, *, asset_name=None):
    source = Path(source)
    data = source.read_bytes()
    name = asset_path(asset_name or f'mdl/{source.stem}.rmdl')
    if not name.endswith('.rmdl'):
        raise FormatError('Apex8 model asset name must end in .rmdl')
    inputs = {str(source.resolve()): hashlib.sha256(data).hexdigest()}
    companions = {}
    for role, suffixes in (('vtx', ('.dx90.vtx', '.vtx')), ('vvd', ('.vvd',)), ('vvc', ('.vvc',)), ('vvw', ('.vvw',))):
        found = []
        for suffix in suffixes:
            path = source.with_suffix(suffix)
            if path.is_file():
                raw = path.read_bytes()
                digest = hashlib.sha256(raw).hexdigest()
                inputs[str(path.resolve())] = digest
                found.append((digest, raw))
        if len({digest for digest, raw in found}) > 1:
            raise FormatError(f'Ambiguous {role} companions; choose one authoritative source')
        companions[role] = found[0][1] if found else None
    model, vg, report = convert_rmdl8(data, **companions)
    report['runtime_validation'] = 'not performed'
    report['external_dependencies'] = 'preserved; not resolved or packaged by geometry-only route'
    outputs = {name: model, name[:-5] + '.vg': vg}
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3',
        'inputs': inputs,
        'report': report,
        'outputs': {p: {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()} for p, raw in outputs.items()},
    }
    outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
    return outputs, receipt
