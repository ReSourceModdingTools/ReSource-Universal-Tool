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
# A flat panel (vgui_layers_ps.hlsl): {variable: (offset in its live values, kind, what the shader calls it)}.
PANEL_SINKS = {
    '$basetexturetransform': (0, 'matrix', 'LIVE_UV0'),
    '$texture2transform': (32, 'matrix', 'LIVE_UV1'),
    '$color': (64, 'vector', 'LIVE_TINT'),
    '$alpha': (76, 'float', 'LIVE_ALPHA'),
    '$frame': (80, 'float', 'LIVE_FRAME0'),
    '$frame2': (84, 'float', 'LIVE_FRAME1'),
}
PANEL_VALUES = 96
# The lit model shader: {variable: (names of the shader constant, kind)}. The offsets are read from the converted shader.
LIT_SINKS = {
    '$color': (('tint', 'c_albedoTint'), 'vector'),
    '$alpha': (('opacity', 'c_opacity'), 'float'),
    '$selfillumtint': (('emissiveTint', 'c_emissiveTint'), 'vector'),
}
# Only numbers that are already there: a chain of these alone has the same result each time.
ARITHMETIC = {'abs', 'add', 'clamp', 'divide', 'equals', 'frac', 'int', 'multiply', 'subtract', 'dummy', 'empty'}
# Season 3 registers it, and it writes nothing: the shader multiplies with the color of the entity instead. So its result is what the
# material declares.
ENTITY_COLOR = 'entityidlightcolor'
# CockpitLights has no result key. It needs these variables and writes the first: how much of its own light the cockpit shows.
COCKPIT_LIGHTS = 'cockpitlights'
COCKPIT_VALUES = {'$selfillum_scale': '1.000000', **{f'$cockpitlight{n}_screenpos': '[0 0]' for n in range(4)}}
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


def _text(values, proxies, kinds):
    """The VMT for the engine. Basic is a shader that every version has; it never draws."""
    used = {name for p in proxies for value in p['values'].values() if (name := _variable(value))}
    shown = {name: values[name] for name in sorted(used) if name in values}
    for name, kind in kinds.items():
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


def plan(parsed, sinks=SINKS, aliases=ALIASES):
    """{inputs, sinks: {variable: [offset, kind]}, text} of a VMT, or None when nothing that the shader shows follows the game."""
    if not (found := inputs(parsed)):
        return None
    values, proxies = parsed['values'], [p for p in parsed['proxies'] if p['name'].casefold() not in TEXTURE_FRAMES]
    shown = {}
    for name in sorted(_written(proxies)):
        target = aliases.get(name, name)
        if target in sinks and (target == name or target not in values):  # a layer color comes before the plain color
            shown[name] = list(sinks[target][:2])
    return {'inputs': found, 'sinks': shown, 'text': _text(values, proxies, {name: kind for name, (_, kind) in shown.items()})} if shown else None


def plan_panel(parsed):
    """The plan of a flat panel. AnimatedTexture with its own rate stays in the shader; a frame that another proxy writes is shown."""
    parsed = {**parsed, 'values': dict(parsed['values'])}
    aliases = {'$color2': '$color'}
    for proxy in parsed['proxies']:
        if proxy['name'].casefold() == 'animatedtexture' and (name := _variable(proxy['values'].get('animatedtextureframenumvar', ''))):
            slot = {'$basetexture': '$frame', '$texture2': '$frame2'}.get(proxy['values'].get('animatedtexturevar', '').casefold())
            if slot:
                aliases[name] = slot
                parsed['values'].setdefault(name, '0')
    live = plan(parsed, PANEL_SINKS, aliases)
    if live:
        live['shown'] = sorted(PANEL_SINKS[aliases.get(name, name)][2] for name in live['sinks'])
    return live


def panel_uber(live, constants, parameters):
    """The constants of a panel: those of its draw state, the live values at rest, the text. Returns (buffer, first live row)."""
    constants = constants.ljust(-(-len(constants) // 16) * 16, b'\0')
    layers = []
    for layer in ('LAYER1', 'LAYER2'):
        def value(field, start, layer=layer):
            return parameters.get(f'{layer}_{field}', start)
        layers.append({'rotation': math.degrees(value('ROTATION', 0)), 'scale': (value('SCALE_U', 1), value('SCALE_V', 1)),
                       'center': (value('CENTER_U', .5), value('CENTER_V', .5)),
                       'translate': (value('TRANSLATE_U', 0), value('TRANSLATE_V', 0))})
    values = struct.pack('<24f', *_rows(layers[0]), *_rows(layers[1]), *parameters.get('tint', (1, 1, 1)), parameters['opacity'], 0, 0, 0, 0)
    start = len(constants)
    sinks = {name: [start + offset, kind] for name, (offset, kind) in live['sinks'].items()}
    return attach(constants + values, {**live, 'sinks': sinks}), start // 16


def plan_lit(parsed, shown):
    """(plan, notes) of a lit model VMT. shown: the variables that its shader reads. A plan has {variable: [constant names, kind]}.

    The lit shaders are the source game's own and have no code for proxies, so the engine runs all of them, also those with the time.
    """
    values, proxies, notes = dict(parsed['values']), [], []
    for proxy in parsed['proxies']:
        name = proxy['name'].casefold()
        if name == ENTITY_COLOR:
            for target in sorted(_written([proxy])):
                kept = '$declared_' + target[1:]
                values[kept] = values.get(target, '[1 1 1]')
                proxies.append({'name': 'Equals', 'values': {'srcvar1': kept, 'resultvar': target}})
        elif name in TEXTURE_FRAMES:
            notes.append(f'The texture frames of {proxy["name"]} are not shown.')
        else:
            proxies.append(proxy)
            if name == COCKPIT_LIGHTS:
                values.update({key: value for key, value in COCKPIT_VALUES.items() if key not in values})
                values.setdefault('$selfillumtint', '[1 1 1]')
                values['$cockpit_light'] = values['$selfillumtint']
                proxies.append({'name': 'Multiply', 'values': {
                    'srcvar1': '$selfillumtint', 'srcvar2': '$selfillum_scale', 'resultvar': '$cockpit_light'}})
    moving = [p for p in proxies if p['name'].casefold() not in ARITHMETIC]
    if not moving:
        return None, notes
    written, sinks = _written(proxies), {}
    for name in sorted(written & (LIT_SINKS.keys() | {'$cockpit_light'})):
        target = '$selfillumtint' if name == '$cockpit_light' else name
        if target in shown and not (name == '$selfillumtint' and '$cockpit_light' in written):
            names, kind = LIT_SINKS[target]
            sinks[name] = [list(names), kind]
    read = {name for p in proxies for key, value in p['values'].items() if not key.startswith('result') and (name := _variable(value))}
    if unused := sorted(written - sinks.keys() - read):
        notes.append('The lit shader has no place for these values of the running game: ' + ', '.join(unused) + ' ('
                     + ', '.join(sorted({p['name'] for p in moving}, key=str.casefold)) + ').')
    elif not sinks:
        notes.append('These material proxies are not run: ' + ', '.join(sorted({p['name'] for p in moving}, key=str.casefold)) + '.')
    if not sinks:
        return None, notes
    text = _text(values, proxies, {name: kind for name, (_, kind) in sinks.items()})
    if COCKPIT_LIGHTS in {p['name'].casefold() for p in proxies}:  # named nowhere in the proxies, and its Init fails without them
        text = text.replace('"Proxies"', ''.join(f'"{k}" "{values[k]}"\n' for k in COCKPIT_VALUES if f'"{k}"' not in text.split('"Proxies"')[0])
                            + '"Proxies"', 1)
    return {'inputs': sorted({p['name'] for p in moving}, key=str.casefold), 'sinks': sinks, 'text': text}, notes


def identity(parsed):
    """What the running game sets in a material of this VMT, for its name; [] for 1 that stays as declared.

    The same VMT without these values is another material, so the 2 may not have 1 name: the game keeps only 1 of them."""
    if not parsed['proxies']:
        return []
    if 'unlit' in parsed['shader'] or parsed['shader'] == 'basic':
        plans = [plan(parsed), plan_panel(parsed)]
    else:
        plans = [plan_lit(parsed, set(LIT_SINKS))[0]]
    return [[live['text'], live['sinks']] for live in plans if live]


def place(live, fields):
    """(plan with the offsets of this shader, variables that it has no constant for). fields: {constant: (offset, bytes)} of b0."""
    sinks, lacking = {}, []
    for name, (names, kind) in live['sinks'].items():
        found = next((fields[field] for field in names if field in fields), None)
        if found and found[1] >= (12 if kind == 'vector' else 4):
            sinks[name] = [found[0], kind]
        else:
            lacking.append(name)
    return ({**live, 'sinks': sinks} if sinks else None), lacking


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
    return attach(values, live)


def attach(values, live):
    """Put the text for the plugin behind the values of a buffer."""
    if len(values) % 16:
        raise ValueError(f'A constant buffer is a multiple of 16 bytes, not {len(values)}.')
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
