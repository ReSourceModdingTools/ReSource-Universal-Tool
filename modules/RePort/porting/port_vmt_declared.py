"""An unlit VMT at the values it has while the game writes nothing to it.

Some proxies read the running game: ammo, sights, scripts, a camera. Without a draw binder they have no value, so the
material keeps what its VMT declares, or the value the input has at rest (vmt-recipes.json, engine_inputs). What is left is
written with proxies the converters know. Nothing here runs for a material they already take as it is.
"""

from copy import deepcopy
import math

from port_vmt_visual_math import OPERATORS, VARIABLE
from vmt_recipe_registry import items

SHADERS = {'basic', 'unlittwotexture'}
TRANSFORM = {'translatevar', 'scalevar', 'centervar', 'rotatevar'}
RENDER_TARGET = '_rt_'
UNCONNECTED = 'These inputs of the running game are not connected'


def _name(value):
    """The variable a proxy field names, without a component; None for a number."""
    match = VARIABLE.fullmatch(value.casefold())
    return match and match[1]


def _numbers(values, name, count):
    numbers = [float(x) for x in values[name.casefold()].strip('[]{} ').split()]
    if len(numbers) != count or not all(map(math.isfinite, numbers)):
        raise ValueError('Invalid declared value ' + name)
    return numbers


def _vector(*numbers):
    return '[' + ' '.join(f'{x:.9g}' for x in numbers) + ']'


def digit_frame(value, digit):
    """The cell of 1 digit of a number, as NumericCounterAtlasFrame: cell 0 is empty, then 0 to 9. A leading 0 is not shown."""
    place = 10**digit
    return 0 if digit > 0 and value < place else value // place % 10 + 1


def _atlas(values, fields, digits, tag):
    """TextureAtlas as a transform: a part of the grid at its declared place. Without a frame count it is 1 cell."""
    size, start = _numbers(values, fields['framesize'], 2), _numbers(values, fields['framestart'], 2)
    start = [digits.get(f'{fields["framestart"].casefold()}[{axis}]', x) for axis, x in enumerate(start)]
    count = _numbers(values, fields['framecount'], 2) if 'framecount' in fields else (1, 1)
    if min(size) <= 0:
        raise ValueError('Invalid texture atlas size.')
    values.update({tag + 'scale': _vector(*(n / x for n, x in zip(count, size))), tag + 'center': '[0 0]',
                   tag + 'offset': _vector(*(x / n for x, n in zip(start, size)))})
    return {'name': 'texturetransform', 'values': {'translatevar': tag + 'offset', 'scalevar': tag + 'scale',
                                                   'centervar': tag + 'center', 'resultvar': fields['resultvar']}}


def _scroll(values, fields, tag):
    """TextureScroll with a rate another proxy writes: offset = rate * time along the angle."""
    angle, scale = (values.get(raw.casefold(), raw) for raw in (fields.get('texturescrollangle', '0'), fields.get('texturescale', '1')))
    radians, scale = math.radians(float(angle)), float(scale)
    values.update({tag + 'time': '0', tag + 'way': '0', tag + 'offset': '[0 0]', tag + 'scale': _vector(scale, scale),
                   tag + 'center': '[0 0]'})
    steps = [('currenttime', {'resultvar': tag + 'time'}),
             ('multiply', {'srcvar1': fields['texturescrollrate'], 'srcvar2': tag + 'time', 'resultvar': tag + 'way'})]
    steps += [('multiply', {'srcvar1': tag + 'way', 'srcvar2': f'{turn:.9g}', 'resultvar': f'{tag}offset[{axis}]'})
              for axis, turn in enumerate((math.cos(radians), math.sin(radians)))]
    steps.append(('texturetransform', {'translatevar': tag + 'offset', 'scalevar': tag + 'scale', 'centervar': tag + 'center',
                                       'resultvar': fields['texturescrollvar']}))
    return [{'name': name, 'values': row} for name, row in steps]


def _start_values(values, proxies):
    """Maths that reads a variable before it writes it would need the last draw. It reads the declared value instead."""
    maths = [p['values'] for p in proxies if p['name'].casefold() in OPERATORS]
    pending = {_name(fields.get('resultvar', '')) for fields in maths}
    for fields in maths:
        for key, value in fields.items():
            if key != 'resultvar' and value.casefold() in pending and len(values.get(value.casefold(), '[').split()) == 1:
                fields[key] = values[value.casefold()].strip('[]')
        pending.discard(_name(fields.get('resultvar', '')))


def declared(parsed, panel=False):
    """(material without game inputs, notes), or None when it has another shader. panel: 1 image stays 1 image."""
    if parsed['shader'] not in SHADERS or parsed['other_blocks']:
        return None
    out = deepcopy(parsed)
    values, notes = out['values'], []
    inputs = {name: value for name, value in items('engine_inputs')}
    if values.get('$basetexture', '').casefold().startswith(RENDER_TARGET) and values.get('$texture2'):
        notes.append(f'{values["$basetexture"]} is drawn while the game runs. The material shows its other layer.')
        values['$basetexture'] = values['$texture2']
    dropped, digits, kept = [], {}, []
    for proxy in out['proxies']:
        name, fields = proxy['name'].casefold(), proxy['values']
        if name == 'numericcounteratlasframe':
            count, digit = int(float(values.get(fields['value'].casefold(), '0'))), int(fields['digitindex'])
            digits[fields['resultatlasframeindexvar'].casefold()] = digit_frame(count, digit)
        elif name in inputs:
            dropped.append(proxy['name'])
            target = _name(fields.get('resultvar', ''))
            if target and inputs[name] is not None:
                values[target] = inputs[name]
        else:
            kept.append(proxy)
    written = {_name(p['values'].get('resultvar', '')) for p in kept if p['name'].casefold() in OPERATORS}
    proxies = []
    for at, proxy in enumerate(kept):
        name, fields = proxy['name'].casefold(), proxy['values']
        tag = f'$declared{at}_'
        if name == 'textureatlas':
            proxies.append(_atlas(values, fields, digits, tag))
        elif name == 'texturescroll' and _name(fields.get('texturescrollrate', '1')) in written:
            proxies += _scroll(values, fields, tag)
        else:
            if name == 'texturetransform':
                # A transform reads a variable nobody declares as its neutral value.
                for key in sorted(TRANSFORM & fields.keys()):
                    variable = _name(fields[key])
                    if variable and variable not in values:
                        del fields[key]
                    elif variable and key != 'rotatevar' and len(parts := values[variable].strip('[]{} ').split()) > 2:
                        values[variable] = f'[{parts[0]} {parts[1]}]'  # Texture coordinates have 2 axes.
            proxies.append(proxy)
    _start_values(values, proxies)
    shader = set(items('shader_parameters'))
    while True:  # Maths whose result neither the shader nor another proxy reads.
        read = {_name(v) for p in proxies for k, v in p['values'].items() if k != 'resultvar'}
        live = [p for p in proxies if p['name'].casefold() not in OPERATORS
                or (_name(p['values'].get('resultvar', '')) or '') in shader | read]
        if len(live) == len(proxies):
            break
        proxies = live
    out['proxies'] = proxies
    used = {_name(v) for p in proxies for v in p['values'].values()}
    unread = sorted(k for k in values if k.startswith('$') and k not in used
                    and (k not in shader or k in items('unlit_unread')))
    for key in unread:
        del values[key]
    if values.get('$additive') == '1':
        values['$translucent'] = '1'  # Both blend; only an opaque draw needs the difference.
    if out['shader'] == 'basic' and not panel:
        out.update(shader='unlittwotexture', single_texture=True)
        values['$texture2'] = values['$basetexture']
    if dropped:
        notes.append(f'{UNCONNECTED}, so the material stays as declared: '
                     + ', '.join(sorted(set(dropped))) + '.')
    if unread:
        notes.append('The unlit shader does not read ' + ', '.join(unread) + '.')
    return out, notes
