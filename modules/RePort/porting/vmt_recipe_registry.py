"""VMT recipe registry: recipe selection is data (<RUT>/profiles/porting/vmt-recipes.json).

Predicates read only the parsed VMT (shader, values, proxies, other_blocks) and
the draw context; see the registry's 'meaning' for the predicate vocabulary.
"""

from functools import lru_cache
import json
from pathlib import Path
import struct

REGISTRY_PATH = (Path(__file__).resolve().parents[3] / 'modules/RePort/profiles/porting/vmt-recipes.json')


@lru_cache(maxsize=None)
def registry():
    data = json.loads(REGISTRY_PATH.read_text(encoding='utf-8'))
    if data.get('schema') != 'resource-vmt-recipe-registry-v1':
        raise ValueError('Unknown VMT recipe registry schema')
    return data


def items(name):
    return registry()['lists'][name]['items']


def recipe(name):
    return registry()['recipes'][name]


def _fold(value):
    return value.casefold() if isinstance(value, str) else value


PREDICATE_KEYS = frozenset(
    {
        'all',
        'any',
        'not',
        'shader',
        'shader_in',
        'has',
        'value',
        'equals',
        'casefold_equals',
        'default',
        'proxies_nonempty',
        'any_proxy',
        'all_proxies_named',
        'keys_subset_of',
        'no_other_blocks',
        'context',
        'in',
    }
)


def evaluate(predicate, parsed, context=None):
    context = context or {}
    values = parsed.get('values', {})
    proxies = parsed.get('proxies', [])
    for key in predicate:
        if key not in PREDICATE_KEYS:
            raise ValueError('Unknown VMT recipe predicate: ' + key)
    if 'all' in predicate:
        return all(evaluate(p, parsed, context) for p in predicate['all'])
    if 'any' in predicate:
        return any(evaluate(p, parsed, context) for p in predicate['any'])
    if 'not' in predicate:
        return not evaluate(predicate['not'], parsed, context)
    if 'shader' in predicate:
        return _fold(parsed.get('shader')) == _fold(predicate['shader'])
    if 'shader_in' in predicate:
        return _fold(parsed.get('shader')) in {_fold(s) for s in predicate['shader_in']}
    if 'has' in predicate:
        return predicate['has'] in values
    if 'value' in predicate:
        actual = values.get(predicate['value'], predicate.get('default'))
        if 'casefold_equals' in predicate:
            return isinstance(actual, str) and actual.casefold() == predicate['casefold_equals'].casefold()
        return actual == predicate['equals']
    if 'proxies_nonempty' in predicate:
        return bool(proxies) == predicate['proxies_nonempty']
    if 'any_proxy' in predicate:
        rule = predicate['any_proxy']
        wanted = {row[0] if isinstance(row, list) else row for row in items(rule['in_list'])}
        # KeyValues proxy names and fields are case-insensitive (parse_vmt folds them).
        name, key = _fold(rule['name']), _fold(rule['key'])
        return any(_fold(proxy['name']) == name and proxy['values'].get(key) in wanted for proxy in proxies)
    if 'all_proxies_named' in predicate:
        names = {_fold(n) for n in predicate['all_proxies_named']}
        return all(_fold(proxy['name']) in names for proxy in proxies)
    if 'keys_subset_of' in predicate:
        return set(values) <= set(items(predicate['keys_subset_of']))
    if 'no_other_blocks' in predicate:
        return (not parsed.get('other_blocks')) == predicate['no_other_blocks']
    if 'context' in predicate:
        actual = context.get(predicate['context'])
        return actual in predicate['in'] if 'in' in predicate else actual == predicate['equals']
    raise ValueError('Empty VMT recipe predicate')


def matches(name, parsed, **context):
    return evaluate(recipe(name)['match'], parsed, context)


def engine_texture(reference):
    """The VTF of a texture that the source engine makes itself, or None. The game never reads a file of that name."""
    name = reference.replace('\\', '/').casefold().removesuffix('.vtf')
    color = registry()['engine_textures']['items'].get(name)
    if color is None:
        return None
    size = 4
    header = struct.pack('<4s3I2HI2H4x3f4xfIBiBBH', b'VTF\0', 7, 2, 80, size, size, 0, 1, 0, 1, 1, 1, 1, 0, 1, -1, 0, 0, 1)
    return header.ljust(80, b'\0') + bytes(color) * (size * size)


def runtime_base_texture(parsed):
    """True when a recipe binds $basetexture to an engine-provided (not file) texture."""
    return any(
        row.get('runtime_base_texture') and evaluate(row['match'], parsed) for row in registry()['recipes'].values()
    )
