"""Build EFCT editor starter templates (resource-efct-pack-v1 + "template") from templates.spec.json.

Reuses the PCF converter's element-header compiler (pcf_to_efct.compile_header) and operator codec
(pcf_operator_codecs.compile_operator, backed by efct_s3_operator_schemas.json), so no payload hex is
hand-written. Spec field overrides are named like profile fields; their PCF attribute kinds come from
the profile. Every operator/group pair is checked against the native class registry, because the
engine silently drops records whose name is not registered in that group.

Usage: python build_templates.py [--check]   (--check: verify outputs are up to date, write nothing)
"""

import json
import re
import sys
import uuid
from pathlib import Path

HERE = Path(__file__).resolve().parent
PORTING = HERE.parent
sys.path.insert(0, str(PORTING))
from pcf_operator_codecs import SCHEMAS, S3_VARIANTS, COMMON, RENDER_COMMON, compile_operator  # noqa: E402
from pcf_to_efct import GROUPS, ROOT_FIELDS, compile_header  # noqa: E402
from resource_model.identity import asset_guid  # noqa: E402

NAMESPACE = uuid.UUID('6f1c3f0e-4a0b-4c84-9a59-1f6e2d0c7a11')  # stable element/operator ids
REGISTRY = PORTING.parents[2] / 'foundation/core/render/preview/efct_native_class_registry.h'
REGISTRY_GROUPS = {
    'Initializer': 'initializers',
    'Operator': 'operators',
    'Renderer': 'renderers',
    'Emitter': 'emitters',
    'Force': 'forces',
    'Constraint': 'constraints',
}
HEADER_KINDS = {'max_particles': 2, 'material': 5, 'color': 8, **{k: v[0] for k, v in ROOT_FIELDS.items()}}


def registry():
    text = REGISTRY.read_text(encoding='utf-8')
    return {(REGISTRY_GROUPS[g], n) for g, n in re.findall(r'\{G::(\w+),"([^"]+)"\}', text)}


def typed(kind, v, where):
    if kind == 3:
        v = float(v)
    elif kind in (9, 10, 11, 12, 13):
        v = [float(x) for x in v]
    elif kind == 4 and type(v) is not bool:
        raise ValueError(where + ': bool required')
    return {'type': kind, 'value': v}


def profile_key(efct_name, group):
    for key, schema in SCHEMAS.items():
        if schema[0] == efct_name and (key, group) in S3_VARIANTS:
            return key
    raise ValueError(f'{group}/{efct_name}: not in efct_s3_operator_schemas.json for this group')


def build_operator(spec, group, element_id, index, loadable):
    name = spec['op']
    if (group, name) not in loadable:
        raise ValueError(f'{group}/{name}: not registered in the native class registry (dropped at load)')
    key = profile_key(name, group)
    kinds = {f[0]: f[1] for f in S3_VARIANTS[(key, group)][1]}
    kinds.update({k: v[0] for k, v in COMMON.items()})
    if group == 'renderers':
        kinds.update({k: v[0] for k, v in RENDER_COMMON.items()})
    if key == 'emit decal':
        kinds.update({f'material {i}': 5 for i in range(4)})
    if key == 'graph scalar':
        kinds['graph'] = 23
    attributes = {'functionName': {'type': 5, 'value': key}}
    for field, v in spec.get('fields', {}).items():
        if field not in kinds:
            raise ValueError(f'{group}/{name}: unknown field {field!r}')
        attributes[field] = (
            {'type': 23, 'value': v} if kinds[field] == 23 else typed(kinds[field], v, name + '/' + field)
        )
    op_id = uuid.uuid5(NAMESPACE, f'{element_id}/{group}/{index}/{name}')
    compiled = compile_operator({'id': str(op_id), 'attributes': attributes}, group)
    if compiled['name'] != name:
        raise ValueError(f'{group}/{name}: profile resolved to {compiled["name"]}')
    return {
        'name': name,
        'prefixHex': compiled['prefixHex'],
        'payloadHex': compiled['payloadHex'],
        'sourceRelocations': [],
        'payloadStrings': compiled.get('payloadStrings', []),
    }


def build_template(spec, order, root_profile, loadable):
    tid = spec['id']
    effect_name = 'templates/' + tid
    names = [e['name'] for e in spec['elements']]
    if len(set(names)) != len(names):
        raise ValueError(tid + ': duplicate element names')
    elements = []
    for e in spec['elements']:
        attrs = {
            k: typed(HEADER_KINDS[k], v, tid + '/header/' + k) if k in HEADER_KINDS else None
            for k, v in e.get('header', {}).items()
        }
        if None in attrs.values():
            raise ValueError(tid + ': unknown header field')
        header, maximum, material, issues = compile_header({'attributes': attrs}, root_profile)
        if issues:
            raise ValueError(tid + ': ' + '; '.join(issues))
        element_id = uuid.uuid5(NAMESPACE, f'{tid}/{e["name"]}')
        out = {
            'name': effect_name + '/' + e['name'] if len(names) > 1 else effect_name,
            'id': element_id.hex,
            'material': material,
            'fallback': '',
            'maximumParticles': maximum,
            'headerHex': header.hex(),
            'children': [
                {'time': float(c.get('time', 0.0)), 'flags': int(c.get('flags', 0)), 'index': names.index(c['element'])}
                for c in e.get('children', [])
            ],
        }
        for group in GROUPS:
            out[group] = [build_operator(op, group, element_id, i, loadable) for i, op in enumerate(e.get(group, []))]
        elements.append(out)
    if len(elements) > 1:  # root element keeps the bare effect name
        elements[0]['name'] = effect_name
    return {
        'schema': 'resource-efct-pack-v1',
        'source': 'RUT EFCT template',
        'template': {'id': tid, 'title': spec['title'], 'summary': spec['summary'], 'order': order,
                     'description': spec['description']},
        'effects': [
            {'guid': hex(asset_guid('effect/' + effect_name + '.rpak')), 'name': effect_name, 'elements': elements}
        ],
        'unsupportedFeatures': [],
        'inGameValidated': False,
    }


def main(argv):
    check = '--check' in argv
    if not (HERE / 'templates.spec.json').is_file():
        raise SystemExit('Supply your own templates.spec.json in modules/RePort/porting/efct_templates.')
    spec = json.loads((HERE / 'templates.spec.json').read_text(encoding='utf-8'))
    from pcf_to_efct import load_root_profile

    root_profile = load_root_profile()
    loadable = registry()
    stale = []
    for order, t in enumerate(spec['templates']):
        text = json.dumps(build_template(t, order, root_profile, loadable), indent=1) + '\n'
        path = HERE / (t['id'] + '.json')
        if check:
            if not path.exists() or path.read_text(encoding='utf-8') != text:
                stale.append(path.name)
        else:
            path.write_text(text, encoding='utf-8', newline='\n')
    print(
        json.dumps(
            {'templates': len(spec['templates']), 'stale': stale} if check else {'written': len(spec['templates'])}
        )
    )
    return 1 if stale else 0


if __name__ == '__main__':
    try:
        sys.exit(main(sys.argv[1:]))
    except (OSError, ValueError) as exc:
        sys.exit(str(exc))
