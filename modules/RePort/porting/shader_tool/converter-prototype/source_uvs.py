"""Where a source surface samples its textures, taken from its own compiled program.

A surface can turn, scroll and warp each texture with other fields, on the mesh or on the screen. The instructions that lead to
a sample are written as HLSL here, so every combination that a shader of the source game uses is kept as it is.
"""

from functools import lru_cache
from pathlib import Path
import re

# The part of the source material that holds what its UVs use: 3 transforms and 2 strengths of a warp.
FIELD_BYTES = 88
TARGET_REGISTER = 25
COMMON = {'c_gameTime': 'time', 'c_rcpRenderTargetSize': 'inverseTargetSize'}
HOOKS = {
    'albedoTexture': 'RESOURCE_ALBEDO_UV',
    'opacityMultiplyTexture': 'RESOURCE_OPACITY_UV',
    'emissiveTexture': 'RESOURCE_EMISSIVE_UV',
    'emissiveMultiplyTexture': 'RESOURCE_EMISSIVE_MULTIPLY_UV',
    'detailTexture': 'RESOURCE_DETAIL_COLOR_UV',
}
WARPS = {'uvDistortionTexture', 'uvDistortion2Texture'}
OPERAND = re.compile(r'(-?)(\|?)([a-z]+)(\d*)(?:\[(\d+)\])?(?:\.([xyzw]+))?(?:\(([^)]*)\))?\|?')
UNKNOWN = None  # a value that no UV can be made of


def _split(text):
    parts, depth, start = [], 0, 0
    for at, char in enumerate(text):
        depth += (char == '(') - (char == ')')
        if char == ',' and not depth:
            parts.append(text[start:at].strip())
            start = at + 1
    return [*parts, text[start:].strip()]


def _binary(sign):
    return lambda a, b: f'({a}{sign}{b})'


OPS = {
    'mov': lambda a: a,
    'add': _binary('+'),
    'mul': _binary('*'),
    'div': _binary('/'),
    'mad': lambda a, b, c: f'({a}*{b}+{c})',
    'min': 'min({},{})'.format,
    'max': 'max({},{})'.format,
    'frc': 'frac({})'.format,
    'rcp': 'rcp({})'.format,
    'sqrt': 'sqrt({})'.format,
    'rsq': 'rsqrt({})'.format,
    'exp': 'exp2({})'.format,
    'log': 'log2({})'.format,
    'round_ni': 'floor({})'.format,
}


def _inputs(text):
    """{register: HLSL of its components}. Only the UV of the mesh and the place on the screen lead to a UV."""
    found = {}
    for name, index, register in re.findall(r'^// (\w+) +(\d+) +[xyzw ]+? +(\d+) +\w+ +\w+', text.partition('Output signature')[0], re.M):
        if (name.upper(), index) == ('TEXCOORD', '0'):
            found[int(register)] = 'input.uv'
        elif name.upper() == 'SV_POSITION':
            found[int(register)] = 'input.position'
    return found


def _common(text):
    """{(register, component): HLSL} of the values of the frame that a UV can use."""
    found = {}
    for size, name, offset in re.findall(r'^// +float(\d?) (\w+); +// Offset: +(\d+)', text, re.M):
        if name in COMMON:
            for at in range(int(size or 1)):
                place = int(offset) // 4 + at
                found[place // 4, place % 4] = COMMON[name] + ('.' + 'xyzw'[at] if size else '')
    return found


def translate(text, slots):
    """{slot: (u, v)} as HLSL, in the order of the samples, or None if a texture is sampled where that cannot be told."""
    inputs, common, registers, result = _inputs(text), _common(text), {}, {}

    def value(operand, component):
        match = OPERAND.fullmatch(operand)
        if not match:
            return UNKNOWN
        minus, absolute, kind, number, index, swizzle, literal = match.groups()
        if kind == 'l':
            numbers = literal.split(',')
            out = numbers[component if len(numbers) > 1 else 0].strip()
        else:
            at = 'xyzw'.index((swizzle or 'xyzw')[component if len(swizzle or 'xyzw') > 1 else 0])
            if kind == 'r':
                out = registers.get((int(number), at), UNKNOWN)
            elif kind == 'v':
                out = f'{inputs[int(number)]}.{"xyzw"[at]}' if int(number) in inputs and at < 2 else UNKNOWN
            elif kind == 'cb' and number == '0' and int(index) * 16 + at * 4 < FIELD_BYTES:
                out = f'sourceUvFields[{index}].{"xyzw"[at]}'
            elif kind == 'cb' and number == '2':
                out = common.get((int(index), at), UNKNOWN)
            else:
                out = UNKNOWN
        if out is UNKNOWN:
            return out
        out = f'abs({out})' if absolute else out
        return f'(-{out})' if minus else out

    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith(('//', 'dcl', 'ps_')):
            continue
        if re.match(r'(if|loop|switch|call|discard)', line):
            break  # what follows does not run for every pixel
        code, _, rest = line.partition(' ')
        name, saturate = code.partition('(')[0].removesuffix('_sat'), '_sat' in code
        operands = _split(rest)
        target = re.fullmatch(r'r(\d+)\.([xyzw]+)', operands[0])
        if not target:
            continue
        register, mask = int(target[1]), ['xyzw'.index(c) for c in target[2]]
        made = dict.fromkeys(mask, UNKNOWN)
        if name.startswith('sample') and (resource := re.fullmatch(r't(\d+)\.([xyzw]+)', operands[2])) and resource[1] in slots:
            slot, uv = resource[1], (value(operands[1], 0), value(operands[1], 1))
            if UNKNOWN in uv or name != 'sample_indexable' or result.setdefault(slot, uv) != uv:
                return None
            made = {c: f'sampled{slot}.{resource[2][c]}' for c in mask}
        elif name in ('dp2', 'dp3', 'dp4'):
            terms = [(value(operands[1], c), value(operands[2], c)) for c in range(int(name[2]))]
            if not any(UNKNOWN in t for t in terms):
                made = dict.fromkeys(mask, '(' + '+'.join(f'{a}*{b}' for a, b in terms) + ')')
        elif name in OPS:
            for c in mask:
                values = [value(o, c) for o in operands[1:]]
                if UNKNOWN not in values:
                    made[c] = OPS[name](*values)
        for c, out in made.items():
            registers[register, c] = f'saturate({out})' if saturate and out is not UNKNOWN else out
        if result.keys() == set(slots):
            return result
    return None


@lru_cache(maxsize=None)
def _programs(path):
    from disassemble_material_shaders import disassemble, embedded_dxbc

    distinct = dict.fromkeys(p['bytecode'] for p in embedded_dxbc(Path(path).read_bytes()) if p['stage'] == 'pixel')
    return tuple(disassemble(code) for code in distinct)


def moved(path, slot):
    """True if the first transform of the source moves this texture, False if it does not, None if that cannot be told."""
    place = next((p for text in _programs(str(path)) if (p := translate(text, {slot}))), None)
    return None if place is None else any(f'sourceUvFields[{row}]' in axis for axis in place[slot] for row in (0, 1))


def _tint_register(text):
    """The place of the color of an entity: (constant buffer, register), or None if the program does not have it."""
    buffer = None
    for line in text.splitlines():
        if found := re.match(r'// cbuffer (\w+)', line):
            buffer = found[1]
        elif found := re.match(r'//\s+float4 diffuseModulation; +// Offset: +(\d+)', line):
            bound = re.search(rf'^// {buffer} +cbuffer +\w+ +\w+ +cb(\d+) ', text, re.M)
            return (bound[1], int(found[1]) // 16) if bound else None
    return None


def entity_tints(text):
    """The slots of the textures whose color the program multiplies by the color of the entity."""
    place = _tint_register(text)
    if place is None:
        return set()
    registers, tinted = {}, set()

    def sources(operand, component):
        """What a component is made of: texture slots, and None for the color of the entity."""
        match = OPERAND.fullmatch(operand)
        if not match:
            return frozenset()
        _, _, kind, number, index, swizzle, _ = match.groups()
        swizzle = swizzle or 'xyzw'
        at = 'xyzw'.index(swizzle[component if len(swizzle) > 1 else 0])
        if kind == 'r':
            return registers.get((int(number), at), frozenset())
        return frozenset([None]) if kind == 'cb' and at < 3 and (number, int(index)) == place else frozenset()

    for line in text.splitlines():
        code, _, rest = line.strip().partition(' ')
        name, operands = code.partition('(')[0].removesuffix('_sat'), _split(rest)
        target = re.fullmatch(r'r(\d+)\.([xyzw]+)', operands[0])
        if not target:
            continue
        made = {}
        for c in map('xyzw'.index, target[2]):
            if name.startswith('sample'):
                resource = re.fullmatch(r't(\d+)\.([xyzw]+)', operands[2])
                # The alpha of a texture is no color: what is multiplied by it does not get a color from it.
                made[c] = frozenset([resource[1]] if resource and resource[2][c] != 'w' else [])
                continue
            values = [sources(o, c) for o in operands[1:]]
            if name in ('mul', 'mad'):
                product = values[0] | values[1]
                if None in product:
                    tinted |= product - {None}
                made[c] = product if name == 'mul' else (product | values[2]) - {None}
            elif name == 'mov':
                made[c] = values[0]
            else:  # a sum of a color with the tint and 1 without it does not have the tint as a whole
                made[c] = frozenset().union(*values) - {None}
        registers.update({(int(target[1]), c): out for c, out in made.items()})
    return tinted


def tinted(path):
    """The slots of the textures that take the color of the entity in a source shader."""
    return set().union(*(entity_tints(text) for text in _programs(str(path))))


def flags(path, roles, registers):
    """The lines that make the target shader sample as the source does, or None if it has a texture without a place for its UV.

    roles: {source slot: texture}. registers: {source slot: slot of the target shader}."""
    if not set(roles.values()) <= HOOKS.keys() | WARPS:
        return None
    places = next((p for text in _programs(str(path)) if (p := translate(text, set(roles)))), None)
    if places is None:
        return None
    lines, code, textures = ['#define RESOURCE_SOURCE_UVS 1'], [], []
    for slot, (u, v) in places.items():
        code.append(f'float2 sourceUv{slot} = float2({u}, {v});')
        if roles[slot] in WARPS:
            textures.append(f'Texture2D<float4> sourceWarp{slot} : register(t{registers[slot]});')
            code.append(f'float4 sampled{slot} = sourceWarp{slot}.Sample(materialSampler, sourceUv{slot});')
        else:
            lines.append(f'#define {HOOKS[roles[slot]]} sourceUv{slot}')
    if any(f'sampled{s}.' in line for s in places if roles[s] not in WARPS for line in code):
        return None  # the UV of a texture depends on what another texture draws
    return '\n'.join([*lines, '#define RESOURCE_SOURCE_UV_TEXTURES ' + ' '.join(textures), '#define RESOURCE_SOURCE_UV_CODE ' + ' '.join(code)]).encode() + b'\n'
