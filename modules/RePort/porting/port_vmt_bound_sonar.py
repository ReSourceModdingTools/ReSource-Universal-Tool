"""Explicit render-binding contract for one opaque EntitySonarColor program."""

from copy import deepcopy
from dataclasses import dataclass
import math
import struct

from port_vmt_proxies import _vector, teamless_sonar_color
from port_vmt_visual_math import BASE_SINKS, VisualMath, references

COOKIE = 0x314E4F53  # SON1


def inspect_bound_sonar(parsed, inspect_opaque, *, bound=True):
    original = parsed['proxies']
    if [field['name'] for field in original] != [
        'entitysonarcolor',
        'animatedtexture',
        'texturescroll',
        'gaussiannoise',
        'gaussiannoise',
        'sine',
        'texturescroll',
    ]:
        raise ValueError('Expected the supported opaque sonar and dynamic texture-scroll proxy order.')
    rewritten = deepcopy(parsed)
    values = rewritten['values']
    for field, desired in (
        ('$nodecal', '1'),
        ('$allowoverbright', '1'),
        ('$no_fullbright', '1'),
        ('$allowdiffusemodulation', '0'),
    ):
        # Titanfall 1 declares no diffuse modulation. Only the packet that replaces it needs it off.
        if values.pop(field, None) != desired and (bound or field != '$allowdiffusemodulation'):
            raise ValueError(f'The bound opaque sonar draw requires {field} {desired}.')
    sonar, animation, scroll, low, high, wave, second = (item['values'] for item in rewritten['proxies'])
    if (
        not {'sameteamcolorvar', 'otherteamcolorvar', 'resultvar'} <= sonar.keys()
        or sonar.keys() - {'sameteamcolorvar', 'otherteamcolorvar', 'neutralteamcolorvar', 'resultvar'}
        or sonar['resultvar'].casefold() != '$color2'
        or '$layercolor2' in values
    ):
        raise ValueError('Expected the opaque sonar result to be the live secondary tint.')
    teamless = teamless_sonar_color(sonar, values)
    palettes = {}
    for key, kind in (('sameteamcolorvar', 'same'), ('otherteamcolorvar', 'other'), ('neutralteamcolorvar', 'neutral')):
        if key not in sonar:
            continue
        variable = sonar[key].casefold()
        if variable not in values:
            raise ValueError(f'Undeclared sonar color variable: {variable}')
        palettes[kind] = _vector(values.pop(variable), variable, 3)
        if any(value < 0 for value in palettes[kind]):
            raise ValueError('Expected nonnegative sonar color components.')
    if second.get('texturescrollvar', '').casefold() != '$texture2transform':
        raise ValueError('Expected the live oscillator to scroll the secondary texture.')

    ops = [
        {'name': name, 'values': fields}
        for name, fields in (('gaussiannoise', low), ('gaussiannoise', high), ('sine', wave))
    ]
    scratch = references(ops)
    if any(variable not in values for variable in scratch):
        raise ValueError('Expected all live scroll intermediates to be declared.')
    defaults = {name: [1.0] * len(macros) for name, macros in BASE_SINKS.items()}
    visual = VisualMath(values, defaults, scratch, {})
    for item in ops:
        visual.apply(item['name'], item['values'])
    rate = visual.read(second.get('texturescrollrate', '0'))
    if len(rate) != 1 or type(rate[0]) is not int:
        raise ValueError('The live scroll rate needs one proven scalar output.')
    visual.bind(('BOUND_TEXTURE2_RATE',), rate)
    program = visual.finish()
    for variable in scratch:
        values.pop(variable)
    second['texturescrollrate'] = '1'
    if not bound:
        values.pop('$color2', None)
        values['$layercolor2'] = '[' + ' '.join(map(repr, teamless)) + ']'
    rewritten['proxies'] = [
        {'name': name, 'values': fields}
        for name, fields in (('animatedtexture', animation), ('texturescroll', scroll), ('texturescroll', second))
    ]
    profile = inspect_opaque(rewritten)
    profile['bound_sonar_program'] = program
    if bound:
        profile['bound_sonar_input'] = {
            'stage': 'pixel',
            'ordinary': 'b13',
            'instanced_rows': 't127',
            'row_stride': 16,
            'cookie': COOKIE,
            'palettes': palettes,
            'runtime_bound': False,
        }
        profile['warnings'].append(
            'EntitySonarColor requires a per-view resolved tint packet. An unbound or stale draw is discarded.'
        )
    else:
        profile['warnings'].append(
            'EntitySonarColor: the team is not read at run time; every entity gets the color of one without a team, as gibs are.'
        )
    profile['warnings'].append(
        'GaussianNoise uses seeded temporal GPU noise; the original per-bind random stream is unavailable.'
    )
    return profile


@dataclass
class SonarMaterialState:
    """Resolved shader tint state for one material on the bind thread."""

    colors: dict
    value: tuple = (1.0, 1.0, 1.0)

    def row(self, generation, *, source_team, local_view_team, same_team=None):
        if type(generation) is not int or not 0 < generation <= 0xFFFFFFFF:
            raise ValueError('A nonzero generation is required.')
        if source_team is not None and local_view_team is not None:
            if 'neutral' in self.colors and source_team < 2:
                selected = 'neutral'
            else:
                if type(same_team) is not bool:
                    raise ValueError('Pass the observed same-team predicate for this renderer.')
                selected = 'same' if same_team else 'other'
            self.value = tuple(self.colors[selected])
        if len(self.value) != 3 or not all(math.isfinite(value) and value >= 0 for value in self.value):
            raise ValueError('Invalid resolved sonar tint.')
        return struct.pack('<3fI', *self.value, generation)


def sonar_packet(generation, row=None):
    if type(generation) is not int or not 0 < generation <= 0xFFFFFFFF:
        raise ValueError('A nonzero generation is required.')
    if row is not None and (len(row) != 16 or struct.unpack_from('<I', row, 12)[0] != generation):
        raise ValueError('The ordinary row must belong to this draw generation.')
    return struct.pack('<4I', COOKIE, generation, 0, 0) + (row if row is not None else bytes(16))
