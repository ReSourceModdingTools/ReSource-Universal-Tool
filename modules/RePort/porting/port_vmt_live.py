"""Materials whose values the running game sets: their proxies run in Season 3's own proxy code.

A converted material holds its shader constants in a buffer (b0). For a live material that buffer starts with the values that the
proxies write, and ends with a small material text: the variables and proxies of the original VMT, without its textures. The
material plugin gives that text to the engine, lets it run the proxies for each thing it draws, and sends the results to b0.
So a package holds all that is needed, and without the plugin a material shows its values at rest.

Buffer: values, text, tail. Tail (16 bytes): MAGIC, size of the values, size of the text. Text: 1 line for each value
(variable, offset in the buffer, kind), an empty line, the material text.
"""

import math
import re
import struct
import sys
from pathlib import Path

from port_vmt_visual_math import OPERATORS, VARIABLE

PLUGIN_FILE = 'ResourceMaterial.dll'
MAGIC = b'RUTLIVE1'
TAIL = struct.Struct('<8sII')
VALUES = 112  # cbuffer LiveMaterial of vmt-proxy-hologram-ps.hlsl
# What the GPU works out by itself, from the time and from what is declared.
COMPUTED = {*OPERATORS, 'texturescroll', 'texturetransform', 'textureatlas', 'animatedtexture', 'numericcounteratlasframe',
            'tickcounteratlasframes'}
TEXTURE_FRAMES = {'animatedtexture'}  # picks a frame of a texture, which only the real material has
IDENTITY = '[1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1]'
# variable: (offset, kind, shader names it replaces). A matrix is its first 2 rows.
SINKS = {
    '$basetexturetransform': (0, 'matrix', ('LIVE_TRANSFORM1',)),
    '$texture2transform': (32, 'matrix', ('LIVE_TRANSFORM2',)),
    '$layercolor1': (64, 'vector', tuple(f'LAYER1_TINT_{c}' for c in 'RGB')),
    '$layeralpha1': (76, 'float', ('LAYER_ALPHA1',)),
    '$layercolor2': (80, 'vector', tuple(f'LAYER2_TINT_{c}' for c in 'RGB')),
    '$layeralpha2': (92, 'float', ('LAYER_ALPHA2',)),
    '$alpha': (96, 'float', ('GLOBAL_ALPHA',)),
}
ALIASES = {'$color': '$layercolor1', '$color2': '$layercolor2'}
# The engine has the whole transform, also its scrolling and its noise.
NEUTRAL = {'$basetexturetransform': {'PROXY_RATE': 0, 'PROXY_ANGLE': 0, 'PROXY_SCALE': 1},
           '$texture2transform': {'LAYER2_RATE': 0, 'LAYER2_ANGLE': 0, 'LAYER2_SCROLL_SCALE': 1},
           '$layercolor1': {'PROXY_MIN': 1, 'PROXY_MAX': 1}}


def _variable(value):
    match = VARIABLE.fullmatch(value.casefold())
    return match and match[1]


def _written(proxies):
    return {name for proxy in proxies for key, value in proxy['values'].items()
            if (key.startswith('result') or key == 'texturescrollvar') and (name := _variable(value))}


def inputs(parsed):
    """The names of the proxies that read the running game."""
    return sorted({p['name'] for p in parsed['proxies'] if p['name'].casefold() not in COMPUTED}, key=str.casefold)


def _text(values, proxies, sinks):
    """The VMT for the engine. Basic is a shader that every version has; it never draws."""
    used = {name for p in proxies for value in p['values'].values() if (name := _variable(value))}
    shown = {name: values[name] for name in sorted(used) if name in values}
    for name in sinks:
        kind = SINKS[ALIASES.get(name, name)][1]
        if kind == 'matrix':
            shown.setdefault(name, IDENTITY)
        elif kind == 'vector':
            shown.setdefault(name, '[1 1 1]')
        else:  # a whole number would make the variable an integer, and the engine cuts what it writes there
            shown[name] = f'{float(shown.get(name, 1)):.6f}'
    lines = ['"Basic"', '{', *(f'"{key}" "{value}"' for key, value in shown.items()), '"Proxies"', '{']
    for proxy in proxies:
        lines += [f'"{proxy["name"]}"', '{', *(f'"{key}" "{value}"' for key, value in proxy['values'].items()), '}']
    return '\n'.join([*lines, '}', '}']) + '\n'


def plan(parsed):
    """{inputs, sinks: {variable: [offset, kind]}, text} of a VMT, or None when nothing that the shader shows follows the game."""
    if not (found := inputs(parsed)):
        return None
    values, proxies = parsed['values'], [p for p in parsed['proxies'] if p['name'].casefold() not in TEXTURE_FRAMES]
    sinks = {}
    for name in sorted(_written(proxies)):
        target = ALIASES.get(name, name)
        if target in SINKS and (target == name or target not in values):  # a layer color comes before the plain color
            sinks[name] = list(SINKS[target][:2])
    return {'inputs': found, 'sinks': sinks, 'text': _text(values, proxies, sinks)} if sinks else None


def defines(live):
    """The shader text that reads the live values from b0. It comes after all other names."""
    rows = {'RESOURCE_LIVE_MATERIAL': 1}
    for name, (offset, kind) in live['sinks'].items():
        target = ALIASES.get(name, name)
        names = SINKS[target][2]
        rows.update(NEUTRAL.get(target, {}))
        rows.update({macro: 1 if kind == 'matrix' else f'liveValues[{offset // 16}][{offset % 16 // 4 + at}]'
                     for at, macro in enumerate(names)})
    return ''.join(f'#undef {key}\n#define {key} ({value})\n' for key, value in rows.items())


def _rows(layer):
    """The 2 rows of the transform that a layer has at rest: transformLayer of the shader."""
    turn = math.radians(layer['rotation'])
    (across, down), (cx, cy), (tx, ty) = layer['scale'], layer['center'], layer['translate']
    rows = [(math.cos(turn) * across, -math.sin(turn) * down), (math.sin(turn) * across, math.cos(turn) * down)]
    return [x for (a, b), c, t in zip(rows, (cx, cy), (tx, ty)) for x in (a, b, 0.0, c + t - a * cx - b * cy)]


def uber(live, parameters):
    """The b0 buffer: the values at rest, then the text for the plugin."""
    first, second = parameters['layers']
    values = struct.pack('<28f', *_rows(first), *_rows(second), *first['tint'], first['alpha'], *second['tint'], second['alpha'],
                         parameters['global_alpha'], 0, 0, 0)
    lines = ''.join(f'{name} {offset} {kind}\n' for name, (offset, kind) in live['sinks'].items())
    text = (lines + '\n' + live['text']).encode('latin-1')
    size = len(text)
    return values + text.ljust(-(-size // 16) * 16, b'\0') + TAIL.pack(MAGIC, len(values), size)


def read(data):
    """(values, {variable: (offset, kind)}, material text) of a b0 buffer, or None when it is not live."""
    if len(data) < TAIL.size:
        return None
    magic, values, size = TAIL.unpack_from(data, len(data) - TAIL.size)
    if magic != MAGIC or values + size + TAIL.size > len(data):
        return None
    lines, _, text = data[values:values + size].decode('latin-1').partition('\n\n')
    rows = (re.fullmatch(r'(\S+) (\d+) (\S+)', line) for line in lines.splitlines())
    return data[:values], {row[1]: (int(row[2]), row[3]) for row in rows}, text


def packaged(pak):
    """{material: what read() gives} of the live materials of an uncompressed package."""
    if (folder := str(Path(__file__).with_name('shader_tool'))) not in sys.path:
        sys.path.append(folder)
    from rpak_view import RpakView

    view, found = RpakView(pak), {}
    try:
        for asset in view.assets.values():
            if asset['type'] != 'matl' or view.read('i', asset['entry'] + 24)[0] < 0:
                continue
            constants = view.resolve(asset['entry'] + 24, 16)[0]
            size = view.read('I', constants + 8)[0]
            start = view.resolve(constants, size)[0] if size else 0
            if live := read(bytes(view.data[start:start + size])):
                found[view.string(view.asset_header(asset) + 24)] = live
    finally:
        view.close()
    return found
