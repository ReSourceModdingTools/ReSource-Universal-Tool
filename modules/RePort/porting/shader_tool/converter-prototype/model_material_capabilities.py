"""Admit actual compiled model shaders against the measured S3 instance ABI.

This checks executable permutations, not source labels or asset names. It does
not establish pixel equivalence, lighting semantics, or native runtime parity.
World and particle shaders have different geometry contracts and are excluded.
"""

from hashlib import sha256
from pathlib import Path
import threading

from shader_abi import inspect_shader_abi

MODEL_FAMILIES = frozenset(('rgdu', 'rgdp', 'rgdc', 'sknu', 'sknp', 'sknc'))
_CACHE = {}
_LOCK = threading.Lock()


def _resolved(rows):
    result = []
    for index, row in enumerate(rows):
        if row.get('index') != index:
            raise ValueError('Model shader logical permutation indices are not contiguous.')
        if row['kind'] == 'standard':
            abi = row['abi']
        elif row['kind'] == 'reference':
            reference = row['reference']
            if type(reference) is not int or not 0 <= reference < index:
                raise ValueError('Model shader permutation alias must refer backwards.')
            abi = result[reference][1]
        elif row['kind'] == 'null':
            abi = None
        else:
            raise ValueError('Unknown model shader permutation kind.')
        flags = row['input_flags'][0]
        flags = int(flags, 16) if isinstance(flags, str) else flags
        result.append((bool(flags & 0x40), abi, index))
    return result


def _semantic(abi, field, name, index=0, uint=False):
    return any(
        s['semantic'].upper() == name
        and s['index'] == index
        and (s['used_mask'] if field == 'inputs' else s['mask'])
        and (not uint or s['component_type'] == 1)
        for s in abi[field]
    )


def _register(abi, kind, slot):
    return any(r['kind'] == kind and r['first'] <= slot < r['first'] + r['count'] for r in abi['resources'])


def validate_model_shader_abi(report):
    """Return a small capability receipt or refuse an incomplete model program."""
    stages = {s['stage']: _resolved(s['variants']) for s in report['stages']}
    vertex, pixel = stages.get('vertex', []), stages.get('pixel', [])
    ordinary = [a for instance, a, _ in vertex if not instance and a]
    instances = [(a, i) for instance, a, i in vertex if instance and a]
    if not ordinary or not instances:
        raise ValueError('Model shader requires both ordinary and 0x40 instanced vertex permutations.')
    for abi, index in instances:
        if not _semantic(abi, 'inputs', 'COLOR', 1, uint=True):
            raise ValueError(f'Model vertex permutation {index} lacks used uint COLOR1 instance input.')
        if not _register(abi, 5, 61) or _register(abi, 0, 3):
            raise ValueError(f'Model vertex permutation {index} requires structured t61 and must not read ordinary b3.')
    dependent = any(a and not instance and _register(a, 0, 3) for instance, a, _ in pixel)
    instanced_pixels = [(a, i) for instance, a, i in pixel if instance and a]
    if dependent and not instanced_pixels:
        raise ValueError('Model-dependent pixel shader lacks a 0x40 per-instance permutation.')
    for abi, index in instanced_pixels:
        # Model-independent alpha/VSM programs can share bytecode across modes.
        if _register(abi, 0, 3):
            raise ValueError(f'Model pixel permutation {index} still reads ordinary b3.')
        if dependent and (not _semantic(abi, 'inputs', 'SV_INSTANCEID', uint=True) or not _register(abi, 5, 61)):
            raise ValueError(f'Model pixel permutation {index} lacks instance ID / structured t61.')
    if dependent and any(not _semantic(a, 'outputs', 'SV_INSTANCEID', uint=True) for a, _ in instances):
        raise ValueError('Instanced vertex shader does not forward the model-dependent pixel instance ID.')
    return dict(
        schema='resource-model-shader-capabilities-v1',
        shader_sha256=report['source_sha256'],
        ordinary_vertex=True,
        instanced_vertex_permutations=len(instances),
        model_dependent_pixel=dependent,
        instanced_pixel_permutations=len(instanced_pixels),
        runtime_verified=False,
    )


def drawn_by_the_game(material):
    """Whether the game itself pairs this material with its shader set, as its own asset header (version 15, +88) says.

    Season 3 has such programs without a variant for instances: cloak, and ropes, which take every draw from t61.
    """
    header, shader = material.get('nativeHeaderHex'), material.get('shaderSet')
    if material.get('version') != 15 or not header or not shader:
        return False
    try:
        return int.from_bytes(bytes.fromhex(header)[88:96], 'little') == int(str(shader), 16)
    except ValueError:  # the shader set of a made material can be a path
        return False


def validate_model_material_capabilities(material, shader):
    if str(material.get('shaderType', '')).lower() not in MODEL_FAMILIES or drawn_by_the_game(material):
        return None
    shader = Path(shader)
    if not shader.is_file():
        raise ValueError('Model shader capability input must be an existing MSW.')
    digest = sha256(shader.read_bytes()).hexdigest()
    with _LOCK:
        cached = _CACHE.get(digest)
        if cached is not None:
            return dict(cached)
    report = inspect_shader_abi(shader)
    if report['source_sha256'] != digest:
        raise ValueError('Model shader changed while checking compiled capabilities.')
    result = validate_model_shader_abi(report)
    with _LOCK:
        _CACHE[digest] = result
    return dict(result)
