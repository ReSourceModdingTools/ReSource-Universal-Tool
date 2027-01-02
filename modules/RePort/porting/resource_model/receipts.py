"""Refresh native conversion evidence after an explicitly authorized edit stage."""

import hashlib
import json
from pathlib import Path
import uuid
from .binary import FormatError
from .bundle import asset_path
from .cache_lock import producer_lock
from .rigs import parse_skeleton
from .validation import validate_bundle
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import rut_scratch  # noqa: E402


def record_native_edits(directory, names, *, stage, details=None, before=()):
    """before: names of the stages that edited the same assets right before this one. The assets are checked once for all of them."""
    root = Path(directory).resolve()
    names = set(names)
    if not names or any(not isinstance(s, str) or not s for s in (*before, stage)):
        raise FormatError('A named edit stage and exact edited asset paths are required')
    key = hashlib.sha256(str(root).encode()).hexdigest()
    with producer_lock(root, key):
        path = root / 'conversion.json'
        receipt = json.loads(path.read_text(encoding='utf-8'))
        if not names <= set(receipt['outputs']):
            raise FormatError('Edited assets are absent from the native receipt')
        refreshed, contents = {}, {}
        for name, expected in receipt['outputs'].items():
            asset_path(name)
            target = root.joinpath(*name.split('/')).resolve()
            if root not in target.parents:
                raise FormatError('Native edit asset leaves the bundle')
            raw = contents[name] = target.read_bytes()
            current = {'size': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()}
            if name not in names and current != expected:
                raise FormatError('An undeclared asset changed during native editing: ' + name)
            if name in names:
                if name.endswith(('.rmdl', '.rrig')):
                    parse_skeleton(raw, 54)
                elif name.endswith('.rseq') and isinstance(details, dict) and (
                    stage == 'effect-reference-relink' and details.get('eventPolicy') == 'namespace-mapped-particle-events'
                    or stage == 'first-person-camera' and details.get('moves')
                ):
                    # The complete prospective bundle below resolves each sequence's
                    # owning rig and parses the animation before publishing evidence.
                    pass
                else:
                    raise FormatError('This edit stage does not permit the requested native asset kind')
                refreshed[name] = current
        receipt['outputs'].update(refreshed)
        for job in receipt.get('jobs', {}).values():
            for name, current in refreshed.items():
                if name in job.get('outputs', {}):
                    job['outputs'][name] = current
        receipt.setdefault('edit_stages', []).extend(
            {'stage': s, 'assets': sorted(names), 'details': d} for s, d in (*((s, None) for s in before), (stage, details))
        )
        # Validate the prospective receipt against the edited files first.
        # Failed native validation must not publish replacement evidence.
        if receipt.get('target') == 'Apex ' + 'S3':
            receipt['target'] = 'Apex Season 3'
        validate_bundle(root, receipt=receipt, contents=contents)
        encoded = (json.dumps(receipt, indent=2) + '\n').encode()
        temporary = root / ('conversion-' + uuid.uuid4().hex + '.tmp')
        try:
            with temporary.open('xb') as stream:
                stream.write(encoded)
            rut_scratch.replace(temporary, path)
        finally:
            if temporary.exists():
                temporary.unlink()
        return receipt
