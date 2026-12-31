"""Original triangle-area/UV-gradient analysis for mesh texture demand.

This module uses differential geometry, not a transcription of engine code.
The histogram convention is explicit; integration requires its native profile.
"""

from itertools import chain
import math
import struct


class TextureDensityError(ValueError):
    pass


def _dot(a, b):
    return math.fsum((a[0] * b[0], a[1] * b[1], a[2] * b[2]))


def _sub(a, b):
    return a[0] - b[0], a[1] - b[1], a[2] - b[2]


def _cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


class _AreaSum:
    """Compensated area accumulation with fixed memory, independent of faces."""

    def __init__(self):
        self.total = 0.0
        self.correction = 0.0

    def add(self, value):
        combined = self.total + value
        self.correction += (
            (self.total - combined) + value if abs(self.total) >= abs(value) else (value - combined) + self.total
        )
        self.total = combined

    def value(self):
        return self.total + self.correction


def triangle_density_histogram(positions, uvs, indices, *, bin_origin):
    """Accumulate physical triangle area by log2(world units per UV unit).

    Histograms are interleaved U/V,16 bins each. Uniform UV coordinates have
    zero derivative and contribute no demand for that axis. No stream changes.
    """
    if type(bin_origin) is not int or not -32 <= bin_origin <= 32:
        raise TextureDensityError('Density bin origin must be an explicit bounded integer')
    if len(positions) != len(uvs) or len(indices) % 3 or len(positions) > 65536:
        raise TextureDensityError('Density positions/UVs/triangle indices disagree')
    for rows, width in ((positions, 3), (uvs, 2)):
        values = list(chain.from_iterable(rows))
        if set(map(len, rows)) - {width} or set(map(type, values)) - {int, float} or not all(map(math.isfinite, values)):
            raise TextureDensityError('Density inputs require finite position3/UV2 values')
    if indices and (set(map(type, indices)) != {int} or min(indices) < 0 or max(indices) >= len(positions)):
        raise TextureDensityError('Density triangle references an absent vertex')
    bins = [_AreaSum() for _ in range(32)]
    areas = _AreaSum()
    degenerate = 0
    constant = [0, 0]
    clamped = [0, 0]
    for at in range(0, len(indices), 3):
        ia, ib, ic = indices[at : at + 3]
        a, b, c = positions[ia], positions[ib], positions[ic]
        edge = _sub(b, a)
        other = _sub(c, a)
        normal = _cross(edge, other)
        normal2 = _dot(normal, normal)
        if normal2 == 0:
            degenerate += 1
            continue
        area = math.sqrt(normal2) * 0.5
        if not math.isfinite(area):
            raise TextureDensityError('Density triangle area exceeds finite arithmetic')
        areas.add(area)
        # Dual tangent vectors solve the two edge directional-derivative equations.
        x0, x1, x2 = _cross(other, normal)
        y0, y1, y2 = _cross(normal, edge)
        ua, ub, uc = uvs[ia], uvs[ib], uvs[ic]
        for axis in (0, 1):
            du = ub[axis] - ua[axis]
            dv = uc[axis] - ua[axis]
            gradient = (du * x0 + dv * y0) / normal2, (du * x1 + dv * y1) / normal2, (du * x2 + dv * y2) / normal2
            norm2 = _dot(gradient, gradient)
            if norm2 == 0:
                constant[axis] += 1
                continue
            if not math.isfinite(norm2):
                raise TextureDensityError('Density UV gradient exceeds finite arithmetic')
            level = math.floor(bin_origin - 0.5 * math.log2(norm2))
            if not 0 <= level < 16:
                clamped[axis] += 1
            level = max(0, min(15, level))
            bins[level * 2 + axis].add(area)
    histogram = [values.value() for values in bins]
    return histogram, {
        'triangle_count': len(indices) // 3,
        'surface_area': areas.value(),
        'degenerate_triangles': degenerate,
        'constant_uv_axis_triangles': constant,
        'clamped_uv_axis_triangles': clamped,
        'bin_origin': bin_origin,
        'histogram_area_by_axis': [math.fsum(histogram[axis::2]) for axis in range(2)],
    }


def encode_density_histogram(histogram):
    """Encode conservative positive-preserving coefficients in admitted mesh48.

    Scale is the largest physical-area bin. Upward float32 and coefficient
    rounding preserve nonzero demand and bound quantization by scale/255.
    This is an original quantization policy, not native bit-identity.
    """
    if len(histogram) != 32 or any(type(v) not in (int, float) or not math.isfinite(v) or v < 0 for v in histogram):
        raise TextureDensityError('Density histogram requires32 finite nonnegative areas')
    maximum = max(histogram)
    if not maximum:
        return bytes(48), {'scale': 0.0, 'maximum_bin_area_error': 0.0, 'quantization': 'upward-positive-preserving'}
    try:
        encoded = struct.pack('<f', maximum)
    except (OverflowError, struct.error) as error:
        raise TextureDensityError('Density scale is outside finite float32') from error
    scale = struct.unpack('<f', encoded)[0]
    if scale < maximum:
        word = struct.unpack('<I', encoded)[0] + 1
        scale = struct.unpack('<f', struct.pack('<I', word))[0]
    if not math.isfinite(scale):
        raise TextureDensityError('Density scale is outside finite float32')
    coefficients = bytes(min(255, max(1, math.ceil(v / scale * 255))) if v else 0 for v in histogram)
    result = bytes(8) + struct.pack('<f', scale) + bytes(4) + coefficients
    return result, {
        'scale': scale,
        'maximum_bin_area_error': scale / 255.0,
        'quantization': 'upward-positive-preserving',
    }


def build_texture_density(lods):
    """Build one admitted mesh48 per matching mesh identity across LODs.

    Per-bin maxima bound each individual LOD's area demand. UV0 is used;
    material-specific coordinate transforms are not inferred from geometry.
    """
    if not lods or not 1 <= len(lods) <= 8:
        raise TextureDensityError('Texture density requires1..8 geometry LODs')
    count = len(lods[0].meshes)
    if any(len(lod.meshes) != count for lod in lods):
        raise TextureDensityError('Texture density requires matching mesh identities across LODs')
    output = bytearray()
    reports = []
    for identity in range(count):
        per_lod = []
        envelope = [0.0] * 32
        for lod in lods:
            mesh = lod.meshes[identity]
            histogram, report = triangle_density_histogram(
                [v.position for v in mesh.vertices], [v.uv for v in mesh.vertices], mesh.indices, bin_origin=2
            )
            envelope = [max(a, b) for a, b in zip(envelope, histogram)]
            per_lod.append(report)
        record, quantization = encode_density_histogram(envelope)
        output += record
        zero_reason = None
        if not any(record[16:]):
            zero_reason = (
                'no triangle area'
                if not any(r['surface_area'] for r in per_lod)
                else 'both UV derivatives constant on every nondegenerate triangle'
            )
        reports.append(
            {
                'mesh': identity,
                'lods': per_lod,
                **quantization,
                'nonzero_coefficients': sum(bool(x) for x in record[16:]),
                'zero_density_reason': zero_reason,
            }
        )
    return bytes(output), {
        'profile': 'original-area-gradient-max-lod-v1',
        'field_profile': 's3-texture-streaming-mesh48',
        'uv_set': 0,
        'bin_origin': 2,
        'lod_policy': 'maximum physical triangle area per bin across matching LOD meshes',
        'density_generation': 'original differential triangle geometry',
        'quantization': 'upward-positive-preserving',
        'meshes': reports,
        'nonzero_meshes': sum(bool(r['nonzero_coefficients']) for r in reports),
        'native_compiler_bit_identity': False,
        'runtime_validation': 'not performed',
    }
