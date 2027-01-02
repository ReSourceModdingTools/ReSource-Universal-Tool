"""Original receipt-bound project reuse before converter producers execute."""

import hashlib
import json
from pathlib import Path
import time

import rut_job_log
from .bundle import publish_bundle
from .project import verify_plan, _digest
from .project_execution import execute_project, writer_fingerprint
from .validation import validate_bundle
from .cache_lock import producer_lock
from .input_files import read_control, read_input


def execute_cached_project(plan, output_map, cache_directory, *, workers=1, backend=None):
    verify_plan(plan)
    writer = writer_fingerprint()
    # Paths intentionally participate: a cache entry cannot attest to a moved
    # source through an unrelated old path. Fresh planning can still dedup aliases.
    inputs = {'plan': plan.to_dict(), 'outputs': output_map, 'writer': writer}
    key, began = _digest(inputs), time.monotonic()
    with producer_lock(cache_directory, key):
        found = _execute_locked(plan, output_map, cache_directory, key, workers, backend)
    rut_job_log.kept('model projects', ' '.join(sorted(map(str, output_map))), inputs, found[2], time.monotonic() - began)
    return found


def _execute_locked(plan, output_map, cache_directory, key, workers, backend):
    location = Path(cache_directory).absolute() / key
    if location.exists():
        validate_bundle(location, verify_sources=True)
        receipt = read_control(location / 'conversion.json')
        if receipt.get('cache_key') != key:
            raise ValueError('Cache receipt key differs from the requested project')
        outputs = {
            name: read_input(location / name, maximum=entry['size']) for name, entry in receipt['outputs'].items()
        }
        for name, raw in outputs.items():
            expected = receipt['outputs'][name]
            if len(raw) != expected['size'] or hashlib.sha256(raw).hexdigest() != expected['sha256']:
                raise ValueError('Cache asset changed while being read: ' + name)
        outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
        verify_plan(plan)
        return outputs, receipt, True
    outputs, receipt = execute_project(plan, output_map, workers=workers, backend=backend)
    receipt['cache_key'] = key
    outputs['conversion.json'] = (json.dumps(receipt, indent=2) + '\n').encode()
    publish_bundle(outputs, location)
    return outputs, receipt, False
