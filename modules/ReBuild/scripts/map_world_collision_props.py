"""Original source-to-serialized-S3 instance collision provenance join.

This verifies actual sprp bytes and current model providers. Authored analysis
bounds remain explicitly unverified against native EA8 arithmetic; no PHY
hulls are duplicated or invented here.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import struct

from tfc_container import TARGET_FORMAT
from universal_map_tf2_s3_entities import text_budget


@dataclass(frozen=True)
class WorldInstanceBinding:
    source_ordinal: int
    target_ordinal: int
    source_model: str
    target_model: str
    source_model_sha256: str
    provider_sha256: str
    origin: tuple
    angles: tuple
    scale: float
    solid: int
    flags: int
    bounds: tuple
    bounds_policy: str
    native_bounds_verified: bool = False


@dataclass(frozen=True)
class WorldInstanceBindings:
    source_sha256: str
    serialization_sha256: str
    model_bindings_sha256: str
    canonical_payload_sha256: str
    instances: tuple


def _read(path):
    path = Path(path)
    if path.stat().st_size > text_budget():
        raise ValueError('Instance provenance JSON exceeds the available memory')
    data = path.read_bytes()
    value = json.loads(data)
    if not isinstance(value, dict):
        raise ValueError('Instance provenance must be an object')
    return value, hashlib.sha256(data).hexdigest()


def _name(value):
    if not isinstance(value, str) or not value or len(value) > 4096:
        raise ValueError('Invalid native instance model identity')
    return ''.join(chr(ord(c) + 32) if 'A' <= c <= 'Z' else c for c in value).replace('\\', '/')


def _float(value):
    if type(value) not in (int, float) or not math.isfinite(value):
        raise ValueError('Instance transform must be finite numeric data')
    out = struct.unpack('<f', struct.pack('<f', value))[0]
    if out != value:
        raise ValueError('Instance description must retain exact native float32 values')
    return out


def _vector(value):
    if not isinstance(value, (tuple, list)) or len(value) != 3:
        raise ValueError('Instance requires an explicit native float3')
    return tuple(_float(v) for v in value)


def resolve_instance_bindings(
    scene, serialization_path, model_bindings_path, canonical_sprp, *, allow_unverified_bounds=False
):
    description, description_sha = _read(serialization_path)
    providers, providers_sha = _read(model_bindings_path)
    if (
        description.get('schema') != 'resource-static-prop-serialization-v1'
        or description.get('source_sha256') != scene.source_sha256
        or providers.get('source_sha256') != scene.source_sha256
    ):
        raise ValueError('Instance provenance source/profile mismatch')
    if type(canonical_sprp) is not bytes or not 40 <= len(canonical_sprp) <= 0x7FFFFFFF:
        raise ValueError('Canonical sprp byte budget invalid')
    payload_sha = hashlib.sha256(canonical_sprp).hexdigest()
    if payload_sha != description.get('target_sprp_payload_sha256'):
        raise ValueError('Serialized sprp differs from independently described actual payload')
    entries, kind, compressed, version, offset, size = struct.unpack_from('<IIHHII', canonical_sprp)
    if (entries, kind, compressed, version, offset) != (1, 0x73707270, 0, 47, 20) or size != len(canonical_sprp) - 20:
        raise ValueError('Unsupported canonical S3 static-prop directory')
    data = canonical_sprp[20:]
    models = struct.unpack_from('<I', data)[0]
    at = 4 + 128 * models
    if at + 12 > len(data):
        raise ValueError('Canonical static-prop dictionary invalid')
    count, first_transparent, first_alpha = struct.unpack_from('<3I', data, at)
    at += 12
    if count > TARGET_FORMAT['limits']['static_props']['max'] or count * 64 > len(data) - at:
        raise ValueError('Canonical static-prop instance extent invalid')
    rows = description.get('instances')
    if not isinstance(rows, list) or len(rows) != count:
        raise ValueError('Static-prop serialization description inventory mismatch')
    source_rows = {}
    for row in providers.get('static_prop_instances', []):
        index = row.get('source_ordinal')
        if type(index) is not int or index in source_rows:
            raise ValueError('Ambiguous source instance ordinal')
        source_rows[index] = row
    models_by_source = {}
    for row in providers.get('required_models', []):
        key = _name(row.get('model'))
        if key in models_by_source:
            previous = models_by_source[key]

            def identity(value):
                binding = value.get('binding', {})
                return (
                    value.get('status'),
                    value.get('source_sha256'),
                    binding.get('target_sha256'),
                    _name(binding.get('target_model')),
                )

            if identity(previous) != identity(row):
                raise ValueError('Ambiguous source model provider')
        else:
            models_by_source[key] = row
    descriptions = {}
    target_ordinals = set()
    for row in rows:
        ordinal = row.get('target_ordinal')
        source = row.get('source_ordinal')
        if type(ordinal) is not int or not 0 <= ordinal < count or ordinal in target_ordinals:
            raise ValueError('Invalid/repeated actual target sprp ordinal')
        target_ordinals.add(ordinal)
        if source is not None:
            if type(source) is not int or source in descriptions:
                raise ValueError('Duplicate source-to-target sprp mapping')
            descriptions[source] = row
    required = sorted({b.source_index for b in scene.bindings if b.kind == 3})
    output = []
    hashed = {}
    for source in required:
        row = descriptions.get(source)
        original = source_rows.get(source)
        if row is None or original is None:
            raise ValueError('Colliding source instance lacks actual serialized/provider provenance')
        model = _name(row.get('source_model'))
        provider = models_by_source.get(model)
        if _name(original.get('model')) != model or provider is None or provider.get('status') != 'resolved':
            raise ValueError('Physical source instance model provider unresolved')
        binding = provider.get('binding', {})
        expected = binding.get('target_sha256')
        if (
            row.get('source_map_sha256', scene.source_sha256) != scene.source_sha256
            or row.get('source_model_sha256') != provider.get('source_sha256')
            or row.get('provider_sha256') != expected
            or _name(row.get('target_model')) != _name(binding.get('target_model'))
        ):
            raise ValueError('Instance model/source/private-provider binding mismatch')
        file = Path(row.get('provider_file', ''))
        if file not in hashed:
            if not file.is_file() or file.stat().st_size > 0xFFFFFFFF:
                raise ValueError('Native instance model provider byte budget invalid')
            with file.open('rb') as stream:
                model_data = stream.read(548)
                stream.seek(0)
                digest = hashlib.file_digest(stream, 'sha256').hexdigest()
            if (
                digest != expected
                or len(model_data) < 548
                or model_data[:8] != b'IDST\x36\0\0\0'
                or struct.unpack_from('<I', model_data, 80)[0] != file.stat().st_size
            ):
                raise ValueError('Native instance provider hash/header changed')
            hashed[file] = expected
        if hashed[file] != expected:
            raise ValueError('Provider path aliases different physical model identities')
        target = row['target_ordinal']
        raw = at + target * 64
        model_index = struct.unpack_from('<H', data, raw + 28)[0]
        if model_index >= models:
            raise ValueError('Actual instance dictionary identity invalid')
        model_bytes = data[4 + model_index * 128 : 4 + (model_index + 1) * 128]
        end = model_bytes.find(b'\0')
        if end < 0 or model_bytes[:end].decode('utf8') != row['target_model']:
            raise ValueError('Actual sprp model dictionary differs from described target')
        origin = _vector(row.get('origin'))
        angles = _vector(row.get('angles'))
        scale = _float(row.get('scale'))
        if not 0 < scale <= 100000 or max(abs(v) for v in angles) > 1_000_000:
            raise ValueError('Instance transform exceeds bounded native analysis profile')
        solid, flags = struct.unpack_from('<2B', data, raw + 30)
        if (
            row.get('solid') != solid
            or row.get('flags') != flags
            or int(original.get('solid', '-1')) != solid
            or int(original.get('staticpropflags', '-1')) != flags
        ):
            raise ValueError('Source solidity/raw flags were not retained exactly')
        if (
            struct.unpack_from('<3f', data, raw) != origin
            or struct.unpack_from('<3f', data, raw + 12) != angles
            or struct.unpack_from('<f', data, raw + 24)[0] != scale
        ):
            raise ValueError('Actual sprp transform differs from typed description')

        # Recovery KVs use round-trip decimal strings for native float32; their
        # Python float64 intermediate need not compare equal before decoding
        # back to the source storage type.
        def source_float(value):
            value = float(value)
            if not math.isfinite(value):
                raise ValueError('Nonfinite source instance transform')
            return struct.unpack('<f', struct.pack('<f', value))[0]

        original_origin = tuple(source_float(v) for v in original['origin'].split())
        original_angles = tuple(source_float(v) for v in original['angles'].split())
        if original_origin != origin or original_angles != angles or source_float(original['modelscale']) != scale:
            raise ValueError('Source instance transform changed during conversion')
        declared = row.get('analysis_bounds', {})
        low = _vector(declared.get('minimum'))
        high = _vector(declared.get('maximum'))
        if any(a > b for a, b in zip(low, high)):
            raise ValueError('Instance analysis bounds are inverted')
        if not allow_unverified_bounds:
            raise ValueError(
                'Native EA8/query bounds parity remains unverified; explicit analysis-only bounds policy required'
            )
        output.append(
            WorldInstanceBinding(
                source,
                target,
                row['source_model'],
                row['target_model'],
                row['source_model_sha256'],
                expected,
                origin,
                angles,
                scale,
                solid,
                flags,
                tuple(zip(low, high)),
                row.get('bounds_policy', 'authored analysis bounds; native parity unverified'),
            )
        )
    return WorldInstanceBindings(scene.source_sha256, description_sha, providers_sha, payload_sha, tuple(output))
