"""Original, explicit-domain conversion of measured native color-correction LUTs.

Profiles state the input/output transforms and axis order; no engine is assigned
an assumed gamma, tint or saturation adjustment. Unsupported transforms refuse.
"""

from array import array
from pathlib import Path
import hashlib
import json
import math
import struct
import uuid
import universal_project as graph
import rut_scratch

VERSION = 3
PROFILE_SCHEMA = 'resource-color-correction-profile-v1'
SCHEMA = 'resource-color-correction-conversion-v1'
FORMATS = {'raw32-rgb8': (32, 3, 0), 'raw-hdr33-r10g10b10a2': (33, 4, 4)}


def _json(path):
    path = Path(path).resolve(strict=True)
    if path.stat().st_size > 1024 * 1024:
        raise ValueError('Color-correction profile exceeds 1MiB')
    return json.loads(path.read_bytes())


def _hash(data):
    return hashlib.sha256(data).hexdigest()


def _canonical(data):
    return json.dumps(data, sort_keys=True, separators=(',', ':'), allow_nan=False).encode()


def _triple(value):
    if isinstance(value, (int, float)):
        value = [value] * 3
    if (
        not isinstance(value, list)
        or len(value) != 3
        or any(not isinstance(n, (int, float)) or not math.isfinite(n) for n in value)
    ):
        raise ValueError('Domain parameters require finite scalar/RGB values')
    return tuple(value)


def _operations(operations, rgb, inverse=False):
    if not isinstance(operations, list) or len(operations) > 16:
        raise ValueError('A domain transform requires at most 16 explicit operations')
    for row in reversed(operations) if inverse else operations:
        op = row['op']
        operation_inverse = inverse != bool(row.get('inverse', False))
        if op == 'affine':
            scale, offset = _triple(row['scale']), _triple(row.get('offset', 0))
            if any(n == 0 for n in scale):
                raise ValueError('Domain scale must be invertible')
            rgb = tuple((v - b) / a if operation_inverse else v * a + b for v, a, b in zip(rgb, scale, offset))
        elif op == 'power':
            power = _triple(row['exponent'])
            if any(n <= 0 or n > 16 for n in power) or any(v < 0 for v in rgb):
                raise ValueError('Power domain requires nonnegative inputs and exponent 0..16')
            rgb = tuple(v ** (1 / p if operation_inverse else p) for v, p in zip(rgb, power))
        elif op in ('srgb-decode', 'srgb-encode'):
            decode = (op == 'srgb-decode') != operation_inverse
            if any(v < 0 for v in rgb):
                raise ValueError('sRGB domain requires nonnegative values')
            rgb = tuple(
                (
                    (v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4)
                    if decode
                    else (v * 12.92 if v <= 0.0031308 else 1.055 * v ** (1 / 2.4) - 0.055)
                )
                for v in rgb
            )
        elif op in ('log2', 'exp2'):
            logarithm = (op == 'log2') != operation_inverse
            if logarithm and any(v <= 0 for v in rgb):
                raise ValueError('Logarithmic LUT domain encountered a nonpositive value')
            rgb = tuple(math.log2(v) if logarithm else math.exp2(v) for v in rgb)
        elif op in ('st2084-encode', 'st2084-decode'):
            decode = (op == 'st2084-decode') != operation_inverse
            m1, m2, c1, c2, c3 = 2610 / 16384, 2523 / 32, 3424 / 4096, 2413 / 128, 2392 / 128
            if any(v < 0 for v in rgb):
                raise ValueError('ST2084 requires nonnegative inputs')
            values = []
            for value in rgb:
                if decode:
                    p = value ** (1 / m2)
                    denominator = c2 - c3 * p
                    if denominator <= 0:
                        raise ValueError('ST2084 decode exceeds its finite domain')
                    values.append((max(p - c1, 0) / denominator) ** (1 / m1))
                else:
                    p = value**m1
                    values.append(((c1 + c2 * p) / (1 + c3 * p)) ** m2)
            rgb = tuple(values)
        elif op == 'rational-tone':
            coefficients = row['coefficients']
            if (
                not isinstance(coefficients, list)
                or len(coefficients) != 5
                or any(not isinstance(v, (int, float)) or not math.isfinite(v) or v < 0 for v in coefficients)
            ):
                raise ValueError('Rational tone curve requires five nonnegative finite coefficients')
            a, b, c, d, e = coefficients
            if e <= 0 or a + b <= 0 or a * d < b * c:
                raise ValueError('Rational tone curve is not strictly monotonic on nonnegative inputs')
            domain_max = row.get('domain_max')
            if domain_max is not None and (
                not isinstance(domain_max, (int, float)) or not math.isfinite(domain_max) or domain_max <= 0
            ):
                raise ValueError('Invalid rational curve domain maximum')
            clamp = row.get('outside') == 'clamp'
            curve = lambda x: x * (a * x + b) / (x * (c * x + d) + e)
            values = []
            for value in rgb:
                if value < 0:
                    raise ValueError('Rational tone curve requires nonnegative inputs')
                if not operation_inverse:
                    if domain_max is not None and value > domain_max:
                        if not clamp:
                            raise ValueError('Tone curve input exceeds the selected domain')
                        value = domain_max
                    values.append(curve(value))
                    continue
                if domain_max is not None and value > curve(domain_max):
                    if not clamp:
                        raise ValueError('Inverse tone curve exceeds the selected finite domain')
                    values.append(domain_max)
                    continue
                if value == 0:
                    values.append(0.0)
                    continue
                aa, bb, cc = value * c - a, value * d - b, value * e
                discriminant = bb * bb - 4 * aa * cc
                if aa > 0 or discriminant < 0:
                    raise ValueError('Inverse tone curve has no admissible nonnegative solution')
                root = math.sqrt(discriminant)
                # Choose the equivalent positive root without subtracting nearly equal terms.
                if bb > 0 and aa < 0:
                    values.append((bb + root) / (-2 * aa))
                    continue
                denominator = -bb + root
                if denominator <= 0:
                    raise ValueError('Inverse tone curve reaches its infinite endpoint')
                values.append(2 * cc / denominator)
            rgb = tuple(values)
        elif op == 'peak-exponential-tone':
            threshold, shoulder, exponent = (row[key] for key in ('threshold', 'shoulder', 'exponent'))
            if (
                any(not isinstance(v, (int, float)) or not math.isfinite(v) for v in (threshold, shoulder, exponent))
                or not 0 < threshold < 1
                or shoulder != 1 - threshold
                or exponent >= 0
            ):
                raise ValueError('Peak tone curve requires a continuous positive knee and negative finite exponent')
            peak = max(rgb)
            if any(v < 0 for v in rgb):
                raise ValueError('Peak tone curve requires nonnegative RGB')
            if peak >= threshold:
                if operation_inverse:
                    maximum = row.get('domain_max')
                    if maximum is not None:
                        if not isinstance(maximum, (int, float)) or not math.isfinite(maximum) or maximum < threshold:
                            raise ValueError('Invalid peak curve domain maximum')
                        limit = 1 - shoulder * math.exp2(exponent * (maximum - threshold))
                        if peak >= limit:
                            if row.get('outside') != 'clamp':
                                raise ValueError('Inverse peak tone curve exceeds finite encoding domain')
                            mapped = maximum
                        else:
                            mapped = threshold + math.log2((1 - peak) / shoulder) / exponent
                    else:
                        if peak >= 1:
                            raise ValueError('Inverse peak tone curve reaches its infinite endpoint')
                        mapped = threshold + math.log2((1 - peak) / shoulder) / exponent
                else:
                    mapped = 1 - shoulder * math.exp2(exponent * (peak - threshold))
                rgb = tuple(v * (mapped / peak) for v in rgb)
        else:
            raise ValueError('Unsupported/unmeasured color-correction transform: ' + str(op))
        if any(not math.isfinite(v) for v in rgb):
            raise ValueError('Color-correction transform produced a nonfinite value')
    return rgb


def profile(data):
    if data.get('schema') != PROFILE_SCHEMA or not isinstance(data.get('id'), str) or not data['id']:
        raise ValueError('Expected a named measured color-correction profile')
    storage = data.get('storage', {})
    if storage.get('format') not in FORMATS or sorted(storage.get('axis_order', '')) != ['b', 'g', 'r']:
        raise ValueError('LUT storage needs a supported format and explicit RGB axis permutation')
    if not data.get('reference_space') or 'input_to_reference' not in data or 'output_to_reference' not in data:
        raise ValueError('LUT profile must explicitly define reference space and input/output transforms')
    for key in ('input_to_reference', 'output_to_reference'):
        if not isinstance(data[key], list) or len(data[key]) > 16:
            raise ValueError('Invalid LUT domain operation list')
    if storage['format'].startswith('raw-hdr33'):
        header = bytes.fromhex(storage.get('header_hex', ''))
        if len(header) != 4 or storage.get('alpha_bits') not in range(4):
            raise ValueError('HDR33 requires the measured 4-byte header and explicit packed alpha bits')
    return data


class Lut:
    def __init__(self, data, spec):
        self.profile = profile(spec)
        storage = spec['storage']
        self.size, stride, prefix = FORMATS[storage['format']]
        if len(data) != prefix + self.size**3 * stride:
            raise ValueError('Native LUT byte count does not match its measured format')
        self.values = array('d')
        if prefix:
            # The engine uploads from byte 4 and samples RGB only: header and alpha are free.
            for (packed,) in struct.iter_unpack('<I', data[4:]):
                self.values.extend(
                    ((packed & 1023) / 1023, ((packed >> 10) & 1023) / 1023, ((packed >> 20) & 1023) / 1023)
                )
        else:
            self.values.extend(n / 255 for n in data)

        # A DXGI sRGB view linearizes individual texels before filtering.
        self.linear = None
        if spec.get('sampling', {}).get('texture_dxgi_format') == 29:
            if prefix or spec['output_to_reference'][:1] != [{'op': 'srgb-decode'}]:
                raise ValueError('RGBA8 sRGB sampling requires RGB8 data and a leading sRGB decode')
            table = [_operations([{'op': 'srgb-decode'}], (v / 255,) * 3)[0] for v in range(256)]
            self.linear = array('d', (table[v] for v in data))

    def reference(self, rgb):
        ops = self.profile['output_to_reference']
        if self.linear is not None:
            return _operations(ops[1:], self._sample(rgb, self.linear))
        return _operations(ops, self.sample(rgb))

    def sample(self, rgb):
        return self._sample(rgb, self.values)

    def _sample(self, rgb, values):
        # Texture clamp addressing is an explicit profile contract, not grading.
        address = self.profile.get('address_mode')
        if address not in ('clamp', 'reject'):
            raise ValueError('Select explicit measured clamp/reject LUT addressing')
        if any(not math.isfinite(v) for v in rgb):
            raise ValueError('LUT sampling encountered nonfinite coordinates')
        if address == 'reject' and any(v < 0 or v > 1 for v in rgb):
            raise ValueError('LUT conversion requests coordinates outside the source domain')
        rgb = tuple(min(1.0, max(0.0, v)) for v in rgb)
        by_channel = dict(zip('rgb', rgb))
        coordinates = [by_channel[c] * (self.size - 1) for c in self.profile['storage']['axis_order']]
        lo = [int(math.floor(v)) for v in coordinates]
        hi = [min(self.size - 1, v + 1) for v in lo]
        weight = [v - i for v, i in zip(coordinates, lo)]

        # Preserve constant regions exactly, especially at the inverse tone curve endpoint.
        def lerp(a, b, t):
            return a + (b - a) * t

        wx, wy, wz = weight
        rows = []
        for z in (lo[2], hi[2]):
            for y in (lo[1], hi[1]):
                base = (z * self.size + y) * self.size
                left, right = (base + lo[0]) * 3, (base + hi[0]) * 3
                rows.append(tuple(lerp(values[left + c], values[right + c], wx) for c in range(3)))
        return tuple(lerp(lerp(a, b, wy), lerp(c, d, wy), wz) for a, b, c, d in zip(*rows))


def encode(values, spec, header=None):
    spec = profile(spec)
    storage = spec['storage']
    size, stride, prefix = FORMATS[storage['format']]
    if len(values) != size**3 * 3:
        raise ValueError('LUT output grid extent mismatch')
    if any(not math.isfinite(v) or v < -1e-12 or v > 1 + 1e-12 for v in values):
        raise ValueError('Converted LUT exceeds native normalized output; no invented clipping is applied')
    maximum = 1023 if prefix else 255
    quantized = [int(math.floor(min(1.0, max(0.0, v)) * maximum + 0.5)) for v in values]
    if not prefix:
        return bytes(quantized)
    output = bytearray(bytes.fromhex(storage['header_hex']) if header is None else header)
    for i in range(0, len(quantized), 3):
        output.extend(
            struct.pack(
                '<I', quantized[i] | quantized[i + 1] << 10 | quantized[i + 2] << 20 | storage['alpha_bits'] << 30
            )
        )
    return bytes(output)


def convert_bytes(data, source_profile, target_profile):
    source_profile, target_profile = profile(source_profile), profile(target_profile)
    if source_profile['reference_space'] != target_profile['reference_space']:
        raise ValueError('Source and target LUT profiles have no common measured reference domain')
    source = Lut(data, source_profile)
    if (
        source_profile['storage'] == target_profile['storage']
        and source_profile['input_to_reference'] == target_profile['input_to_reference']
        and source_profile['output_to_reference'] == target_profile['output_to_reference']
    ):
        return bytes(data)
    size = FORMATS[target_profile['storage']['format']][0]
    output = array('d')
    for z in range(size):
        for y in range(size):
            for x in range(size):
                coordinates = dict(
                    zip(target_profile['storage']['axis_order'], (x / (size - 1), y / (size - 1), z / (size - 1)))
                )
                target_input = tuple(coordinates[c] for c in 'rgb')
                reference_input = _operations(target_profile['input_to_reference'], target_input)
                source_input = _operations(source_profile['input_to_reference'], reference_input, inverse=True)
                reference_output = source.reference(source_input)
                output.extend(_operations(target_profile['output_to_reference'], reference_output, inverse=True))
    # An HDR source keeps its own header word; other sources use the profile's.
    prefix = FORMATS[source_profile['storage']['format']][2]
    return encode(output, target_profile, data[:prefix] if prefix else None)


def neutral_ramp(request):
    """Small offline comparison using genuine LUT bytes and measured domains."""
    source_path = Path(request['source']).resolve(strict=True)
    target_path = Path(request['target']).resolve(strict=True)
    source_spec = profile(_json(request['source_profile']))
    target_spec = profile(_json(request['target_profile']))
    if source_spec['reference_space'] != target_spec['reference_space']:
        raise ValueError('Neutral comparison needs matching reference domains')
    source_data, target_data = source_path.read_bytes(), target_path.read_bytes()
    source, target = Lut(source_data, source_spec), Lut(target_data, target_spec)
    rows = []
    # Exact source lattice points avoid attributing sRGB filtering differences
    # to the authored grade. The infinite inverse-tone endpoint is excluded.
    for index in (0, 1, 2, 4, 8, 12, 16, 20, 24, 28, 30):
        coordinate = index / 31
        encoded = (coordinate,) * 3
        scene = _operations(source_spec['input_to_reference'], encoded)
        source_rgb = source.sample(encoded)
        desired = source.reference(encoded)
        target_coordinate = _operations(target_spec['input_to_reference'], scene, inverse=True)
        converted = target.reference(target_coordinate)
        rows.append(
            dict(
                source_neutral_coordinate=coordinate,
                exposed_scene_linear=scene,
                source_encoded_rgb=source_rgb,
                source_post_tone_linear=desired,
                target_post_tone_linear=converted,
                maximum_absolute_error=max(abs(a - b) for a, b in zip(desired, converted)),
            )
        )
    result = dict(
        schema='resource-color-correction-neutral-ramp-v1',
        source=str(source_path),
        source_sha256=_hash(source_data),
        target=str(target_path),
        target_sha256=_hash(target_data),
        samples=rows,
        scope='Offline constant full-weight neutral ramp; no runtime lighting or active-state observation',
    )
    with Path(request['output']).open('x', encoding='utf-8') as output:
        json.dump(result, output, indent=2, allow_nan=False)
    return result


def convert(input_path, source_profile_path, target_profile_path, output, cache_dir=None):
    input_path = Path(input_path).resolve(strict=True)
    source_path, target_path = (Path(v).resolve(strict=True) for v in (source_profile_path, target_profile_path))
    if input_path.stat().st_size > 256 * 1024:
        raise ValueError('Native color-correction LUT exceeds supported 256 KiB bound')
    source_profile, target_profile = profile(_json(source_path)), profile(_json(target_path))
    data = input_path.read_bytes()
    fingerprint = dict(
        conversion_version=VERSION,
        implementation_sha256=_hash(Path(__file__).read_bytes()),
        source_sha256=_hash(data),
        source_profile=source_profile,
        target_profile=target_profile,
    )
    key = _hash(_canonical(fingerprint))
    cache = Path(cache_dir).resolve() if cache_dir else graph.cache_path('color-correction-conversion', fallback=None)
    cached = None
    cache_hit = False
    if cache is not None:
        cache.mkdir(parents=True, exist_ok=True)
        raw_path, meta_path = cache / (key + '.lut'), cache / (key + '.json')
        if raw_path.is_symlink() or meta_path.is_symlink():
            raise ValueError('Color-correction cache entries must not be symbolic links')
        if raw_path.is_file() and meta_path.is_file() and raw_path.stat().st_size <= 256 * 1024:
            metadata = _json(meta_path)
            candidate = raw_path.read_bytes()
            if metadata.get('key') == key and metadata.get('sha256') == _hash(candidate):
                Lut(candidate, target_profile)
                cached = candidate
                cache_hit = True
    if cached is None:
        cached = convert_bytes(data, source_profile, target_profile)
        if cache is not None:
            suffix = '.' + uuid.uuid4().hex + '.tmp'
            temporary = Path(str(raw_path) + suffix)
            temporary.write_bytes(cached)
            rut_scratch.replace(temporary, raw_path)
            temporary = Path(str(meta_path) + suffix)
            temporary.write_bytes(_canonical(dict(key=key, sha256=_hash(cached))))
            rut_scratch.replace(temporary, meta_path)
    out = Path(output).resolve()
    if out.exists() or not out.parent.is_dir():
        raise ValueError('Converted LUT output requires a fresh directory')
    out.mkdir()
    extension = '.raw_hdr' if target_profile['storage']['format'].startswith('raw-hdr33') else '.raw'
    payload = out / ('lookup' + extension)
    payload.write_bytes(cached)
    result = dict(
        schema=SCHEMA,
        conversion_version=VERSION,
        implementation_sha256=fingerprint['implementation_sha256'],
        key=key,
        source=dict(path=str(input_path), bytes=len(data), sha256=_hash(data)),
        source_profile=dict(path=str(source_path), sha256=_hash(source_path.read_bytes()), id=source_profile['id']),
        target_profile=dict(path=str(target_path), sha256=_hash(target_path.read_bytes()), id=target_profile['id']),
        output=dict(path=str(payload), bytes=len(cached), sha256=_hash(cached)),
        cache_hit=cache_hit,
        lut_transformed=cached != data,
        runtime_verified=False,
        reference_space=source_profile['reference_space'],
        source_pipeline_order=source_profile.get('pipeline_order'),
        target_pipeline_order=target_profile.get('pipeline_order'),
        source_weight_space=source_profile.get('weight_space'),
        target_weight_space=target_profile.get('weight_space'),
        intermediate_weights_equivalent=(
            (source_profile.get('weight_space') == target_profile.get('weight_space'))
            if source_profile.get('weight_space') and target_profile.get('weight_space')
            else None
        ),
        target_domain_limits=target_profile.get('domain_limits'),
    )
    (out / 'color-correction-conversion.json').write_text(
        json.dumps(result, separators=(',', ':'), allow_nan=False), encoding='utf-8'
    )
    return result
