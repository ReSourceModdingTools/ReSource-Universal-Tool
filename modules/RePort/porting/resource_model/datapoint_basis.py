"""Explicit sampled DP basis policy, independent of decoder and binary codec."""

from copy import deepcopy
import math

from .binary import FormatError

PRESERVE = 'preserve'
LEGACY_ROOT = 'legacy-root-z-minus90'


def _triples(values, label):
    if not isinstance(values, (list, tuple)) or not 1 <= len(values) <= 16000000:
        raise FormatError('Invalid datapoint basis ' + label + ' sample count')
    for value in values:
        if (
            not isinstance(value, (list, tuple))
            or len(value) != 3
            or any(isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v) for v in value)
        ):
            raise FormatError('Datapoint basis ' + label + ' requires finite triples')
    return values


def apply_datapoint_basis(samples, *, profile=PRESERVE, additive=False, positions='absolute', rest_positions=None):
    """Return independent bone/channel/frame samples and a policy receipt.

    Rotation triples are absolute roll/pitch/yaw radians. Absolute positions
    include the rest translation; target-relative positions are deltas from an
    unchanged rest translation. The legacy profile selects index zero exactly,
    not every parentless bone. The caller must supply its dense root channels.
    """
    if profile not in (PRESERVE, LEGACY_ROOT):
        raise FormatError('Unknown datapoint basis profile')
    if type(additive) is not bool:
        raise FormatError('Datapoint additive policy must be boolean')
    if positions not in ('absolute', 'target-relative'):
        raise FormatError('Unknown datapoint position space')
    if not isinstance(samples, dict) or len(samples) > 65536:
        raise FormatError('Invalid datapoint basis bone samples')
    report = {
        'profile': profile,
        'applied': False,
        'bone_index': None,
        'position_space': positions,
        'additive': additive,
        'runtime_validation': 'not performed',
    }
    if profile == PRESERVE or additive:
        report['reason'] = (
            'preserved by default' if profile == PRESERVE else 'legacy operation excludes additive animation'
        )
        return deepcopy(samples), report
    root = samples.get(0)
    if not isinstance(root, dict) or 'position' not in root or 'rotation' not in root:
        raise FormatError(
            'Legacy datapoint basis requires dense absolute-or-relative root0 position and absolute rotation channels'
        )
    points = _triples(root['position'], 'position')
    angles = _triples(root['rotation'], 'rotation')
    if len(points) != len(angles):
        raise FormatError('Datapoint basis root channel frame counts differ')
    rest = (0.0, 0.0, 0.0)
    if positions == 'target-relative':
        try:
            rest = rest_positions[0]
        except (KeyError, IndexError, TypeError) as error:
            raise FormatError('Target-relative datapoint basis requires root0 rest position') from error
        _triples([rest], 'rest position')
    out = deepcopy(samples)
    # Precompose a world-space -Z quarter turn. Its exact signed permutation
    # avoids trig residuals; restore the unchanged target rest origin afterward.
    out[0]['position'] = [(p[1] + rest[1] - rest[0], -p[0] - rest[0] - rest[1], p[2]) for p in points]
    out[0]['rotation'] = [(a[0], a[1], a[2] - math.pi / 2) for a in angles]
    if not all(math.isfinite(v) for p in out[0]['position'] + out[0]['rotation'] for v in p):
        raise FormatError('Datapoint basis transformation overflowed')
    report.update(
        applied=True,
        bone_index=0,
        frames=len(points),
        composition='world Rz(-pi/2) precomposed with absolute root0 transform',
        rest_translation_preserved=positions == 'target-relative',
    )
    return out, report
