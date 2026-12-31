"""Compile the skinned damage-arrow screen material with resolved callback inputs."""

from copy import deepcopy
import math
import struct

from port_vmt_proxies import inspect_proxies
from vmt_recipe_registry import items as _registry_items, matches as _registry_matches

CONTRACT = 'sknp-damage-arrow-v1'
# entityscript callback -> driven VMT parameter, from the VMT recipe registry.
CALLBACKS = tuple(tuple(row) for row in _registry_items('damage_arrow_callbacks'))
WRITE_ALPHA_AND_TINT = 5


def is_damage_arrow(parsed):
    return _registry_matches('damage-arrow', parsed)


def inspect_damage_arrow(parsed):
    rewritten = deepcopy(parsed)
    values = rewritten['values']
    proxies = rewritten['proxies']
    expected = [
        {'name': 'entityscript', 'values': {'scriptfuncname': function, 'resultvar': target}}
        for function, target in CALLBACKS
    ]
    if proxies[:2] != expected or [proxy['name'] for proxy in proxies[2:]] != ['texturescroll', 'texturetransform']:
        raise ValueError('Expected both damage arrow callbacks followed by the authored secondary transform.')
    if values.pop('$dofenable', None) != '0' or values.get('$translucent') != '1' or values.get('$screenblend') != '1':
        raise ValueError('Damage arrow material requires translucent screen blending with depth of field disabled.')
    if values.get('$screenspacecoordssquare2') != '1' or values.get('$model', '1') != '1':
        raise ValueError('Damage arrow material requires a skinned model and screen-space secondary texture.')
    rewritten['proxies'] = proxies[2:]
    parameters = inspect_proxies(rewritten, draw_family='sknp')
    parameters.update(bound_damage_arrow=True, bound_proxy_writes=WRITE_ALPHA_AND_TINT)
    parameters['proxy_order'] = ['entityscript', 'entityscript'] + parameters['proxy_order']
    parameters['warnings'].append(
        'The opacity and the colour of the damage arrow come from the running game. It is drawn only while the game sends them.'
    )
    binding = {
        'opacity': CALLBACKS[0][0],
        'tint': CALLBACKS[1][0],
        'row': ['float2 reserved', 'float opacity', 'uint writes', 'uint generation', 'float3 tint'],
        'scope': 'Active client indicator draw',
    }
    return parameters, binding


def damage_arrow_row(generation, opacity, tint):
    if type(generation) is not int or not 0 < generation <= 0xFFFFFFFF:
        raise ValueError('A nonzero generation is required.')
    if len(tint) != 3 or not all(math.isfinite(value) and 0 <= value <= 1 for value in (opacity, *tint)):
        raise ValueError('Damage arrow opacity and RGB must be finite values between zero and one.')
    return struct.pack('<3f2I3f', 0, 0, opacity, WRITE_ALPHA_AND_TINT, generation, *tint)
