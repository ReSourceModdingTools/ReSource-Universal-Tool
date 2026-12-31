"""Edits of the sequences in converted projects, with their receipts."""

import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

from .receipts import record_native_edits
from .validation import validate_bundle


def merged_receipts(root):
    """{path: receipt} of a project merged from several models: the merge keeps the receipt of each model beside the assets."""
    found = sorted((root.parent / 'provenance').glob('project-*.json'))
    if not found:
        raise ValueError(f'{root.parent.name} has no conversion receipt')
    return {path: json.loads(path.read_text(encoding='utf-8')) for path in found}


def project_receipts(manifest):
    """(build, folder of the assets, {path: receipt}) of a converted project."""
    build = json.loads(Path(manifest).resolve().read_text(encoding='utf-8-sig'))
    root = Path(build['assetsDir']).resolve()
    single = root / 'conversion.json'
    return build, root, {single: json.loads(single.read_text(encoding='utf-8-sig'))} if single.is_file() else merged_receipts(root)


def edit_sequences(manifest, edit, *, stage, details):
    """Change the sequences of a converted project. edit(asset, data) returns the new data. All of them change or none does.

    Returns (how many sequences the project has, the assets that changed)."""
    build, root, receipts = project_receipts(manifest)
    single = root / 'conversion.json'
    if any(
        receipt.get('target') not in ('Apex Season 3', 'Apex ' + 'S3')
        or receipt.get('report', {}).get('output_season', 3) != 3
        for receipt in receipts.values()
    ):
        raise ValueError('Sequence edits require a validated S3 native project')
    if single in receipts:
        validate_bundle(root)
    files = []
    for asset in build['files']:
        if asset['_type'] != 'aseq':
            continue
        path = (root / asset['_path']).resolve()
        if not path.is_relative_to(root) or path.suffix.casefold() != '.rseq':
            raise ValueError('Sequence asset leaves native project')
        files.append(path)
    files = sorted(set(files))
    edits = {}
    for path in files:
        before, name = path.read_bytes(), path.relative_to(root).as_posix()
        if single not in receipts:
            digest = hashlib.sha256(before).hexdigest()
            if not any(r['outputs'].get(name, {}).get('sha256') == digest for r in receipts.values()):
                raise ValueError('No receipt of this project has the sequence ' + name)
        after = edit(name, before)
        if before != after:
            edits[path] = (before, after)

    def write(path, data):
        fd, temp = tempfile.mkstemp(prefix='sequence-edit-', suffix='.tmp', dir=path.parent)
        try:
            with os.fdopen(fd, 'wb') as stream:
                stream.write(data)
            rut_scratch.replace(temp, path)
        finally:
            Path(temp).unlink(missing_ok=True)

    try:
        for path, (_, after) in edits.items():
            write(path, after)
        names = [p.relative_to(root).as_posix() for p in edits]
        if edits and single in receipts:
            record_native_edits(root, names, stage=stage, details=details)
        elif edits:
            for path, receipt in receipts.items():
                own = {n: p for n, p in zip(names, edits) if n in receipt['outputs']}
                for name, file in own.items():
                    data = edits[file][1]
                    current = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
                    for outputs in (receipt['outputs'], *(j.get('outputs', {}) for j in receipt.get('jobs', {}).values())):
                        if name in outputs:
                            outputs[name] = current
                if own:
                    receipt.setdefault('edit_stages', []).append({'stage': stage, 'assets': sorted(own), 'details': details})
                    write(path, json.dumps(receipt, indent=2).encode())
    except Exception:
        for path, (before, _) in edits.items():
            write(path, before)
        raise
    return len(files), [path.relative_to(root).as_posix() for path in edits]
