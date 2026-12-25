"""Inventory external EFCT dependencies without resolving or executing paths.

Compilation/read-back does not establish dependency completeness. This separate
pass includes element materials, decal materials and model-renderer assets.
Names are normalized for lookup only; the compiled document remains untouched.
"""

from collections import defaultdict
from pathlib import PurePosixPath, PureWindowsPath
from porting_core import material_route_key

# Renderers that carry their own material/model references instead of the element material.
OWN_MATERIAL_RENDERERS = frozenset({'render models', 'render light source', 'emit decal'})


def reference_name(name, kind):
    if kind not in ('material', 'model', 'effect'):
        raise ValueError('Unknown particle dependency kind')
    if not isinstance(name, str) or not name or any(ord(c) < 32 for c in name):
        raise ValueError('Invalid particle asset name')
    name = name.replace('\\', '/')
    if PureWindowsPath(name).drive or name.startswith('/') or any(p in ('.', '..', '') for p in name.split('/')):
        raise ValueError('Particle dependency must be a safe relative asset name')
    if kind == 'material':
        name = material_route_key(name, fold=False)
    else:
        prefix = {'model': 'models/', 'effect': 'effect/'}[kind]
        if name.casefold().startswith(prefix):
            name = name[len(prefix) :]
    if kind == 'model' and name.casefold().startswith('mdl/'):
        name = name[4:]
    allowed = {'material': ('.vmt', '.rpak'), 'model': ('.mdl', '.rmdl'), 'effect': ('.rpak',)}[kind]
    if PurePosixPath(name).suffix.casefold() in allowed:
        name = name[: name.rfind('.')]
    return name.casefold()


def draws_material(element):
    """If any renderer of the element draws with the element's own material."""
    return any(op['name'].casefold() not in OWN_MATERIAL_RENDERERS for op in element.get('renderers', []))


def inventory(document):
    if document.get('schema') != 'resource-efct-pack-v1':
        raise ValueError('Compiled EFCT manifest required')
    effects = document.get('effects')
    if not isinstance(effects, list) or not effects:
        raise ValueError('Compiled EFCT manifest has no effects')
    found = defaultdict(set)
    issues = []
    elements = 0
    unused = []
    for effect in effects:
        for element in effect['elements']:
            elements += 1
            needs_element_material = draws_material(element)
            refs = [('material', element.get('material', ''))] if needs_element_material else []
            if not needs_element_material and element.get('material'):
                unused.append({'effect': effect['name'], 'element': element['name'], 'material': element['material']})
            if element.get('fallback'):
                refs.append(('effect', element['fallback']))
            for op in element.get('renderers', []):
                if op['name'].casefold() == 'render models':
                    payload = bytes.fromhex(op['payloadHex'])
                    if len(payload) != 808:
                        raise ValueError('Invalid model renderer payload')
                    raw = payload[:256]
                    if b'\0' not in raw:
                        raise ValueError('Unterminated particle model name')
                    refs.append(('model', raw.split(b'\0', 1)[0].decode('utf-8')))
                elif op['name'].casefold() == 'emit decal':
                    refs.extend(('material', s['value']) for s in op.get('payloadStrings', []) if s['value'])
            for kind, name in refs:
                if not name:
                    continue
                try:
                    found[kind, reference_name(name, kind)].add(effect['name'])
                except ValueError as error:
                    issues.append({'effect': effect['name'], 'kind': kind, 'name': name, 'error': str(error)})
    rows = [{'kind': kind, 'name': name, 'effects': sorted(owners)} for (kind, name), owners in sorted(found.items())]
    return {
        'schema': 'resource-particle-dependencies-v1',
        'effects': len(effects),
        'elements': elements,
        'dependencies': rows,
        'uniqueDependencies': len(rows),
        'issues': issues,
        'unusedElementMaterialDefaults': unused,
        'passed': not issues,
        'dependenciesResolved': False,
        'inGameValidated': False,
    }
