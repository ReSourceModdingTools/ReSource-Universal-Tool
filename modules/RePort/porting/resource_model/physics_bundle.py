"""Original loose rigid-physics conversion with explicit units and basis."""

import hashlib
import json
from pathlib import Path

from .binary import FormatError
from .bundle import asset_path
from .input_files import read_input
from .physics import convert_valve_rigid_physics, parse_s3_physics, PhysicsError
from .reporting import physics_summary


def convert_physics_bundle(source, *, asset_name=None, source_units, basis='native-ivp-to-source'):
    """Return unpublished native PHY bytes and a source-bound compact receipt.

    This selects only the verified single-group rigid/no-constraint writer.
    It neither guesses units nor attaches physics to an unrelated model.
    """
    source = Path(source)
    name = asset_path(asset_name or f'mdl/{source.stem}.phy')
    if not name.startswith('mdl/') or not name.endswith('.phy'):
        raise FormatError('Loose physics asset name must use a relative mdl/ path ending in .phy')
    data = read_input(source)
    try:
        converted, report = convert_valve_rigid_physics(data, source_units=source_units, basis=basis)
    except (TypeError, OverflowError) as exc:
        raise PhysicsError(
            'Physics basis must be native-ivp-to-source or an explicit finite orthonormal 3x3 matrix'
        ) from exc
    parse_s3_physics(converted, expected_checksum=report['checksum'])
    receipt = {
        'schema': 1,
        'target': 'Apex Season 3',
        'converter': 'original-in-process',
        'writer_profile': 'valve-vphy256-single-group-rigid-no-constraints',
        'inputs': {str(source.resolve()): hashlib.sha256(data).hexdigest()},
        'report': {'role': 'rigid-physics', 'physics': physics_summary(report), 'runtime_validation': 'not performed'},
        'outputs': {name: {'size': len(converted), 'sha256': hashlib.sha256(converted).hexdigest()}},
        'packaging_entries': [],
        'runtime_validation': 'not performed',
    }
    receipt = json.loads(json.dumps(receipt, allow_nan=False))
    encoded = (json.dumps(receipt, indent=2, allow_nan=False) + '\n').encode()
    return {name: converted, 'conversion.json': encoded}, receipt
