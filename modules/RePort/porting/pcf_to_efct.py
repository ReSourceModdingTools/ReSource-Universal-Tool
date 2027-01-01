"""Bounded PCF2 to S3 EFCT2 effect assembly using shared operator schemas.

Effects are atomic: any unsupported header, operator, or child blocks that whole
effect. Successful effects contain no omitted active operators or source fields.
"""

from pathlib import Path
from collections import Counter
import json
import math
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_job_log  # noqa: E402
from pcf_operator_codecs import compile_operator, value, UnsupportedOperator
from resource_model.identity import asset_guid

GROUPS = ('initializers', 'operators', 'renderers', 'emitters', 'forces', 'constraints')
ROOT_FIELDS = {
    'minimum free particles to aggregate': (2, 'i', 0x10C, 0),
    'fallback max count': (2, 'i', 0xA0, -1),
    'radius': (3, 'f', 0xA4, 5.0),
    'bounding_box_min': (10, '3f', 0x60, (-10.0, -10.0, -10.0)),
    'bounding_box_max': (10, '3f', 0x6C, (10.0, 10.0, 10.0)),
    'normal': (10, '3f', 0xB8, (0.0, 0.0, 1.0)),
    'maximum draw distance': (3, 'f', 0xEC, 100000.0),
    'minimum draw distance': (3, 'f', 0xF0, 0.0),
    'aggregation radius': (3, 'f', 0x108, 0.0),
    'Sort particles': (4, 'B', 0xFC, True),
    'sequence_number': (2, 'i', 0xC8, 0),
    'sequence_number 1': (2, 'i', 0xCC, 0),
    'color HDR scale': (3, 'f', 0xAC, 1.0),
    'minimum sim tick rate': (3, 'f', 0xDC, 0.0),
    'maximum sim tick rate': (3, 'f', 0xD8, 0.0),
    'time to sleep when not drawn': (3, 'f', 0xF8, 8.0),
    'apply draw distance when child': (4, 'B', 0xF4, False),
    'view model effect': (4, 'B', 0xFE, False),
    'cull_radius': (3, 'f', 0x78, 0.0),
    'maximum time step': (3, 'f', 0xD4, 0.1),
    'minimum simulation time step': (3, 'f', 0x110, 0.0),
    'minimum CPU level': (2, 'i', 0x114, 0),
    'minimum GPU level': (2, 'i', 0x118, 0),
    'batch particle systems': (4, 'B', 0xFD, False),
    'screen space effect': (4, 'B', 0xFF, False),
    'check owner dormant': (4, 'B', 0x102, True),
    'group id': (2, 'i', 0xD0, 0),
    'inherit alpha visibility': (4, 'B', 0x129, False),
    'inherit proxy visibility': (4, 'B', 0x12A, False),
    'kill if over-limit': (4, 'B', 0x125, True),
    'random seed override': (2, 'i', 0x12C, 0),
    'maximum portal recursion depth': (2, 'i', 0x104, 8),
    'use height in yaw': (4, 'B', 0x126, False),
    'phase shift - allowed': (4, 'B', 0x127, False),
    'phase shift - only': (4, 'B', 0x128, False),
    'warm-up time': (3, 'f', 0x120, 0.0),
    'draw with screen space': (4, 'B', 0x100, False),
    'draw through leafsystem': (4, 'B', 0x101, True),
}


def compile_header(system, profile):
    attrs = system['attributes']
    header = bytearray.fromhex(profile['headerHex'])
    issues = []
    allowed = {
        *ROOT_FIELDS,
        *GROUPS,
        'children',
        'max_particles',
        'initial_particles',
        'material',
        'fallback replacement definition',
        'cull_replacement_definition',
        'color',
        'rotation',
        'rotation_speed',
        'scripts',
        'scripted',
        'preventNameBasedLookup',
    }
    issues.extend('header/' + key + ': field mapping missing' for key in attrs if key not in allowed)
    maximum = None
    material = 'vgui/white'
    try:
        maximum = value(attrs['max_particles'], 2, 'max_particles') if 'max_particles' in attrs else 1000
        if not 1 <= maximum < 2**31:
            raise ValueError('Particle capacity outside native signed profile')
        if 'initial_particles' in attrs and value(attrs['initial_particles'], 2, 'initial_particles') < 0:
            raise ValueError('Negative legacy initial allocation hint requires normalization')
        if 'material' in attrs:
            if attrs['material']['type'] != 5 or not isinstance(attrs['material']['value'], str):
                raise ValueError('Material string required')
            material = attrs['material']['value']
        if 'fallback replacement definition' in attrs:
            value(attrs['fallback replacement definition'], 5, 'fallback replacement definition')
        if 'cull_replacement_definition' in attrs and value(
            attrs['cull_replacement_definition'], 5, 'cull_replacement_definition'
        ):
            raise ValueError('Nonempty legacy culling replacement requires native mapping')
        for name in ('scripted', 'preventNameBasedLookup'):
            if name in attrs and value(attrs[name], 4, name):
                raise ValueError(name + ' requires additional native integration')
        if attrs.get('scripts', {}).get('value'):
            raise ValueError('Particle script integration is not implemented')
        for name in ('rotation', 'rotation_speed'):
            if name in attrs and value(attrs[name], 3, name) != 0:
                raise ValueError('Nonzero root angle units require native mapping')
    except (ValueError, TypeError) as error:
        issues.append(str(error))
    for key, (kind, fmt, offset, default) in ROOT_FIELDS.items():
        try:
            v = value(attrs[key], kind, key) if key in attrs else default
            struct.pack_into('<' + fmt, header, offset, *(v if kind == 10 else (v,)))
        except (ValueError, TypeError, OverflowError, struct.error) as error:
            issues.append(str(error))
    try:
        color = attrs.get('color', {'type': 8, 'value': [255, 255, 255, 255]})
        if (
            color['type'] != 8
            or not isinstance(color['value'], (list, tuple))
            or len(color['value']) != 4
            or any(type(c) is not int or not 0 <= c <= 255 for c in color['value'])
        ):
            raise ValueError('Packed source color required')
        # Native color is packed RGBA followed by an independent HDR RGB scale.
        # Opacity comes from the fourth color byte, never the float at 0xAC.
        header[0xA8:0xAC] = bytes(color['value'])
    except (ValueError, TypeError, OverflowError) as error:
        issues.append(str(error))
    return header, maximum, material, issues


def compile_children(system, by_id):
    """Resolve PCF child records without executing scripts or following paths."""
    links = []
    issues = []
    for ref in system['attributes'].get('children', {}).get('value', []):
        try:
            child = by_id.get(ref.get('element')) if isinstance(ref, dict) else None
            if not child or child['type'] != 'DmeParticleChild':
                raise ValueError('children: unresolved child record')
            attrs = child['attributes']
            if 'mute' in attrs and value(attrs['mute'], 4, 'child mute'):
                continue
            unknown = set(attrs) - {'child', 'mute', 'delay', 'end cap effect'}
            if unknown:
                raise ValueError('children: unmapped fields ' + ', '.join(sorted(unknown)))
            target_ref = attrs.get('child', {})
            if target_ref.get('type') != 1 or not isinstance(target_ref.get('value'), dict):
                raise ValueError('children: typed child definition reference required')
            target = by_id.get(target_ref['value'].get('element'))
            if not target or target['type'] != 'DmeParticleSystemDefinition':
                raise ValueError('children: unresolved child definition')
            delay = value(attrs['delay'], 3, 'child delay') if 'delay' in attrs else 0.0
            if not math.isfinite(delay) or delay < 0:
                raise ValueError('children: delay must be finite and nonnegative')
            flags = int(value(attrs['end cap effect'], 4, 'child end cap')) if 'end cap effect' in attrs else 0
            links.append({'id': target['id'], 'name': target['name'], 'time': delay, 'flags': flags})
        except (ValueError, TypeError, OverflowError) as error:
            issues.append(str(error))
    return links, issues


def load_root_profile():
    path = Path(__file__).with_name("pcf_schemas") / "s3-neutral-root.json"
    if not path.is_file():
        raise ValueError(f"PCF conversion requires a local S3 root profile for your game build at {path}")
    return json.loads(path.read_text(encoding="utf-8"))


@rut_job_log.tracked('effects', name='namespace', note=lambda r, *a, **k: f"{len(r['effects'])} effects")
def _source_assets(system, by_id):
    """The materials and models that a particle system and its operators name in the PCF, also those of operators that are not converted."""
    found, rows = set(), [system, *(by_id[ref['element']] for group in GROUPS for ref in system['attributes'].get(group, {}).get('value', [])
                                    if isinstance(ref, dict) and ref.get('element') in by_id)]
    for field in (field for row in rows for field in row['attributes'].items()):
        name, value = field[0], field[1].get('value')
        if isinstance(value, str) and (value and name == 'material' or value.casefold().endswith(('.vmt', '.mdl'))):
            found.add(value.replace('\\', '/').casefold())
    return sorted(found)


def convert(document, *, namespace, systems=None, render_routes=None, material_profiles=None):
    if document.get('schema') != 'resource-pcf-interchange-v1':
        raise ValueError('Expected parsed PCF interchange')
    if namespace.startswith(('/', '\\')) or '..' in namespace or ':' in namespace:
        raise ValueError('Safe relative particle namespace required')
    profile = load_root_profile()
    selected = {name.casefold() for name in systems} if systems else None
    effects = []
    blocked = []
    seen = set()
    muted = 0
    rank = Counter()
    nodes = {}
    roots = []
    name_counts = Counter(
        e['name'].casefold()
        for source in document['documents']
        if source.get('passed')
        for e in source['elements']
        if e['type'] == 'DmeParticleSystemDefinition'
    )
    ambiguous = {name for name, n in name_counts.items() if n > 1 and (selected is None or name in selected)}
    if ambiguous:
        raise ValueError('Ambiguous selected particle system name: ' + ', '.join(sorted(ambiguous)))
    for source_index, source in enumerate(document['documents']):
        if not source.get('passed'):
            blocked.append({'source': source['path'], 'features': ['PCF parsing failed']})
            continue
        by_id = {e['id']: e for e in source['elements']}
        for system in source['elements']:
            if system['type'] != 'DmeParticleSystemDefinition':
                continue
            seen.add(system['name'].casefold())
            header, maximum, material, issues = compile_header(system, profile)
            links, child_issues = compile_children(system, by_id)
            issues.extend(child_issues)
            name = namespace.strip('/') + '/' + system['name'] if namespace else system['name']
            if name_counts[system['name'].casefold()] > 1:
                # Child links carry UUID identity. Distinct source children may
                # legitimately share a display name; preserve both definitions
                # under deterministic private names instead of merging payloads.
                name += '_' + system['id'].replace('-', '')
            element = {
                'name': name,
                'id': system['id'],
                'headerHex': header.hex(),
                'maximumParticles': maximum,
                'material': material,
                'fallback': '',
                'children': [],
                'source': {'file': source['sha256'], 'id': system['id'], 'assets': _source_assets(system, by_id)},
            }
            fallback = system['attributes'].get('fallback replacement definition', {}).get('value', '')
            if isinstance(fallback, str) and fallback:
                # The native EFCT writer already owns the replacement-definition
                # string at header+0x80. Keep the source link, scoped consistently
                # with the converted definition registry and dependency inventory.
                element['fallback'] = namespace.strip('/') + '/' + fallback if namespace else fallback
                if name_counts[fallback.casefold()] > 1:
                    issues.append('fallback: ambiguous replacement definition name ' + fallback)
            if 'initial_particles' in system['attributes']:
                # Pinned R2 InitStorage allocates from max_particles
                # (definition+0x1A0), not the legacy allocation hint at +8.
                # Retain this source metadata; never turn it into a fake burst.
                element['legacySourceMetadata'] = {
                    'initial_particles': system['attributes']['initial_particles']['value']
                }
            for group in GROUPS:
                rows = []
                for ref in system['attributes'].get(group, {}).get('value', []):
                    if not isinstance(ref, dict) or ref.get('element') not in by_id:
                        issues.append(group + ': unresolved source reference')
                        continue
                    op = by_id[ref['element']]
                    try:
                        compiled = compile_operator(op, group)
                        if compiled.get('muted'):
                            muted += 1
                        else:
                            rows.append(compiled)
                    except (UnsupportedOperator, ValueError, TypeError, OverflowError) as error:
                        issues.extend(error.features if isinstance(error, UnsupportedOperator) else [str(error)])
                element[group] = rows
            key = (source_index, system['id'])
            nodes[key] = (element, links, issues, source, system)
            if selected is None or system['name'].casefold() in selected:
                roots.append(key)
    # Compile each source system once, then assemble complete dependency graphs.
    # Iterative traversal rejects cycles, visits each definition once (so the
    # graph size bounds the work) and preserves repeated child links.
    for root in roots:
        order = []
        done = set()
        active = set()
        issues = []
        stack = [(root, False)]
        while stack:
            key, leaving = stack.pop()
            if leaving:
                active.remove(key)
                done.add(key)
                continue
            if key in active:
                issues.append('children: cyclic source composition')
                continue
            if key in done:
                continue
            if key not in nodes:
                issues.append('children: definition outside parsed source')
                continue
            element, links, node_issues, source, system = nodes[key]
            issues.extend(node_issues)
            order.append(key)
            active.add(key)
            stack.append((key, True))
            for link in reversed(links):
                stack.append(((key[0], link['id']), False))
        element, _, _, source, system = nodes[root]
        if issues:
            features = list(dict.fromkeys(issues))
            blocked.append({'name': system['name'], 'source': source['path'], 'features': features})
            rank.update(features)
            continue
        indices = {key: i for i, key in enumerate(order)}
        elements = []
        for key in order:
            prototype, links, _, _, _ = nodes[key]
            elements.append(
                {
                    **prototype,
                    'children': [
                        {'time': link['time'], 'flags': link['flags'], 'index': indices[(key[0], link['id'])]}
                        for link in links
                    ],
                }
            )
        effects.append(
            {
                'name': element['name'],
                'guid': hex(asset_guid('effect/' + element['name'] + '.rpak')),
                'elements': elements,
                'sourceName': system['name'],
                'sourceSha256': source['sha256'],
                'rootProfile': profile['profile'],
            }
        )
    if selected and selected - seen:
        raise ValueError('Selected particle system not found: ' + ', '.join(sorted(selected - seen)))
    report = {
        'schema': 'resource-efct-pack-v1',
        'stage': 'pcf-to-efct',
        'passed': not blocked,
        'atomicEffects': True,
        'effects': effects,
        'convertedEffects': len(effects),
        'blockedEffects': blocked,
        'mutedOperators': muted,
        'unsupportedFeatures': [],
        'rankedGaps': [{'feature': name, 'effects': n} for name, n in rank.most_common()],
        'gpuValidated': False,
        'inGameValidated': False,
    }

    if render_routes is not None:
        from particle_render_routes import prepare_world_refraction

        report = prepare_world_refraction(report, render_routes, material_profiles)
    return report
