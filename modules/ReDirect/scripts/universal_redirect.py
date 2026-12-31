"""Scripted sequence / skit creator backend (W sequence ...).

A `*.rutseq.json` project holds actors, timed clip tracks, skit nodes,
triggers and markers. Clip types, entity rules and start modes come from the
data registry universal_redirect_clips.json; engine facts (registered Squirrel
API, native entity classes, code constants) come from the evidence loaded by
universal_redirect_evidence. Export writes generated Squirrel plus an S3
ENTITIES02 script-partition fragment and RUT entity rows; preview-data resolves
per-frame actor transforms and events for the UI viewport, actor models
(actor.model, else game aisettings) and package animation sources.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
import argparse
import copy
import hashlib
import json
import math
import re
import shutil
import sys
from pathlib import Path

import universal_redirect_assets as assets_api
import universal_redirect_evidence as evidence_api
import universal_redirect_managed as managed
import rut_scratch
import universal_mod_files as modfiles
import universal_redirect_catalog as catalog_api

FORMAT = 'rut-sequence-v1'
VERSION = 1
REGISTRY = (Path(__file__).resolve().parents[3] / 'foundation/scripts/universal_redirect_clips.json')
IDENT = re.compile(r'^[A-Za-z_][A-Za-z0-9_]*$')
ID = re.compile(r'^[a-z][a-z0-9_]*$')
PLACEHOLDER = re.compile(r'\{(p:[A-Za-z_]\w*|[A-Za-z_]\w*)\}')
EPS = 1e-9
ENTITY_MODES = ('auto', 'never', 'always')


def load_registry(path=None):
    registry = json.loads(Path(path or REGISTRY).read_text(encoding='utf-8'))
    if registry.get('schema') != 'rut-sequence-registry-v1':
        raise ValueError('Unsupported sequence registry schema')
    return registry


# ---------------------------------------------------------------- project IO


def new_sequence(name='new_sequence', *, fps=30.0, duration=10.0, registry=None):
    if not ID.match(name):
        raise ValueError('Sequence name must match ' + ID.pattern)
    return {
        'format': FORMAT,
        'version': VERSION,
        'name': name,
        'fps': fps,
        'duration': duration,
        'start': {'mode': default_start_mode(registry)},
        'actors': [],
        'skit_nodes': [],
        'triggers': [],
        'markers': [],
        'tracks': [],
    }


def load_sequence(path):
    path = Path(path)
    data = json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(data, dict):
        raise ValueError('Sequence project must be a JSON object')
    return data


def save_sequence(data, path):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')


def digest(data):
    return hashlib.sha256(json.dumps(data, sort_keys=True, separators=(',', ':')).encode()).hexdigest()


# ---------------------------------------------------------------- JSON schema


def default_start_mode(registry):
    """The registry start mode marked default (else the first one that starts the scene by itself)."""
    modes = (registry or {}).get('start_modes', {})
    for key, mode in modes.items():
        if mode.get('default'):
            return key
    for key, mode in modes.items():
        if mode.get('init') and not mode.get('requires'):
            return key
    return next(iter(modes), 'manual')


def _named(props, table):
    """Copy plain label/help from a registry table onto schema properties as title/description."""
    for key, prop in props.items():
        info = table.get(key)
        if not isinstance(info, dict) or not isinstance(prop, dict):
            continue
        prop = props[key] = dict(prop)  # schema pieces (ident, vec) are shared between properties
        if info.get('label'):
            prop['title'] = info['label']
        if info.get('help'):
            prop['description'] = info['help']
        if info.get('advanced'):
            prop['x-advanced'] = True
        if info.get('hidden'):
            prop['x-hidden'] = True
    return props


def json_schema(registry):
    """JSON Schema (draft 2020-12) generated from the registry; clip params per type.
    Plain label/help from the registry become title/description (x-advanced, x-hidden flags)."""
    vec = {'type': 'array', 'items': {'type': 'number'}, 'minItems': 3, 'maxItems': 3}
    scalar = {
        'string': {'type': 'string'},
        'float': {'type': 'number'},
        'int': {'type': 'integer'},
        'bool': {'type': 'boolean'},
        'vector': vec,
        'asset': {'type': 'string'},
        'actor_ref': {'type': 'string'},
        'entity_name': {'type': 'string'},
        'ident': {'type': 'string', 'pattern': IDENT.pattern},
        'const': {'type': 'string', 'pattern': IDENT.pattern},
        'marker_ref': {'type': 'string'},
    }
    ident = {'type': 'string', 'pattern': ID.pattern}
    kv = {'type': 'object', 'additionalProperties': {'type': 'string'}}
    placed = {
        'type': 'object',
        'required': ['id', 'origin'],
        'properties': {'id': ident, 'classname': {'type': 'string'}, 'origin': vec, 'angles': vec, 'keyvalues': kv},
    }
    clip_variants = []
    for name, spec in registry['clip_types'].items():
        props = {}
        for key, param in spec.get('params', {}).items():
            props[key] = dict(scalar[param['type']])
            if 'min' in param:
                props[key]['minimum'] = param['min']
            if 'max' in param:
                props[key]['maximum'] = param['max']
        _named(props, spec.get('params', {}))
        clip_variants.append(
            {
                'if': {'properties': {'type': {'const': name}}},
                **({'title': spec['label']} if spec.get('label') else {}),
                **({'description': spec['help']} if spec.get('help') else {}),
                'then': {
                    'properties': {
                        'params': {
                            'type': 'object',
                            'properties': props,
                            'required': [k for k, p in spec.get('params', {}).items() if p.get('required')],
                        }
                    }
                },
            }
        )
    clip = {
        'type': 'object',
        'required': ['id', 'type', 'start', 'length'],
        'properties': {
            'id': ident,
            'type': {'enum': sorted(registry['clip_types'])},
            'start': {'type': 'number', 'minimum': 0},
            'length': {'type': 'number', 'minimum': 0},
            'params': {'type': 'object'},
            'label': {'type': 'string'},
            'on_event': {'type': 'string', 'minLength': 1},
            'event_actor': {'type': 'string', 'minLength': 1},
        },
        'allOf': clip_variants,
    }
    _named(clip['properties'], registry.get('clip_fields', {}))
    clip['properties']['type']['oneOf'] = [
        {'const': k, 'title': v.get('label', k), 'description': v.get('help', '')}
        for k, v in sorted(registry['clip_types'].items())
    ]
    actor_fields = {k: dict(scalar[v['type']]) for k, v in registry.get('actor_fields', {}).items()}
    _named(actor_fields, registry.get('actor_fields', {}))
    computed = {'classname', 'name', 'origin', 'angles', 'model'}
    actor_fields.update(
        {
            t.strip('{}'): {'type': 'string'}
            for _, t in registry['entities']['actor']['properties']
            if t.strip('{}') not in computed
        }
    )
    for spec in registry.get('actor_lifetime', {}).get('fields', {}).values():
        actor_fields[spec['key']] = dict(scalar[spec['type']], **({'minimum': spec['min']} if 'min' in spec else {}))
        _named({spec['key']: actor_fields[spec['key']]}, {spec['key']: spec})
    texts = {'type': 'array', 'items': {'type': 'string'}}
    actor_fields.update(
        required={'type': 'boolean'},
        sequence_folders=dict(texts),
        fallbacks={
            'type': 'array',
            'items': {
                'type': 'object',
                'required': ['model'],
                'properties': {
                    'classname': {'type': 'string'},
                    'model': {'type': 'string'},
                    'aisettings': {'type': 'string'},
                    'sequence_folders': dict(texts),
                    'sequences': {'type': 'object', 'additionalProperties': {'type': 'string'}},
                },
            },
        },
    )
    extra_fields = registry['managed']['fields']
    _named(actor_fields, extra_fields)
    _named(actor_fields['fallbacks']['items']['properties'], extra_fields)
    _named(clip['properties'], extra_fields)
    out = {
        '$schema': 'https://json-schema.org/draft/2020-12/schema',
        '$id': 'rut-sequence-v1',
        'title': 'RUT scripted sequence project (*.rutseq.json)',
        'type': 'object',
        'required': ['format', 'version', 'name', 'fps', 'duration', 'actors', 'tracks'],
        'properties': {
            'format': {'const': FORMAT},
            'version': {'const': VERSION},
            'name': ident,
            'title': {'type': 'string'},
            'map': {'type': 'string'},
            'map_file': {'type': 'string'},
            'mod': {'type': 'string'},
            'fps': {'type': 'number', 'exclusiveMinimum': 0},
            'duration': {'type': 'number', 'exclusiveMinimum': 0},
            'loop': {'type': 'object', 'properties': {'gap': {'type': 'number', 'minimum': 0}, 'trigger': {'enum': ['automatic', 'button']}}},
            'anchor': {'type': 'string', 'minLength': 1},
            'start': {
                'type': 'object',
                'properties': {
                    'mode': {
                        'enum': sorted(registry['start_modes']),
                        'oneOf': [
                            {'const': k, 'title': v.get('label', k), 'description': v.get('help', '')}
                            for k, v in sorted(registry['start_modes'].items())
                        ],
                    },
                    'trigger': dict(ident),
                },
            },
            'actors': {
                'type': 'array',
                'items': {
                    'type': 'object',
                    'required': ['id', 'classname', 'origin'],
                    'properties': {
                        'id': ident,
                        'classname': {'type': 'string'},
                        'model': {'type': 'string'},
                        'origin': vec,
                        'angles': vec,
                        'keyvalues': kv,
                        'parent': ident,
                        'attachment': {'type': 'string'},
                        **actor_fields,
                        'preview': {
                            'type': 'object',
                            'properties': {
                                'rig_file': {'type': 'string'},
                                'rseq': {'type': 'object', 'additionalProperties': {'type': 'string'}},
                            },
                        },
                    },
                },
            },
            'skit_nodes': {'type': 'array', 'items': placed},
            'triggers': {
                'type': 'array',
                'items': dict(
                    placed,
                    required=['id', 'classname', 'origin'],
                    properties=dict(placed['properties'], once={'type': 'boolean'}),
                ),
            },
            'markers': {
                'type': 'array',
                'items': {
                    'type': 'object',
                    'required': ['id', 'time'],
                    'properties': {'id': ident, 'time': {'type': 'number', 'minimum': 0}, 'label': {'type': 'string'}},
                },
            },
            'tracks': {
                'type': 'array',
                'items': {
                    'type': 'object',
                    'required': ['id', 'clips'],
                    'properties': {
                        'id': ident,
                        'actor': {'type': ['string', 'null']},
                        'label': {'type': 'string'},
                        'muted': {'type': 'boolean'},
                        'clips': {'type': 'array', 'items': clip},
                    },
                },
            },
        },
    }
    props = out['properties']
    for role, key in (('actor', 'actors'), ('skit_node', 'skit_nodes'), ('trigger', 'triggers')):
        extra = {k: dict(scalar[v['type']]) for k, v in registry['entities'].get(role, {}).get('fields', {}).items()}
        props[key]['items'] = dict(props[key]['items'], properties=dict(props[key]['items']['properties'], **_named(extra, registry['entities'][role].get('fields', {}))))
    fields = registry.get('fields', {})
    _named(props, fields)
    _named(props['start']['properties'], fields)
    _named(props, extra_fields)
    _named(props['loop']['properties'], extra_fields)
    for key in ('actors', 'skit_nodes', 'triggers', 'markers', 'tracks'):
        _named(props[key]['items']['properties'], fields)
    _named(props['actors']['items']['properties']['preview']['properties'], fields)
    _named(actor_fields, registry.get('actor_fields', {}))
    return out


# ---------------------------------------------------------------- validation


class Report:
    def __init__(self):
        self.errors, self.warnings, self.unsupported, self.details = [], [], [], []

    @staticmethod
    def _row(code, path, message, fix, detail):
        return {'code': code, 'path': path, 'message': message, 'fix': fix, 'detail': detail}

    def error(self, code, path, message, fix='', detail=''):
        """message and fix are plain text for the Problems list; detail is for the job log only."""
        self.errors.append(self._row(code, path, message, fix, detail))

    def warn(self, code, path, message, fix='', detail=''):
        self.warnings.append(self._row(code, path, message, fix, detail))

    def detail(self, code, path, detail):
        """Technical note for the job log; never shown as a problem."""
        self.details.append({'code': code, 'path': path, 'detail': detail})


def _number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _vector(value):
    return isinstance(value, list) and len(value) == 3 and all(_number(v) for v in value)


def lifetime(actor, registry):
    """(spawn, despawn) seconds of an actor from the registry lifetime fields; despawn None = to the end."""
    fields = registry.get('actor_lifetime', {}).get('fields', {})
    out = []
    for role in ('spawn', 'despawn'):
        spec = fields.get(role)
        value = actor.get(spec['key']) if spec else None
        out.append(float(value) if _number(value) else (spec.get('default') if spec else None))
    return float(out[0] or 0.0), out[1]


def _call_arity(code, api):
    """Argument count of `api( ... )` in a registry template, or None if not called there."""
    match = re.search(r'(?<![\w.])' + re.escape(api) + r'\s*\(|\.' + re.escape(api) + r'\s*\(', code)
    if not match:
        return None
    depth, args, seen = 0, 0, False
    for ch in code[match.end() :]:
        if ch in '(<[':  # calls, vector literals and arrays nest arguments
            depth += 1
        elif ch in '>]':
            depth -= 1
        elif ch == ')':
            if depth == 0:
                return args + 1 if seen else 0
            depth -= 1
        elif ch == ',' and depth == 0:
            args += 1
        elif not ch.isspace():
            seen = True
    return None


def op_support(op, evidence):
    """Verified (True, facts) or (False, reason) for one registry op."""
    if 'unsupported' in op:
        return False, op['unsupported'], []
    facts = []
    for api in op.get('apis', []):
        fact = evidence.api(api)
        facts.append(fact)
        if not fact['verified']:
            return False, api + ': ' + fact['reason'], facts
        arity = _call_arity(op.get('code', ''), api)
        if arity is not None and not evidence.accepts(api, arity):
            return False, f'{api}: template passes {arity} arguments, evidence declares {fact["arities"]}', facts
    return True, None, facts


def registry_support(registry, evidence):
    """Per clip type: supported/partial/unsupported, derived from evidence."""
    lookup_ok, lookup_reason, _ = op_support(registry['lookup'], evidence)
    runtime = registry['runtime_entities']
    runtime_bad = [
        r
        for ok, r, _ in (
            op_support(op, evidence)
            for op in [runtime['create'], runtime['spawn']] + [v for v in runtime['properties'].values() if v]
        )
        if not ok
    ]
    out = {}
    for name, spec in registry['clip_types'].items():
        results = [op_support(op, evidence) for op in spec.get('init', []) + spec.get('ops', [])]
        bad = [reason for ok, reason, _ in results if not ok]
        plain = [
            _unsupported(op, reason, evidence)['message']
            for op, (ok, reason, _) in zip(spec.get('init', []) + spec.get('ops', []), results)
            if not ok
        ]
        unconditional_bad = [
            reason
            for op, (ok, reason, facts) in zip(spec.get('init', []) + spec.get('ops', []), results)
            if 'when' not in op and not ok and not (facts and facts[-1].get('unchecked'))
        ]
        status = 'unsupported' if unconditional_bad else ('partial' if bad else 'supported')
        if spec.get('entity') and spec['entity'] in registry['entities']:
            cls = registry['entities'][spec['entity']].get('classname')
            if cls and not evidence.entity_class(cls):
                status, bad = 'unsupported', bad + [cls + ': class not in native entity catalog']
                plain.append('The game has no object of the kind this step needs.')
        out[name] = {
            'status': status,
            'reasons': sorted(set(plain)),
            'details': bad,
            'apis': sorted({a for op in spec.get('init', []) + spec.get('ops', []) for a in op.get('apis', [])}),
        }
    return {
        'lookup': {'verified': lookup_ok, 'reason': lookup_reason},
        'runtime_entities': {
            'verified': not runtime_bad,
            'reasons': runtime_bad,
            'requires_entity_output': runtime.get('requires_entity_output', []),
        },
        'clip_types': out,
    }


def _display(row, fallback='this item'):
    """The name a person gave something (name/label), else its id in words."""
    if isinstance(row, dict):
        for key in ('name', 'label', 'title'):
            if isinstance(row.get(key), str) and row[key].strip():
                return row[key].strip()
        rid = row.get('id')
        if isinstance(rid, str) and rid:
            return rid.replace('_', ' ')
    return fallback


def _secs(value):
    return f'{float(value):g} s' if _number(value) else '?'


def _param_label(key, spec):
    return (spec or {}).get('label') or key.replace('_', ' ')


def _step(clip, spec):
    label = (clip.get('label') if isinstance(clip, dict) else None) or (spec or {}).get('label') or 'This step'
    start = clip.get('start') if isinstance(clip, dict) else None
    return f'"{label}" at {_secs(start)}' if _number(start) else f'"{label}"'


def _unsupported(op, reason, evidence, **where):
    """Plain report entry for an op that cannot be written into the game script."""
    if 'unsupported' in op:
        message = op['unsupported']
        fix = op.get('fix') or 'Keep it for the preview only, or remove it.'
    else:
        message = 'This does not work in the game yet, so it is left out of the game script.'
        fix = (
            'Keep it for the preview only, or remove it.'
            if getattr(evidence, 'scripts', None)
            else 'Set the game folder in Settings so RUT can check it against the game, or remove it.'
        )
    return dict(where, reason=message, message=message, fix=fix, detail=reason)


def _ids(rows, report, path, seen, what):
    for i, row in enumerate(rows):
        rid = row.get('id') if isinstance(row, dict) else None
        if not isinstance(rid, str) or not ID.match(rid):
            report.error(
                'bad_id',
                f'{path}/{i}/id',
                f'A {what} has no usable name inside the file.',
                'Save the scene again from RUT; if this stays, the file is damaged.',
                f'id {rid!r} must match {ID.pattern}',
            )
            continue
        if rid in seen:
            report.error(
                'duplicate_id',
                f'{path}/{i}/id',
                f'2 things share the name "{_display(row)}".',
                'Rename one of them.',
                'duplicate id ' + rid,
            )
        seen[rid] = path


def _placed(row, report, path, evidence, *, classname=None, category=None, what='object'):
    cls = classname or row.get('classname')
    name = _display(row, 'A ' + what)
    if not isinstance(cls, str) or not cls:
        report.error('missing_classname', path + '/classname', f'{name} has no type.', f'Pick a type for {name}.')
        return None
    facts = evidence.entity_class(cls)
    if not facts:
        report.error(
            'unknown_class',
            path + '/classname',
            f'The game has no object of the type chosen for {name}.',
            f'Pick another type for {name}.',
            cls + ' is not in the native entity catalog',
        )
    elif category and facts.get('category') != category:
        report.error(
            'class_category',
            path + '/classname',
            f'The type chosen for {name} cannot be used as a {what}.',
            f'Pick another type for {name}.',
            f'{cls} is {facts.get("category")}, expected {category}',
        )
    if not _vector(row.get('origin')):
        report.error('bad_vector', path + '/origin', f'The position of {name} needs 3 numbers.', 'Enter X, Y and Z.')
    if 'angles' in row and not _vector(row['angles']):
        report.error(
            'bad_vector', path + '/angles', f'The rotation of {name} needs 3 numbers.', 'Enter pitch, yaw and roll.'
        )
    kv = row.get('keyvalues', {})
    if not isinstance(kv, dict) or not all(isinstance(k, str) and isinstance(v, str) for k, v in kv.items()):
        report.error(
            'bad_keyvalues',
            path + '/keyvalues',
            f'The extra properties of {name} are damaged.',
            'Remove them and add them again.',
        )
    elif kv:
        report.warn(
            'unverified_keyvalues',
            path + '/keyvalues',
            f'Extra properties on {name} are not checked: ' + ', '.join(sorted(kv)) + '.',
            'Make sure the names and values are right; the game ignores ones it does not know.',
        )
    return facts


def _check_param(value, spec, ctx, report, path, evidence, registry, assets, *, label='Value', owner='This step'):
    kind = spec['type']
    ok = {
        'string': lambda v: isinstance(v, str),
        'float': _number,
        'int': lambda v: _number(v) and float(v).is_integer(),
        'bool': lambda v: isinstance(v, bool),
        'vector': _vector,
        'asset': lambda v: isinstance(v, str) and v != '',
        'actor_ref': lambda v: v in ctx['entities'],
        'entity_name': lambda v: v in ctx['entities'],
        'ident': lambda v: isinstance(v, str) and bool(IDENT.match(v)),
        'const': lambda v: isinstance(v, str) and bool(IDENT.match(v)),
        'marker_ref': lambda v: v in ctx['markers'],
    }.get(kind)
    if ok is None:
        report.error(
            'registry_param_type', path, 'Internal error. See the job log.', '', 'registry declares unknown param type ' + kind
        )
        return
    if not ok(value):
        hint = {
            'vector': 'Enter 3 numbers.',
            'float': 'Enter a number.',
            'int': 'Enter a whole number.',
            'bool': 'Turn it on or off.',
            'actor_ref': 'Pick something that is in the scene.',
            'entity_name': 'Pick something that is in the scene.',
            'marker_ref': 'Pick a marker on the timeline.',
            'ident': 'Use letters, digits and _ only, starting with a letter.',
            'const': 'Pick one of the listed options.',
            'asset': 'Pick a file.',
        }.get(kind, 'Enter a value.')
        report.error('bad_param', path, f'{owner}: wrong value for "{label}".', hint, f'expected {kind}')
        return
    for bound, test, word in (('min', lambda v, b: v >= b, 'at least'), ('max', lambda v, b: v <= b, 'at most')):
        if bound in spec and _number(value) and not test(value, spec[bound]):
            report.error(
                'param_range', path, f'{owner}: "{label}" must be {word} {spec[bound]:g}.', f'Enter {word} {spec[bound]:g}.'
            )
    if spec.get('unverified'):
        report.warn('unverified_value', path, f'{owner}: "{label}" is not checked.', spec['unverified'])
    if kind == 'const':
        prefix = spec.get('const_prefix', '')
        if not value.startswith(prefix):
            report.error(
                'const_family', path, f'{owner}: "{label}" is not one of the options.', 'Pick one of the listed options.'
            )
        known = evidence.constant(value)
        if known is None:
            report.warn(
                'unverified_constant',
                path,
                f'{owner}: "{label}" is not checked.',
                'Choose the game constants file in Settings so RUT can check it.',
            )
        elif not known:
            report.error(
                'unknown_constant',
                path,
                f'{owner}: "{label}" is not an option the game knows.',
                'Pick one of the listed options.',
                value + ' is not in the constants evidence',
            )
    if kind == 'ident':
        ctx['mod_functions'].add(value)
    if spec.get('asset_kind'):
        akind = registry['asset_kinds'].get(spec['asset_kind'])
        if akind is None:
            report.error(
                'registry_asset_kind',
                path,
                'Internal error. See the job log.',
                '',
                'registry declares unknown asset kind ' + spec['asset_kind'],
            )
            return
        if akind.get('pattern') and not re.match(akind['pattern'], value):
            report.error(
                'asset_pattern',
                path,
                f'{owner}: "{label}" is not a valid {(akind.get("label") or "game").lower()} file.',
                'Pick the file from the list.',
                f'{spec["asset_kind"]} must match {akind["pattern"]}',
            )
        assets.setdefault(value, {'kind': spec['asset_kind'], 'paths': []})['paths'].append(path)


def mod_id(seq, registry):
    """Mod id of the packaged scene: the project's own `mod`, else the registry prefix + scene name."""
    if isinstance(seq.get('mod'), str) and seq['mod']:
        return seq['mod']
    prefix = registry.get('mod', {}).get('id_prefix', '')
    return prefix + str(seq.get('name', ''))


def follow_settings(clip, spec):
    """The settings of a camera clip that follows something, by role (preview.follow in the registry); None for others."""
    roles = spec.get('preview', {}).get('follow')
    params = clip.get('params') or {}
    return {role: params.get(key, spec['params'][key].get('default')) for role, key in roles.items()} if roles else None


def follow_place(settings, point, yaw):
    """Where a following camera is when it follows this point and yaw (Follow in universal_redirect_managed.py)."""
    turn, back = yaw + settings['angle'], settings['distance']
    pitch = -math.degrees(math.atan2(settings['look_height'] - settings['height'], back))
    origin = [
        point[0] - math.cos(math.radians(turn)) * back,
        point[1] - math.sin(math.radians(turn)) * back,
        point[2] + settings['height'],
    ]
    return {'origin': origin, 'angles': [pitch, turn, 0.0]}


def _timed_clips(seq):
    rows = [
        (c['start'], c['id'], c)
        for t in seq.get('tracks', [])
        if isinstance(t, dict) and not t.get('muted')
        for c in (t.get('clips') if isinstance(t.get('clips'), list) else [])
        if isinstance(c, dict) and _number(c.get('start')) and isinstance(c.get('id'), str)
    ]
    return [row[2] for row in sorted(rows, key=lambda row: (row[0], row[1]))]


def previous_clips(seq, registry):
    """Clip id -> the clip it starts from (by time, all tracks), for types that set entity_from_previous."""
    out, history = {}, []
    for clip in _timed_clips(seq):
        wanted = registry['clip_types'].get(clip.get('type'), {}).get('entity_from_previous')
        if wanted:
            out[clip['id']] = next((c for c in reversed(history) if c.get('type') in wanted), None)
        history.append(clip)
    return out


def _clip_places(seq, registry):
    """Clip id -> {'origin', 'angles'} for clips that own an entity. A clip whose type sets
    entity_from_previous starts where the previous clip of those types (by time, all tracks) put it;
    None when there is no such clip. A camera that follows something starts from its placement."""
    placed = {
        r['id']: r
        for table in ('actors', 'triggers', 'skit_nodes')
        for r in (seq.get(table) if isinstance(seq.get(table), list) else [])
        if isinstance(r, dict) and isinstance(r.get('id'), str)
    }
    previous, out = previous_clips(seq, registry), {}

    def own(clip):
        spec, params = registry['clip_types'].get(clip.get('type'), {}), clip.get('params') or {}
        follow = follow_settings(clip, spec)
        if not follow:
            return {'origin': params.get('origin'), 'angles': params.get('angles', [0, 0, 0])}
        row = placed.get(follow['actor']) if isinstance(follow['actor'], str) else None
        origin, angles = (row or {}).get('origin'), (row or {}).get('angles', [0, 0, 0])
        if not _vector(origin) or not _vector(angles) or not all(_number(v) for k, v in follow.items() if k != 'actor'):
            return {'origin': None, 'angles': [0, 0, 0]}  # reported with the setting that is wrong
        return follow_place(follow, origin, angles[1])

    for clip in _timed_clips(seq):
        if registry['clip_types'].get(clip.get('type'), {}).get('entity'):
            source = previous.get(clip['id'], clip)
            out[clip['id']] = own(source) if source else None
    return out


def _validate_managed(seq, registry, evidence, report, actors):
    """Repeat, anchor, stand-ins and animation events (see universal_redirect_managed)."""
    damaged = ('This scene file is damaged.', 'Open a backup or make a new scene.')
    loop = seq.get('loop')
    if loop is not None and (not isinstance(loop, dict) or not _number(loop.get('gap', 0)) or loop.get('gap', 0) < 0):
        report.error('bad_loop', '/loop', 'The pause between repeats must be 0 seconds or more.', 'Enter a number.', 'loop must be {"gap": seconds}')
    elif loop is not None and loop.get('trigger', 'automatic') not in ('automatic', 'button'):
        report.error('bad_loop_trigger', '/loop/trigger', 'The scene must start by itself or by a button.', 'Choose one of them.', 'loop.trigger must be automatic or button')
    if seq.get('anchor') is not None and (not isinstance(seq['anchor'], str) or not seq['anchor']):
        report.error('bad_anchor', '/anchor', 'The scene has no valid "Placed at" object.', 'Pick an object in the map, or clear it.')
    pattern = registry['asset_kinds']['model'].get('pattern')
    for i, actor in enumerate(seq.get('actors', [])):
        folders = [(f'/actors/{i}', actor.get('sequence_folders', []))]
        rows = actor.get('fallbacks', [])
        if not isinstance(rows, list) or not all(isinstance(r, dict) for r in rows):
            report.error('bad_fallbacks', f'/actors/{i}/fallbacks', *damaged, 'fallbacks must be a list of objects')
            rows = []
        for n, row in enumerate(rows):
            path = f'/actors/{i}/fallbacks/{n}'
            folders.append((path, row.get('sequence_folders', [])))
            if not isinstance(row.get('model'), str) or (pattern and not re.match(pattern, row['model'])):
                report.error('asset_pattern', path + '/model', f'A stand-in for {_display(actor)} has no valid model.', 'Pick the model from the list.')
            swaps = row.get('sequences', {})
            if not isinstance(swaps, dict) or not all(isinstance(v, str) for v in swaps.values()):
                report.error('bad_fallbacks', path + '/sequences', *damaged, 'sequences must map names to names')
        for path, value in folders:
            if not isinstance(value, list) or not all(isinstance(v, str) for v in value):
                report.error('bad_folders', path + '/sequence_folders', *damaged, 'sequence_folders must be a list of text')
    for ti, track in enumerate(seq.get('tracks', [])):
        for ci, clip in enumerate(track.get('clips', []) if isinstance(track, dict) and isinstance(track.get('clips'), list) else []):
            if isinstance(clip, dict) and 'on_event' in clip:
                if not isinstance(clip['on_event'], str) or not clip['on_event'] or clip.get('event_actor', track.get('actor')) not in actors or track.get('actor') not in actors:
                    report.error(
                        'bad_event', f'/tracks/{ti}/clips/{ci}/on_event', 'A step waits for an animation event, but nobody plays the animation.',
                        'Put it on the row of the character that plays the animation.',
                    )
    if not report.errors and managed.asked(seq, registry):
        missing = managed.missing_apis(registry, evidence)
        if missing:
            report.warn(
                'managed_unsupported', '/loop', 'Repeating, looped animations, camera follow, stand-ins, map placement and animation events are left out.',
                'Set the game folder in Settings so RUT can read the game scripts.', 'unverified: ' + ', '.join(missing),
            )


def validate(seq, registry, evidence, *, entity_mode='auto', locator=True, locator_cache=None):
    report = Report()
    for key in ('format', 'version', 'name', 'fps', 'duration', 'actors', 'tracks'):
        if key not in seq:
            report.error(
                'missing_field', '/' + key, 'This scene file is damaged.', 'Open a backup or make a new scene.', key + ' is missing'
            )
    if seq.get('format') != FORMAT or seq.get('version') != VERSION:
        report.error(
            'format',
            '/format',
            'This file was made by a different version of RUT.',
            'Open it in the RUT version that made it, or make a new scene.',
            f'expected format {FORMAT} version {VERSION}',
        )
    known = {
        'format',
        'version',
        'name',
        'title',
        'fps',
        'duration',
        'start',
        'map',
        'mod',
        'actors',
        'skit_nodes',
        'triggers',
        'markers',
        'tracks',
        'notes',
        'loop',
        'anchor',
    }
    for key in sorted(set(seq) - known):
        report.detail('unknown_field', '/' + key, 'ignored field ' + key)
    if not isinstance(seq.get('name'), str) or not ID.match(seq.get('name', '')):
        report.error(
            'bad_name',
            '/name',
            'The scene name cannot be used.',
            'Use lowercase letters, digits and _ only, starting with a letter.',
            'name must match ' + ID.pattern,
        )
    fps, duration = seq.get('fps'), seq.get('duration')
    if not _number(fps) or fps <= 0:
        report.error('bad_fps', '/fps', 'Frames per second must be more than 0.', 'Enter a number such as 30.')
    if not _number(duration) or duration <= 0:
        report.error('bad_duration', '/duration', 'The scene length must be more than 0 seconds.', 'Enter a length.')
        duration = None
    level = seq.get('map')
    if level is not None and (not isinstance(level, str) or (level and not IDENT.match(level))):
        report.error(
            'bad_map', '/map', 'The map name cannot be used.', 'Pick the map from the list, or leave it empty for every map.'
        )
    for key in ('actors', 'skit_nodes', 'triggers', 'markers', 'tracks'):
        if not isinstance(seq.get(key, []), list):
            report.error('bad_list', '/' + key, 'This scene file is damaged.', 'Open a backup or make a new scene.', key + ' must be a list')
            seq = dict(seq, **{key: []})
    seen = {}
    for key, what in (('actors', 'character or object'), ('skit_nodes', 'stand point'), ('triggers', 'zone'), ('markers', 'marker')):
        _ids(seq.get(key, []), report, '/' + key, seen, what)
    ents = registry['entities']
    category_names = {k: v.get('label', k) for k, v in registry.get('categories', {}).get('map', {}).items()}
    actors, categories = {}, {}
    names = {}
    for row in seq.get('actors', []) + seq.get('triggers', []) + seq.get('skit_nodes', []):
        if isinstance(row, dict) and isinstance(row.get('id'), str):
            names[row['id']] = _display(row)
    for i, actor in enumerate(seq.get('actors', [])):
        path = f'/actors/{i}'
        who = _display(actor, 'A character')
        facts = _placed(
            actor, report, path, evidence, category=ents['actor'].get('category'), what='character or object'
        )
        if isinstance(actor.get('id'), str):
            actors[actor['id']] = actor
            categories[actor['id']] = facts.get('category') if facts else None
        if 'model' in actor:
            akind = registry['asset_kinds']['model']
            if not isinstance(actor['model'], str) or (
                akind.get('pattern') and not re.match(akind['pattern'], actor['model'])
            ):
                report.error(
                    'asset_pattern',
                    path + '/model',
                    f'The model of {who} is not a valid model file.',
                    'Pick the model from the list.',
                    'model must match ' + str(akind.get('pattern')),
                )
        for field, spec in registry.get('actor_fields', {}).items():
            if field in actor:
                _check_param(
                    actor[field],
                    spec,
                    {'entities': {}, 'markers': {}, 'mod_functions': set()},
                    report,
                    f'{path}/{field}',
                    evidence,
                    registry,
                    {},
                    label=_param_label(field, spec),
                    owner=who,
                )
        chain, step = {actor.get('id')}, actor.get('parent')
        parents = {a.get('id'): a.get('parent') for a in seq.get('actors', [])}
        if step is not None and step not in parents:
            report.error(
                'unknown_parent',
                f'{path}/parent',
                f'{who} is attached to something that is no longer in the scene.',
                f'Pick what {who} is attached to again, or detach it.',
                'no actor ' + str(step),
            )
        while step is not None and step in parents:
            if step in chain:
                report.error(
                    'parent_cycle',
                    f'{path}/parent',
                    f'{who} is attached in a loop (A holds B, B holds A).',
                    'Detach one of them.',
                )
                break
            chain.add(step)
            step = parents[step]
        life = registry.get('actor_lifetime', {})
        for spec in life.get('fields', {}).values():
            if spec['key'] in actor:
                _check_param(
                    actor[spec['key']],
                    spec,
                    {'entities': {}, 'markers': {}, 'mod_functions': set()},
                    report,
                    f'{path}/{spec["key"]}',
                    evidence,
                    registry,
                    {},
                    label=_param_label(spec['key'], spec),
                    owner=who,
                )
        spawn, despawn = lifetime(actor, registry)
        if despawn is not None and despawn <= spawn + EPS:
            report.error(
                'lifetime_order',
                path,
                f'{who} disappears at {_secs(despawn)}, before it appears at {_secs(spawn)}.',
                'Make it disappear later than it appears.',
            )
        for value, word in ((spawn, 'appears'), (despawn, 'disappears')):
            if value is not None and duration and value > duration + EPS:
                report.error(
                    'lifetime_past_end',
                    path,
                    f'{who} {word} at {_secs(value)}, after the scene ends at {_secs(duration)}.',
                    'Move that time inside the scene, or make the scene longer.',
                )
        if despawn is not None or spawn > EPS:
            ops = life.get('despawn', []) if despawn is not None else []
            for op in ops:
                ok, reason, _ = op_support(op, evidence)
                if not ok:
                    entry = _unsupported(op, reason, evidence, actor=actor.get('id'), field='despawn')
                    report.unsupported.append(entry)
                    report.warn('unsupported_op', path, f'{who} disappearing: ' + entry['message'], entry['fix'], reason)
    for i, node in enumerate(seq.get('skit_nodes', [])):
        _placed(node, report, f'/skit_nodes/{i}', evidence, classname=ents['skit_node']['classname'], what='stand point')
    triggers = {}
    for i, trig in enumerate(seq.get('triggers', [])):
        _placed(trig, report, f'/triggers/{i}', evidence, category=ents['trigger'].get('category'), what='zone')
        triggers[trig.get('id')] = trig
    for role, key, what in (('actor', 'actors', 'character or object'), ('skit_node', 'skit_nodes', 'stand point'), ('trigger', 'triggers', 'zone')):
        rule = ents.get(role, {})
        for i, row in enumerate(seq.get(key, [])):
            if not isinstance(row, dict):
                continue
            used = {k for k in rule.get('fields', {}) if k in row}
            for field in sorted(used):
                spec = rule['fields'][field]
                _check_param(
                    row[field],
                    spec,
                    {'entities': {}, 'markers': {}, 'mod_functions': set()},
                    report,
                    f'/{key}/{i}/{field}',
                    evidence,
                    registry,
                    {},
                    label=_param_label(field, spec),
                    owner=_display(row, 'A ' + what),
                )
            for op in rule.get('setup', []):
                if ('when' in op and op['when'] not in used) or not all(k in used for k in op.get('needs', [])):
                    continue
                ok, reason, _ = op_support(op, evidence)
                if not ok:
                    entry = _unsupported(op, reason, evidence, **{role: row.get('id')})
                    report.unsupported.append(entry)
                    report.warn('unsupported_op', f'/{key}/{i}', f'{_display(row)}: ' + entry['message'], entry['fix'], reason)
    markers = {}
    for i, marker in enumerate(seq.get('markers', [])):
        if not _number(marker.get('time')) or marker['time'] < 0 or (duration and marker['time'] > duration + EPS):
            report.error(
                'marker_time',
                f'/markers/{i}/time',
                f'Marker "{_display(marker)}" is outside the scene.',
                'Move it between the start and the end.',
            )
        markers[marker.get('id')] = marker
    start = seq.get('start', {'mode': 'manual'})
    mode = registry['start_modes'].get(start.get('mode'))
    if mode is None:
        report.error(
            'start_mode', '/start/mode', 'The scene has no valid "Starts" option.', 'Pick when the scene starts.', 'unknown start mode'
        )
    elif mode.get('requires') == 'trigger' and start.get('trigger') not in triggers:
        report.error(
            'start_trigger',
            '/start/trigger',
            'The scene starts from a zone, but no zone is chosen.',
            'Pick a zone, or add one to the scene.',
        )
    _validate_managed(seq, registry, evidence, report, actors)
    ctx = {
        'entities': {
            **{k: 1 for k in actors},
            **{k: 1 for k in triggers},
            **{n.get('id'): 1 for n in seq.get('skit_nodes', [])},
        },
        'markers': markers,
        'mod_functions': set(),
    }
    assets = {}
    for aid, actor in actors.items():
        if isinstance(actor.get('model'), str):
            assets.setdefault(actor['model'], {'kind': 'model', 'paths': []})['paths'].append(f'/actors/{aid}/model')
        for n, row in enumerate(actor.get('fallbacks', []) if isinstance(actor.get('fallbacks'), list) else []):
            if isinstance(row, dict) and isinstance(row.get('model'), str):
                assets.setdefault(row['model'], {'kind': 'model', 'paths': []})['paths'].append(f'/actors/{aid}/fallbacks/{n}/model')
    places = _clip_places(seq, registry)
    track_ids, clip_ids, used_apis = set(), set(seen), set()
    state_steps = []
    for ti, track in enumerate(seq.get('tracks', [])):
        tpath = f'/tracks/{ti}'
        if not isinstance(track, dict):
            report.error('bad_track', tpath, 'This scene file is damaged.', 'Open a backup or make a new scene.', 'track must be an object')
            continue
        tid = track.get('id')
        if not isinstance(tid, str) or not ID.match(tid) or tid in track_ids:
            report.error(
                'bad_id', tpath + '/id', 'This scene file is damaged.', 'Save the scene again from RUT.', 'track id missing, invalid or duplicate'
            )
        track_ids.add(tid)
        actor_id = track.get('actor')
        if actor_id is not None and actor_id not in actors:
            report.error(
                'unknown_actor',
                tpath + '/actor',
                'A timeline row belongs to something that is no longer in the scene.',
                'Delete the row, or add the character again.',
                'no actor ' + str(actor_id),
            )
        clips = track.get('clips', [])
        if not isinstance(clips, list):
            report.error('bad_list', tpath + '/clips', 'This scene file is damaged.', 'Open a backup or make a new scene.', 'clips must be a list')
            continue
        who = names.get(actor_id, 'the scene')
        ordered = []
        for ci, clip in enumerate(clips):
            cpath = f'{tpath}/clips/{ci}'
            cid = clip.get('id') if isinstance(clip, dict) else None
            spec = registry['clip_types'].get(clip.get('type')) if isinstance(clip, dict) else None
            if not isinstance(cid, str) or not ID.match(cid) or cid in clip_ids:
                report.error(
                    'bad_id',
                    cpath + '/id',
                    f'2 steps on the timeline of {who} share a name inside the file.',
                    'Delete one and add it again.',
                    'clip id missing, invalid or duplicate (clip ids share the actor/node/trigger/marker namespace)',
                )
            clip_ids.add(cid)
            if spec is None:
                report.error(
                    'unknown_clip_type',
                    cpath + '/type',
                    f'A step on the timeline of {who} is of a kind this RUT version does not know.',
                    'Delete it, or open the scene in the RUT version that made it.',
                    'unknown clip type ' + str(clip.get('type') if isinstance(clip, dict) else None),
                )
                continue
            what = _step(clip, spec)
            st, ln = clip.get('start'), clip.get('length')
            if not _number(st) or st < 0 or not _number(ln) or ln < 0:
                report.error('clip_time', cpath, f'{what} has no valid start or length.', 'Drag it on the timeline to fix it.')
                continue
            if duration and st + ln > duration + EPS:
                report.error(
                    'clip_past_end',
                    cpath,
                    f'{what} ends at {_secs(st + ln)}, after the scene ends at {_secs(duration)}.',
                    'Move or shorten it, or make the scene longer.',
                )
            ordered.append((st, ln, cid, cpath, what))
            if actor_id in actors:
                spawn, despawn = lifetime(actors[actor_id], registry)
                if st < spawn - EPS:
                    report.error(
                        'clip_before_spawn',
                        cpath,
                        f'{what} starts before {who} appears at {_secs(spawn)}.',
                        f'Move it later, or make {who} appear earlier.',
                    )
                if despawn is not None and st + ln > despawn + EPS:
                    report.error(
                        'clip_after_despawn',
                        cpath,
                        f'{what} ends after {who} disappears at {_secs(despawn)}.',
                        f'Move or shorten it, or make {who} disappear later.',
                    )
                if despawn is not None and spec.get('ends_lifetime'):
                    report.error(
                        'destroyed_before_despawn',
                        cpath,
                        f'{what} removes {who}, who also has a time to disappear.',
                        'Keep only one of the two.',
                    )
            receiver = spec.get('receiver', 'any')
            if receiver == 'actor' and actor_id is None:
                report.error(
                    'needs_actor',
                    cpath,
                    f'{what} needs a character or object to act on.',
                    'Move it to the timeline row of a character or object.',
                )
            if receiver == 'world' and actor_id is not None:
                report.error(
                    'needs_world', cpath, f'{what} belongs to the whole scene, not to {who}.', 'Move it to the scene row.'
                )
            if (
                spec.get('actor_categories')
                and actor_id in categories
                and categories[actor_id] not in spec['actor_categories']
            ):
                report.error(
                    'actor_category',
                    cpath,
                    f'{what} only works on '
                    + ' or '.join(category_names.get(c, c).lower() for c in spec['actor_categories'])
                    + '.',
                    f'Remove it from {who}, or put it on one that can do it.',
                    f'actor category {categories[actor_id]}',
                )
            params = clip.get('params', {})
            if not isinstance(params, dict):
                report.error('bad_params', cpath + '/params', f'The settings of {what} are damaged.', 'Delete the step and add it again.')
                continue
            for key in sorted(set(params) - set(spec.get('params', {}))):
                report.detail('unknown_param', f'{cpath}/params/{key}', f'{key} is not a parameter of {clip["type"]}')
            for key, pspec in spec.get('params', {}).items():
                label = _param_label(key, pspec)
                if key in params:
                    _check_param(
                        params[key], pspec, ctx, report, f'{cpath}/params/{key}', evidence, registry, assets, label=label, owner=what
                    )
                    if pspec.get('not_self') and actor_id and params[key] == actor_id:
                        report.error(
                            'self_ref', f'{cpath}/params/{key}', f'{what}: "{label}" cannot be {who} itself.', 'Pick something else.'
                        )
                    if pspec['type'] in ('actor_ref', 'entity_name') and params[key] in actors:
                        spawn, despawn = lifetime(actors[params[key]], registry)
                        if st < spawn - EPS or (despawn is not None and st > despawn - EPS):
                            other = names.get(params[key], params[key])
                            report.warn(
                                'ref_outside_lifetime',
                                f'{cpath}/params/{key}',
                                f'{what} uses {other}, who is not in the scene at that time.',
                                f'Move the step to when {other} is there, or change when {other} appears.',
                            )
                elif pspec.get('required'):
                    report.error('missing_param', f'{cpath}/params/{key}', f'{what} needs "{label}".', f'Fill in "{label}".')
            if spec.get('entity') and cid in places and places[cid] is None:
                firsts = ' or '.join(
                    '"' + registry['clip_types'][t].get('label', t) + '"'
                    for t in spec['entity_from_previous']
                    if t in registry['clip_types'] and not registry['clip_types'][t].get('entity_from_previous')
                )
                report.error(
                    'no_previous_entity',
                    cpath,
                    f'{what} has nowhere to start from.',
                    f'Add {firsts or "a starting step"} before it.',
                )
            for rule in spec.get('constraints', []):
                if rule['kind'] == 'sum_le_length':
                    total = sum(
                        params.get(k, spec['params'][k].get('default', 0))
                        for k in rule['params']
                        if _number(params.get(k, spec['params'][k].get('default', 0)))
                    )
                    if total > ln + EPS:
                        parts = ' and '.join('"' + _param_label(k, spec['params'][k]) + '"' for k in rule['params'])
                        report.error('constraint', cpath, f'{what}: {parts} together are longer than the step.', 'Shorten them or make the step longer.')
                elif rule['kind'] == 'start_equals_marker':
                    marker = markers.get(params.get(rule['param']))
                    if marker and _number(marker.get('time')) and abs(marker['time'] - st) > EPS:
                        report.error(
                            'constraint',
                            cpath,
                            f'{what} must start at its marker ({_secs(marker["time"])}).',
                            'Move it onto the marker.',
                        )
                else:
                    report.error('registry_constraint', cpath, 'Internal error. See the job log.', '', 'unknown constraint ' + rule['kind'])
            for op in spec.get('init', []) + spec.get('ops', []):
                if 'when' in op and op['when'] not in params:
                    continue
                ok, reason, facts = op_support(op, evidence)
                used_apis.update(op.get('apis', []))
                if not ok:
                    entry = _unsupported(op, reason, evidence, clip=cid, type=clip['type'], path=cpath)
                    report.unsupported.append(entry)
                    report.warn('unsupported_op', cpath, f'{what}: ' + entry['message'], entry['fix'], reason)
            if not track.get('muted'):
                for key, change in (('sets_state', 'set'), ('clears_state', 'clear')):
                    if spec.get(key):
                        state_steps.append((st + (ln if change == 'clear' else 0), change, spec[key], clip, spec, cpath))
        if track.get('muted'):
            report.warn(
                'muted_track',
                tpath,
                f'The timeline row of {who} is muted, so it is left out of the game.',
                'Unmute it if it should play.',
            )
        ordered.sort()
        for (a, al, aid, _, awhat), (b, _, bid, bpath, bwhat) in zip(ordered, ordered[1:]):
            if b < a + al - EPS:
                report.error(
                    'clip_overlap',
                    bpath,
                    f'{bwhat} starts before {awhat} ends.',
                    'Steps on one row play one after another: move it later, or put it on another row.',
                )
    # A step that changes what players see (for example the camera) must be undone before the end.
    last = {}
    for when, change, state, clip, spec, cpath in sorted(state_steps, key=lambda r: (r[0], r[1] == 'set')):
        last[state] = (change, clip, spec, cpath)
    for state, (change, clip, spec, cpath) in sorted(last.items()):
        if change == 'set':
            undo = next(
                (s.get('label', n) for n, s in registry['clip_types'].items() if s.get('clears_state') == state), None
            )
            report.warn(
                'state_not_cleared',
                cpath,
                f'{_step(clip, spec)} is still in effect when the scene ends.',
                f'Add "{undo}" at the end so players get their own view back.' if undo else 'Undo it before the end.',
            )
    for aid, actor in actors.items():
        who = names.get(aid, aid)
        if actor.get('parent'):
            for op in registry['actor_parent']['setup']:
                ok, reason, _ = op_support(op, evidence)
                used_apis.update(op.get('apis', []))
                if not ok:
                    report.unsupported.append(_unsupported(op, reason, evidence, actor=aid, field='parent'))
        if lifetime(actor, registry)[1] is not None:
            used_apis.update(a for op in registry['actor_lifetime'].get('despawn', []) for a in op.get('apis', []))
        for field, spec in registry.get('actor_fields', {}).items():
            if field in actor:
                for op in spec.get('setup', []):
                    ok, reason, _ = op_support(op, evidence)
                    used_apis.update(op.get('apis', []))
                    if not ok:
                        entry = _unsupported(op, reason, evidence, actor=aid, field=field)
                        report.unsupported.append(entry)
                        report.warn(
                            'unsupported_op',
                            f'/actors/{aid}/{field}',
                            f'{who}, "{_param_label(field, spec)}": ' + entry['message'],
                            entry['fix'],
                            reason,
                        )
    if mode:
        mode_name = mode.get('label') or str(start.get('mode'))
        for op in mode.get('init', []):
            ok, reason, _ = op_support(op, evidence)
            used_apis.update(op.get('apis', []))
            if not ok:
                report.error(
                    'start_unsupported',
                    '/start',
                    f'The "Starts" option "{mode_name}" does not work in the game yet.',
                    'Pick another "Starts" option, or set the game folder in Settings so RUT can check it.',
                    reason,
                )
        if mode.get('handler_from') and not evidence.handler_signature(mode['handler_from']):
            report.error(
                'start_unsupported',
                '/start',
                f'The "Starts" option "{mode_name}" cannot be checked.',
                'Set the game folder in Settings so RUT can read the game scripts, or pick another "Starts" option.',
                mode['handler_from'] + ' has no callback signature in evidence',
            )
        if not mode.get('init'):
            report.warn(
                'no_start',
                '/start/mode',
                'Nothing in the game starts this scene.',
                'Pick another "Starts" option, unless your own mod script starts it.',
            )
    mod = registry.get('mod')
    if mod:
        error = modfiles.mod_id_error(mod_id(seq, registry))
        if error:
            report.error(
                'mod_id',
                '/mod',
                'The mod name made from this scene cannot be used by the game.',
                'Use only letters, "." and "_" in the mod name (no digits or spaces).',
                error,
            )
        for op in mod.get('level_ready', []) + (mod.get('map_guard', []) if seq.get('map') else []):
            ok, reason, _ = op_support(op, evidence)
            used_apis.update(op.get('apis', []))
            if not ok:
                report.warn(
                    'mod_unsupported',
                    '/mod',
                    'The scene is set up as soon as the mod loads, which can be before the map is ready.',
                    'Set the game folder in Settings so RUT can read the game scripts.',
                    reason,
                )
    placements, required = [], []
    if not report.errors:
        rows, required = plan_entities(seq, registry, evidence, entity_mode)
        runtime = registry['runtime_entities']
        for row in rows:
            placements.append(
                {'role': row['role'], 'id': row['id'], 'classname': row['classname'], 'placement': row['placement']}
            )
            who = names.get(row['id'], _display({'id': row['id']}))
            if row['placement'] == 'file' and row['role'] == 'actor' and lifetime(actors[row['id']], registry)[0] > EPS:
                life = registry['actor_lifetime']['entity_file']
                report.warn(
                    'lifetime_entity_file',
                    f'/actor/{row["id"]}',
                    f'{who} is placed in the map file, so it exists from map load and is only hidden until it appears.',
                    'Set Placement to "When needed" to create it at its time instead.',
                    life['about'],
                )
                for op in life['init'] + life['spawn']:
                    ok, reason, _ = op_support(op, evidence)
                    used_apis.update(op.get('apis', []))
                    if not ok:
                        entry = _unsupported(op, reason, evidence, actor=row['id'], field='spawn')
                        report.unsupported.append(entry)
                        report.warn('unsupported_op', f'/actor/{row["id"]}', f'{who} appearing: ' + entry['message'], entry['fix'], reason)
            if row['placement'] == 'file':
                ok, reason, _ = op_support(registry['lookup'], evidence)
                used_apis.update(registry['lookup']['apis'])
                if not ok:
                    report.error(
                        'lookup_unverified',
                        f'/{row["role"]}/{row["id"]}',
                        f'{who} cannot be placed in the map file.',
                        'Set Placement to "When needed".',
                        'entity-file lookup API unverified: ' + reason,
                    )
            else:
                used_apis.update(
                    a
                    for op in [runtime['create'], runtime['spawn']]
                    + [runtime['properties'].get(k, runtime['properties']['*']) for k, _ in row['properties']]
                    if op
                    for a in op['apis']
                )
            if row['requires_entity_output']:
                detail = 'requires entity output: ' + '; '.join(row['requires_entity_output'])
                if row['placement'] == 'runtime':
                    report.error(
                        'requires_entity_output',
                        f'/{row["role"]}/{row["id"]}',
                        f'{who}: ' + '; '.join(row['requires_entity_output']),
                        'Set Placement to "When needed" or "Map file".',
                        detail,
                    )
                else:
                    report.warn(
                        'requires_entity_output',
                        f'/{row["role"]}/{row["id"]}',
                        f'{who} is written to the map file, not created by the script.',
                        'Add the map file to your map (RUT writes it next to the mod).',
                        detail,
                    )
    lookup = {'status': 'skipped', 'results': {}}
    asset_names = [n for n, a in assets.items() if registry['asset_kinds'][a['kind']].get('locator')]
    if locator:
        lookup = evidence_api.locate_names(asset_names, cache=locator_cache)
    unresolved, unchecked = [], []
    for name, info in sorted(assets.items()):
        kind = registry['asset_kinds'][info['kind']]
        if not kind.get('locator'):
            unchecked.append(
                {
                    'asset': name,
                    'kind': info['kind'],
                    'reason': kind.get('reason') or 'Not checked against the game files.',
                    'paths': info['paths'],
                }
            )
        elif lookup['status'] != 'ok':
            unchecked.append(
                {
                    'asset': name,
                    'kind': info['kind'],
                    'reason': lookup.get('reason') or 'Files not checked.',
                    'detail': lookup.get('detail', ''),
                    'paths': info['paths'],
                }
            )
        elif not lookup['results'].get(name, {}).get('resolved'):
            unresolved.append({'asset': name, 'kind': info['kind'], 'paths': info['paths']})
            report.warn(
                'unresolved_asset',
                info['paths'][0],
                f'"{name}" was not found in the game files.',
                'Pick a file from the list, or make sure the mod that adds it is installed.',
            )
    if locator and lookup['status'] == 'ok' and not report.errors:
        _warn_lost_roots(seq, registry, report, locator_cache)
    return {
        'schema': 'rut-sequence-validation-v1',
        'ok': not report.errors,
        'entity_mode': entity_mode,
        'entity_placement': placements,
        'entity_required': required,
        'errors': report.errors,
        'warnings': report.warnings,
        'details': report.details,
        'unsupported_ops': report.unsupported,
        'apis': [evidence.api(a) for a in sorted(used_apis)],
        'assets': {
            'lookup': {k: v for k, v in lookup.items() if k != 'results'},
            'unresolved': unresolved,
            'unchecked': unchecked,
            'resolved': sorted(n for n, r in lookup.get('results', {}).items() if r.get('resolved')),
        },
        'mod_requirements': [
            {
                'kind': 'function',
                'name': n,
                'reason': f'Your mod must include a script function named {n}.',
            }
            for n in sorted(ctx['mod_functions'])
        ],
        'evidence': evidence.sources,
    }


# ---------------------------------------------------------------- export


def _num(v):
    text = ('%.6f' % float(v)).rstrip('0')
    text = text + '0' if text.endswith('.') else text
    return '0.0' if text in ('-0.0', '-0') else text


def _kvnum(v):
    text = ('%.6f' % float(v)).rstrip('0').rstrip('.')
    return '0' if text in ('-0', '') else text


def _sq_string(v):
    return (
        '"'
        + v.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\r', '\\r').replace('\t', '\\t')
        + '"'
    )


class _Names:
    def __init__(self, seq):
        self.seq = seq['name']

    def entity(self, rid):
        return f'rutseq_{self.seq}_{rid}'

    def handle(self, rid):
        return 'file.e_' + rid

    def func(self, suffix):
        return f'RutSeq_{self.seq}_{suffix}'


def _fill(template, values):
    def sub(match):
        key = match.group(1)
        if key not in values:
            raise ValueError(f'Registry template placeholder {{{key}}} has no value')
        return values[key]

    return PLACEHOLDER.sub(sub, template)


def _literal(kind, value, names, registry):
    if kind in ('string', 'entity_name'):
        return _sq_string(names.entity(value) if kind == 'entity_name' else value)
    if kind == 'float':
        return _num(value)
    if kind == 'int':
        return str(int(value))
    if kind == 'bool':
        return 'true' if value else 'false'
    if kind == 'vector':
        return '< ' + ', '.join(_num(v) for v in value) + ' >'
    if kind == 'asset':
        return '$' + _sq_string(value)
    if kind == 'actor_ref':
        return names.handle(value)
    if kind in ('ident', 'const'):
        return value
    if kind == 'marker_ref':
        return _sq_string(value)
    raise ValueError('Unknown param type ' + kind)


def _entity_row(rule, row, name, classname, model=None):
    values = {
        'classname': classname,
        'name': name,
        'origin': ' '.join(_kvnum(v) for v in row['origin']),
        'angles': ' '.join(_kvnum(v) for v in row.get('angles', [0, 0, 0])),
        'model': model,
    }
    props = []
    for key, template in rule['properties']:
        if not (template.startswith('{') and template.endswith('}')):
            props.append([key, template])  # literal value from the registry
            continue
        field = template.strip('{}')
        value = values[field] if field in values else row.get(field)
        if value is None:
            continue
        props.append([key, value])
    present = {k for k, _ in props}
    props += [[k, v] for k, v in sorted(row.get('keyvalues', {}).items()) if k not in present]
    return props


def build_entities(seq, registry):
    names = _Names(seq)
    ents = registry['entities']
    rows = []
    for actor in seq.get('actors', []):
        rows.append(
            (
                'actor',
                actor['id'],
                _entity_row(ents['actor'], actor, names.entity(actor['id']), actor['classname'], actor.get('model')),
            )
        )
    for node in seq.get('skit_nodes', []):
        rows.append(
            (
                'skit_node',
                node['id'],
                _entity_row(ents['skit_node'], node, names.entity(node['id']), ents['skit_node']['classname']),
            )
        )
    for trig in seq.get('triggers', []):
        rows.append(
            ('trigger', trig['id'], _entity_row(ents['trigger'], trig, names.entity(trig['id']), trig['classname']))
        )
    sources = {r['id']: r for key in ('actors', 'skit_nodes', 'triggers') for r in seq.get(key, [])}
    rows = [row + (None,) for row in rows]
    places = _clip_places(seq, registry)
    for track in seq.get('tracks', []):
        if track.get('muted'):
            continue
        for clip in track.get('clips', []):
            role = registry['clip_types'][clip['type']].get('entity')
            place = places.get(clip['id'])
            if not role or place is None:
                continue
            rule = ents[role]
            rows.append(
                (role, clip['id'], _entity_row(rule, place, names.entity(clip['id']), rule['classname'], rule.get('model')), None)
            )
            # A carrier (for example a mover) holds another entity that rides on it.
            carried = rule.get('carries')
            if carried:
                crule, cid = ents[carried], _carried_id(clip['id'], carried)
                rows.append(
                    (carried, cid, _entity_row(crule, place, names.entity(cid), crule['classname'], crule.get('model')), clip['id'])
                )
    # A class that cannot spawn without a model (it would get the error model) takes the registry's.
    runtime = registry['runtime_entities']
    defaults = runtime.get('default_models', {})
    for _, _, props, _ in rows:
        classname = dict(props)['classname']
        model = defaults.get(classname)
        if model and dict(props).get('model', model) == model:
            # The stand-in model has no collision data, so the class also takes the keys it needs with it.
            present = dict(props)
            if 'model' not in present:
                props.append(['model', model])
            keys = runtime.get('default_model_keyvalues', {}).get(classname, {})
            props.extend([k, v] for k, v in keys.items() if k not in present)
        present = dict(props)
        props.extend([k, v] for k, v in runtime.get('default_keyvalues', {}).get(classname, {}).items() if k not in present)
    return [
        {
            'entity': i,
            'role': role,
            'id': rid,
            'classname': dict(props)['classname'],
            'properties': props,
            'parent': parent,
            'fields': {k: sources[rid][k] for k in ents[role].get('fields', {}) if k in sources.get(rid, {})},
        }
        for i, (role, rid, props, parent) in enumerate(rows)
    ]


def _carried_id(clip_id, role):
    return clip_id + '_' + role


def _vector_text(value):
    return '< ' + ', '.join(_num(float(v)) for v in value.split()) + ' >'


def plan_entities(seq, registry, evidence, mode='auto'):
    """Place each exported entity: runtime creation in the generated Init (primary)
    or entity-file output. Rows needing file output say why (registry rules or
    unverified runtime APIs); in mode never they stay runtime and are reported."""
    if mode not in ENTITY_MODES:
        raise ValueError('Entity mode must be one of ' + ', '.join(ENTITY_MODES))
    runtime = registry['runtime_entities']
    rows, required = build_entities(seq, registry), []
    for row in rows:
        reasons = []
        for op in (runtime['create'], runtime['spawn']):
            ok, reason, _ = op_support(op, evidence)
            if not ok:
                reasons.append('runtime creation API unverified: ' + reason)
        for key, value in row['properties']:
            prop = runtime['properties'].get(key, runtime['properties']['*'])
            if prop is not None:
                ok, reason, _ = op_support(prop, evidence)
                if not ok:
                    reasons.append(f'runtime property {key} unverified: {reason}')
            for rule in runtime.get('requires_entity_output', []):
                if rule['key'] == key and re.search(rule['pattern'], value):
                    reasons.append(rule['reason'])
        row['requires_entity_output'] = reasons
        row['placement'] = 'file' if mode == 'always' or (mode == 'auto' and reasons) else 'runtime'
        if reasons:
            required.append({'role': row['role'], 'id': row['id'], 'classname': row['classname'], 'reasons': reasons})
    return rows, required


def _create_lines(row, registry, names, emit_ops, indent, vector=None):
    """Statements that create (runtime) or bind (entity file) 1 entity row.
    vector(key, text) may rewrite a position or rotation, for example to follow an anchor."""
    runtime = registry['runtime_entities']
    var = names.handle(row['id'])
    if row['placement'] == 'file':
        return [f'{indent}{var} = ' + _fill(registry['lookup']['code'], {'name': _sq_string(names.entity(row['id']))})]
    if row['requires_entity_output']:
        return [indent + '// RUT-UNSUPPORTED requires entity output: ' + '; '.join(row['requires_entity_output'])]
    lines = emit_ops(
        [runtime['create']],
        {'var': var, 'classname': _sq_string(row['classname']), '_params': {}},
        indent,
        'entity ' + row['id'],
    )
    for key, value in row['properties']:
        prop = runtime['properties'].get(key, runtime['properties']['*'])
        if prop is None:
            continue
        values = {'var': var, 'key': _sq_string(key), 'value': _sq_string(value), 'asset': '$' + _sq_string(value), '_params': {}}
        if '{vector}' in prop['code']:
            values['vector'] = vector(key, _vector_text(value)) if vector else _vector_text(value)
        lines += emit_ops([prop], values, indent, f'entity {row["id"]} {key}')
    # Role setup ops (for example a zone's size) go before DispatchSpawn, as in the game scripts.
    rule = registry['entities'].get(row['role'], {})
    if rule.get('setup') and row.get('fields'):
        values = {'var': var, '_params': row['fields']}
        for key, spec in rule.get('fields', {}).items():
            if key in row['fields']:
                values['p:' + key] = _literal(spec['type'], row['fields'][key], names, registry)
        lines += emit_ops(rule['setup'], values, indent, f'entity {row["id"]} setup')
    lines += emit_ops([runtime['spawn']], {'var': var, '_params': {}}, indent, 'entity ' + row['id'])
    return lines


def _spawn_lines(rows, registry, evidence, names, emit_ops, timed=None):
    """Spawn body. Actors in timed (id -> spawn function) are created later by their
    own spawn function; entity-file ones are bound here and hidden until then."""
    timed = timed or {}
    lines = []
    for row in rows:
        lines.append(f'\t// {row["role"]} {row["id"]} ({row["classname"]}): {row["placement"]}')
        if row['role'] == 'actor' and row['id'] in timed and row['placement'] == 'runtime':
            lines.append(f'\t// created at its spawn time by {timed[row["id"]]}()')
            continue
        lines += _create_lines(row, registry, names, emit_ops, '\t')
        if row.get('parent'):
            lines += emit_ops(
                registry['actor_parent']['setup'],
                {
                    'actor': names.handle(row['id']),
                    'parent': names.handle(row['parent']),
                    'attachment': _sq_string(''),
                    'offset': 'true',
                    '_params': {},
                },
                '\t',
                f'{row["role"]} {row["id"]} carried by {row["parent"]}',
            )
        if row['role'] == 'actor' and row['id'] in timed:
            lines += emit_ops(
                registry['actor_lifetime']['entity_file']['init'],
                {'actor': names.handle(row['id']), '_params': {}},
                '\t',
                f'actor {row["id"]} hidden until spawn',
            )
    return lines


def build_squirrel(seq, registry, evidence, source_sha, rows=None, callback=None):
    """Squirrel for one scene. Init: map check, precache, then Setup once the level is ready
    (registry mod.level_ready, else directly). Setup: create entities and arm the start.
    callback: mod init callback name that calls Init (packaged mods).
    Scenes that repeat, use an anchor or animate characters go to the managed exporter."""
    if managed.wanted(seq, registry, evidence) and not managed.missing_apis(registry, evidence):
        if rows is None:
            seq = managed.with_role_models(seq, registry, evidence)
        rows = plan_entities(seq, registry, evidence)[0] if rows is None else rows
        return managed.build(sys.modules[__name__], seq, registry, evidence, source_sha, rows, callback)
    names = _Names(seq)
    lang = registry['language']
    init_fn, play_fn, setup_fn = names.func('Init'), names.func('Play'), names.func('Setup')
    setup_lines = []
    slots, init_lines, track_funcs, play_lines = [], [], [], []
    unsupported = []

    def emit_ops(ops, values, indent, where):
        out = []
        for op in ops:
            if 'when' in op and op['when'] not in values['_params']:
                continue
            # 'needs' params must all be set, 'unless' params must all be unset.
            params = values['_params']
            if not all(params.get(k) for k in op.get('needs', [])) or any(params.get(k) for k in op.get('unless', [])):
                continue
            ok, reason, _ = op_support(op, evidence)
            if not ok:
                unsupported.append({'where': where, 'reason': reason})
                out.append(indent + f'// RUT-UNSUPPORTED {where}: {reason}')
                continue
            code = _fill(op['code'], {k: v for k, v in values.items() if k != '_params'})
            out += [indent + line for line in code.split('\n')]
        return out

    rows = plan_entities(seq, registry, evidence)[0] if rows is None else rows
    slots += [('entity', 'e_' + row['id']) for row in rows]
    spawn_fn = names.func('Spawn')
    actors = {a['id']: a for a in seq.get('actors', [])}
    lives = {aid: lifetime(a, registry) for aid, a in actors.items()}
    timed = {aid: names.func('Spawn_' + aid) for aid, (spawn, _) in lives.items() if spawn > EPS}
    spawn_lines = _spawn_lines(rows, registry, evidence, names, emit_ops, timed)
    if rows:
        setup_lines.append(f'\t{spawn_fn}()')
    handles, life_funcs, life_fns = {}, [], {}
    for aid in sorted(
        {t.get('actor') for t in seq.get('tracks', []) if t.get('actor') and not t.get('muted')}
        | {a for a in actors if any(f in actors[a] for f in registry.get('actor_fields', {}))}
        | {x for a in actors if actors[a].get('parent') for x in (a, actors[a]['parent'])}
    ):
        if aid in timed:
            continue  # the handle exists only from its spawn time
        handles[aid] = 'a_' + aid
        play_lines.append(f'\tentity {handles[aid]} = {names.handle(aid)}')
    for aid in handles:
        for field, spec in registry.get('actor_fields', {}).items():
            if field in actors[aid]:
                play_lines += emit_ops(
                    spec['setup'],
                    {
                        'actor': handles[aid],
                        'value': _literal(spec['type'], actors[aid][field], names, registry),
                        '_params': {},
                    },
                    '\t',
                    f'actor {aid} {field}',
                )

    def attach(aid, var, parent_var):
        return emit_ops(
            registry['actor_parent']['setup'],
            {
                'actor': var,
                'parent': parent_var,
                'attachment': _sq_string(actors[aid].get('attachment', '')),
                'offset': 'false' if actors[aid].get('attachment') else 'true',
                '_params': {},
            },
            '\t',
            f'actor {aid} parent',
        )

    for aid in handles:
        parent = actors[aid].get('parent')
        if parent in handles:
            play_lines += attach(aid, handles[aid], handles[parent])
        elif parent:
            play_lines.append(
                f'\t// RUT-UNSUPPORTED actor {aid}: parent {parent} does not exist yet at Play (it has a spawn time)'
            )
    # Actor lifetime: a spawn function per timed actor (idempotent, so its tracks and its
    # lifetime thread may call it in either order) and a lifetime thread that spawns and despawns.
    life = registry.get('actor_lifetime', {})
    by_id = {row['id']: row for row in rows if row['role'] == 'actor'}
    for aid, (spawn, despawn) in lives.items():
        if aid not in timed and despawn is None:
            continue
        var = names.handle(aid)
        if aid in timed:
            slots.append(('bool', 'spawned_' + aid))
            body = [f'\tif ( file.spawned_{aid} )', '\t\treturn', f'\tfile.spawned_{aid} = true']
            row = by_id[aid]
            if row['placement'] == 'file':
                body += emit_ops(
                    life['entity_file']['spawn'], {'actor': var, '_params': {}}, '\t', f'actor {aid} spawn'
                )
            else:
                body += _create_lines(row, registry, names, emit_ops, '\t')
            for field, spec in registry.get('actor_fields', {}).items():
                if field in actors[aid]:
                    body += emit_ops(
                        spec['setup'],
                        {
                            'actor': var,
                            'value': _literal(spec['type'], actors[aid][field], names, registry),
                            '_params': {},
                        },
                        '\t',
                        f'actor {aid} {field}',
                    )
            if actors[aid].get('parent'):
                body += attach(aid, var, names.handle(actors[aid]['parent']))
            life_funcs.append(f'void function {timed[aid]}()\n{{\n' + '\n'.join(body) + '\n}\n')
        fn = life_fns[aid] = names.func('Life_' + aid)
        body, cursor = [], 0.0
        if aid in timed:
            body += ['\t' + _fill(lang['wait'], {'seconds': _num(spawn)}), f'\t{timed[aid]}()']
            cursor = spawn
        if despawn is not None:
            body.append('\t' + _fill(lang['wait'], {'seconds': _num(despawn - cursor)}))
            body += emit_ops(life.get('despawn', []), {'actor': var, '_params': {}}, '\t', f'actor {aid} despawn')
        life_funcs.append(f'void function {fn}()\n{{\n' + '\n'.join(body) + '\n}\n')
        play_lines.append('\t' + _fill(lang['thread'], {'call': fn + '()'}))
    for track in seq.get('tracks', []):
        if track.get('muted'):
            continue
        fn = names.func('Track_' + track['id'])
        actor_id = track.get('actor')
        body, cursor = [], 0.0
        if actor_id in timed:
            # The actor exists from its spawn time; validation keeps every clip inside its lifetime.
            cursor = lives[actor_id][0]
            body += [
                '\t' + _fill(lang['wait'], {'seconds': _num(cursor)}),
                f'\t{timed[actor_id]}()',
                f'\tentity actor = {names.handle(actor_id)}',
            ]
        for clip in sorted(track.get('clips', []), key=lambda c: (c['start'], c['id'])):
            spec = registry['clip_types'][clip['type']]
            params = dict(clip.get('params', {}))
            values = {
                'actor': 'actor' if actor_id else 'null',
                'actor_or_null': 'actor' if actor_id else 'null',
                'length': _num(clip['length']),
                '_params': params,
            }
            for key, pspec in spec.get('params', {}).items():
                if key in params:
                    values['p:' + key] = _literal(pspec['type'], params[key], names, registry)
                elif 'default' in pspec:
                    values['p:' + key] = _literal(pspec['type'], pspec['default'], names, registry)
            left_out = managed.left_out(clip, registry)
            if left_out:
                # Only the managed exporter can play these, and this one runs when its functions are not confirmed.
                where = f'clip {clip["id"]} ({clip["type"]})'
                reason = 'needs functions that are not confirmed: ' + ', '.join(managed.missing_apis(registry, evidence))
                unsupported.append({'where': where, 'reason': reason})
                body.append(f'\t// RUT-UNSUPPORTED {where}: {", ".join(left_out)} {reason}')
                if spec.get('managed_only'):
                    continue
            role = spec.get('entity')
            if role:
                carried = registry['entities'][role].get('carries')
                values['carrier'] = names.handle(clip['id'])
                values['entity'] = names.handle(_carried_id(clip['id'], carried) if carried else clip['id'])
            if spec.get('slot_type'):
                slot = 'slot_' + clip['id']
                slots.append((spec['slot_type'], slot))
                values['slot'] = slot
            init_lines += emit_ops(spec.get('init', []), values, '\t', f'clip {clip["id"]} ({clip["type"]}) init')
            if clip['start'] > cursor + EPS:
                body.append('\t' + _fill(lang['wait'], {'seconds': _num(clip['start'] - cursor)}))
                cursor = clip['start']
            body.append(f'\t// clip {clip["id"]} ({clip["type"]}) {_num(clip["start"])}s +{_num(clip["length"])}s')
            body += emit_ops(spec.get('ops', []), values, '\t', f'clip {clip["id"]} ({clip["type"]})')
        signature = 'entity actor' if actor_id and actor_id not in timed else ''
        track_funcs.append(
            f'void function {fn}( {signature} )'.replace('(  )', '()')
            + '\n{\n'
            + '\n'.join(body or ['\t// empty track'])
            + '\n}\n'
        )
        call = f'{fn}( {handles[actor_id]} )' if actor_id and actor_id not in timed else f'{fn}()'
        play_lines.append('\t' + _fill(lang['thread'], {'call': call}))
    start = seq.get('start', {'mode': 'manual'})
    mode = registry['start_modes'][start.get('mode', 'manual')]
    handler_fn = None
    values = {'play': play_fn}
    if mode.get('requires') == 'trigger':
        values['trigger'] = names.handle(start['trigger'])
    if mode.get('handler_from'):
        handler_fn = names.func('Start')
        values['handler'] = handler_fn
    setup_lines += emit_ops(mode.get('init', []), dict(values, _params={}), '\t', 'start ' + start.get('mode', 'manual'))
    extra = []
    if handler_fn:
        signature = evidence.handler_signature(mode['handler_from'])
        if signature is None:
            raise ValueError(mode['handler_from'] + ' has no documented functionref signature in evidence')
        args = [a.strip() for a in signature.split(',') if a.strip()]
        args = [a if len(a.split()) > 1 else f'{a} arg{n}' for n, a in enumerate(args)]
        once = mode.get('once', True)
        if mode.get('requires') == 'trigger':
            once = next((t.get('once', True) for t in seq.get('triggers', []) if t['id'] == start['trigger']), once)
        slots.append(('bool', 'started'))
        guard = '\tif ( file.started )\n\t\treturn\n\tfile.started = true\n' if once else ''
        call = _fill(lang['thread'], {'call': play_fn + '()'})
        extra.append(f'void function {handler_fn}( {", ".join(args)} )\n{{\n{guard}\t{call}\n}}\n'.replace('(  )', '()'))
    mod = registry.get('mod') or {}
    if seq.get('map'):
        init_lines = (
            emit_ops(mod.get('map_guard', []), {'map': _sq_string(seq['map']), '_params': {}}, '\t', 'map check')
            + init_lines
        )
    ready = emit_ops(mod.get('level_ready', []), {'setup': setup_fn, '_params': {}}, '\t', 'level ready')
    init_lines += ready if ready and not any('RUT-UNSUPPORTED' in line for line in ready) else [f'\t{setup_fn}()']
    header = [
        f'// Generated by ReSource Universal Tool from the scene "{seq.get("title") or seq["name"]}".',
        f'// Source sha256 {source_sha}. Re-export instead of editing.',
        (
            f'// {callback}() runs when the mod loads and calls {init_fn}().'
            if callback
            else f'// Call {init_fn}() from your mod init; it sets the scene up when the level is ready.'
        ),
    ]
    filed = [row['id'] for row in rows if row['placement'] == 'file']
    if filed:
        header.append(
            f'// Entity-file output: merge {seq["name"]}_script.ent into the map script partition ({len(filed)} entities).'
        )
    if unsupported:
        header.append(f'// {len(unsupported)} unsupported op(s) are marked RUT-UNSUPPORTED below.')
    text = '\n'.join(header) + '\n\n'
    text += ''.join(f'global function {f}\n' for f in ([callback] if callback else []) + [init_fn, play_fn]) + '\n'
    if slots:
        text += 'struct\n{\n' + ''.join(f'\t{t} {n}\n' for t, n in slots) + '} file\n\n'
    if rows:
        text += f'void function {spawn_fn}()\n{{\n' + '\n'.join(spawn_lines) + '\n}\n\n'
    if life_funcs:
        text += '\n'.join(life_funcs) + '\n'
    text += f'void function {init_fn}()\n{{\n' + '\n'.join(init_lines or ['\t// nothing to precache']) + '\n}\n\n'
    text += f'void function {setup_fn}()\n{{\n' + '\n'.join(setup_lines or ['\t// nothing to set up']) + '\n}\n\n'
    text += f'void function {play_fn}()\n{{\n' + '\n'.join(play_lines or ['\t// no tracks']) + '\n}\n\n'
    text += '\n'.join(track_funcs + extra)
    if callback:
        text += f'\nvoid function {callback}()\n{{\n\t{init_fn}()\n}}\n'
    return (
        text,
        unsupported,
        {
            'init': init_fn,
            'setup': setup_fn,
            'play': play_fn,
            'mod_init': callback,
            'spawn': spawn_fn if rows else None,
            'start_handler': handler_fn,
            'actor_spawn': timed,
            'actor_lifetime': life_fns,
        },
    )


MARKER = 'rutsequence.json'


def _failed(message, fix, detail='', **extra):
    return dict(
        {'schema': 'rut-sequence-export-v1', 'ok': False, 'message': message, 'fix': fix, 'detail': detail, 'files': []},
        **extra,
    )


def with_installed_models(seq, registry, evidence, report, *, game_roots, locator, locator_cache):
    """The scene as it goes in a mod: every animated character known only by class and settings gets the model the
    game has for it, and the folders of that model's animations. One that has none is reported and keeps its stand-ins."""
    open_models = managed.roles(seq, registry, evidence)
    if not open_models:
        return seq
    models, sequences, _ = actor_sources(
        dict(seq, actors=list(open_models.values())), registry, game_roots=game_roots, locator=locator, locator_cache=locator_cache
    )
    actors = []
    for i, actor in enumerate(seq['actors']):
        found = models.get(actor['id'])
        if found and not found['model']:
            report['warnings'].append(Report._row(
                'role_model_missing',
                f'/actors/{i}',
                f'The game has no model for {_display(actor, "a character")} ({actor.get("aisettings") or actor["classname"]}).',
                'Install a mod with this character, pick a model, or put the scene in a ReBuild map, which looks for one.',
                '; '.join(found.get('missing', [])),
            ))
        elif found:
            tree = sequences.get((found.get('package') or {}).get('guid'), {}).get('sequences', {})
            folders = list(actor.get('sequence_folders', []))
            for track in seq.get('tracks', []):
                for clip in track.get('clips', []) if track.get('actor') == actor['id'] else []:
                    hit = tree.get(clip.get('params', {}).get('sequence'))
                    folder = hit['name'].rpartition('/')[0] + '/' if hit and '/' in hit['name'] else ''
                    # A sequence is labelled with either kind of slash.
                    folders += [f for f in (folder, folder.replace('/', '\\')) if f and f not in folders]
            actor = dict(actor, model=found['model'], **({'sequence_folders': folders} if folders else {}))
        actors.append(actor)
    return managed.with_role_models(dict(seq, actors=actors), registry, evidence)


def _package(seq, registry, evidence, *, entity_mode, locator, locator_cache, allow_errors, game_roots=()):
    """(validation, tree {relative path: text}, info) for one scene. With a registry mod block the
    tree is a whole mod (mod.vdf, scripts.rson, script, owner marker); without one, loose files."""
    report = validate(seq, registry, evidence, entity_mode=entity_mode, locator=locator, locator_cache=locator_cache)
    if report['errors'] and not allow_errors:
        return report, None, {}
    source_sha, project = digest(seq), seq
    seq = with_installed_models(
        seq, registry, evidence, report, game_roots=game_roots, locator=locator, locator_cache=locator_cache
    )
    all_rows, required = plan_entities(seq, registry, evidence, entity_mode)
    mod = registry.get('mod')
    mid = mod_id(seq, registry) if mod else None
    callback = modfiles.mod_init_callback(mid, mod.get('vm', 'SERVER')) if mod else None
    script, unsupported, functions = build_squirrel(seq, registry, evidence, source_sha, all_rows, callback=callback)
    rows = [row for row in all_rows if row['placement'] == 'file']
    tree = {}
    if mod:
        relative = _fill(mod['script_file'], {'name': seq['name']})
        tree['mod.vdf'] = modfiles.mod_vdf(
            {
                'name': seq.get('title') or seq['name'],
                'id': mid,
                'author': mod.get('author', 'ReSource Universal Tool'),
                'description': mod.get('description', 'Scripted scene made in ReSource Universal Tool.'),
                'version': mod.get('version', '1.0.0'),
            }
        )
        tree[f'{modfiles.SCRIPT_ROOT}/scripts.rson'] = modfiles.scripts_rson([(mod.get('vm', 'SERVER'), [relative])])
        tree[f'{modfiles.SCRIPT_ROOT}/{relative}'] = script
        tree[MARKER] = (
            json.dumps({'format': FORMAT, 'mod': mid, 'source_sha256': source_sha, 'project': project}, indent=2) + '\n'
        )
    else:
        tree[seq['name'] + '.nut'] = script
    if rows:
        from tfc_environment import _entity_text  # shared S3 entity text writer

        text = _entity_text([[tuple(p) for p in r['properties']] for r in rows]).decode('utf-8')
        tree[seq['name'] + '_script.ent'] = 'ENTITIES02 num_models=1\n' + text
        tree[seq['name'] + '.entities.json'] = (
            json.dumps(
                {
                    'schema': 'rut-sequence-entities-v1',
                    'source_sha256': source_sha,
                    'entity_count': len(rows),
                    'entities': rows,
                    'entity_text': text.rstrip('\0'),
                    'scope': 'Rows use the RUT entity row shape (entity, classname, ordered properties). Merge into a map '
                    'script partition; author keyvalues pass through unverified.',
                },
                indent=2,
            )
            + '\n'
        )
    info = {
        'mod_id': mid,
        'functions': functions,
        'unsupported_ops': unsupported,
        'entity_mode': entity_mode,
        'runtime_entity_count': len(all_rows) - len(rows),
        'file_entity_count': len(rows),
        'entity_required': required,
    }
    return report, tree, info


def _owned(folder, mid):
    """None when RUT may replace folder (absent, or an earlier export of this scene mod), else a plain reason."""
    if not folder.exists():
        return None
    try:
        owned = json.loads((folder / MARKER).read_text(encoding='utf-8')).get('format') == FORMAT
    except (OSError, ValueError):
        owned = False
    if not owned or modfiles.read_mod_id(folder / 'mod.vdf') not in (None, mid):
        return f'The folder "{folder.name}" already holds files that RUT did not make.'
    return None


def _written(root, tree):
    out = []
    for rel, text in tree.items():
        data = modfiles.file_bytes(rel, text)
        out.append({'path': str(Path(root) / rel), 'sha256': hashlib.sha256(data).hexdigest(), 'bytes': len(data)})
    return out


def export(
    seq, registry, evidence, out_dir, *, entity_mode='auto', locator=True, locator_cache=None, allow_errors=False, game_roots=()
):
    """Save the scene as a ready mod folder <out_dir>/<mod id> (loose files without a registry mod block)."""
    report, tree, info = _package(
        seq,
        registry,
        evidence,
        entity_mode=entity_mode,
        locator=locator,
        locator_cache=locator_cache,
        allow_errors=allow_errors,
        game_roots=game_roots,
    )
    if tree is None:
        return _failed(
            'The scene has problems that stop it from working in the game.',
            'Fix the problems listed, then save again.',
            entity_mode=entity_mode,
            entity_required=report['entity_required'],
            validation=report,
        )
    root = Path(out_dir) / info['mod_id'] if info['mod_id'] else Path(out_dir)
    if info['mod_id']:
        reason = _owned(root, info['mod_id'])
        if reason:
            return _failed(reason, 'Pick another folder, or move that folder away.', str(root), validation=report)
        if root.exists():
            shutil.rmtree(root)
    modfiles.write_tree(root, tree)
    return dict(
        {'schema': 'rut-sequence-export-v1', 'ok': not report['errors'], 'folder': str(root), 'files': _written(root, tree)},
        **info,
        validation=report,
    )


def install(seq, registry, evidence, game, *, entity_mode='auto', locator=True, locator_cache=None):
    """Install the scene mod into <game>/mods with the ReConnect module's safety rules: never take over
    another mod's id or folder, stage inside the game folder and swap in with one rename."""
    game = Path(game).resolve()
    if not registry.get('mod'):
        return _failed('This RUT version cannot make mods from scenes.', 'Use "Save" and copy the files yourself.')
    if not (game / 'r5apex.exe').is_file() and not (game / 'platform').is_dir():
        return _failed('The game folder is not set correctly.', 'Pick the game folder in Settings.', str(game))
    report, tree, info = _package(
        seq, registry, evidence, entity_mode=entity_mode, locator=locator, locator_cache=locator_cache, allow_errors=False,
        game_roots=(game,),
    )
    if tree is None:
        return _failed(
            'The scene has problems that stop it from working in the game.',
            'Fix the problems listed, then install again.',
            validation=report,
        )
    mid, mods = info['mod_id'], game / 'mods'
    target = mods / mid
    if mods.is_dir():
        for vdf in mods.glob('*/mod.vdf'):
            if vdf.parent.resolve() != target.resolve() and modfiles.read_mod_id(vdf) == mid:
                return _failed(
                    f'Another installed mod already uses the name "{mid}".',
                    'Change the mod name of this scene.',
                    str(vdf.parent),
                    validation=report,
                )
    reason = _owned(target, mid)
    if reason:
        return _failed(reason, 'Change the mod name of this scene, or remove that mod.', str(target), validation=report)
    mods.mkdir(exist_ok=True)
    staging = rut_scratch.make('.rut-sequence-', game)  # outside mods/: the game never sees half a mod
    try:
        stage = staging / mid
        modfiles.write_tree(stage, tree)
        old = staging / 'previous'
        if target.exists():
            target.rename(old)
        try:
            stage.rename(target)
        except OSError:
            if old.exists():
                old.rename(target)
            raise
    finally:
        shutil.rmtree(staging, ignore_errors=True)
    notes = []
    if modfiles.mod_status(game, mid) is False:
        notes.append(
            {
                'message': 'The scene mod is installed but turned off.',
                'fix': 'Turn it on in the game mod menu.',
                'detail': f'{mid} disabled in mods/mods.vdf',
            }
        )
    if info['file_entity_count']:
        notes.append(
            {
                'message': 'Some objects must be added to the map file to appear.',
                'fix': 'Add the map file from the mod folder to your map.',
                'detail': f'{seq["name"]}_script.ent',
            }
        )
    return dict(
        {
            'schema': 'rut-sequence-install-v1',
            'ok': True,
            'folder': str(target),
            'files': _written(target, tree),
            'notes': notes,
        },
        **info,
        validation=report,
    )


# ---------------------------------------------------------------- preview


def _profile(t, length, accel, decel):
    """Fraction travelled at t for a trapezoidal velocity profile."""
    if length <= EPS:
        return 1.0
    t = min(max(t, 0.0), length)
    accel, decel = max(accel, 0.0), max(decel, 0.0)
    peak = 1.0 / (length - 0.5 * accel - 0.5 * decel)
    if t < accel:
        return 0.5 * peak * t * t / accel
    if t <= length - decel:
        return 0.5 * peak * accel + peak * (t - accel)
    rest = length - t
    return 1.0 - 0.5 * peak * rest * rest / decel


def _lerp_angles(a, b, f):
    return [x + (((y - x + 180.0) % 360.0) - 180.0) * f for x, y in zip(a, b)]


def _rseq_info(actor, sequence, base):
    """Sequence timing/events from local RSEQ + rig via the existing model code."""
    preview = actor.get('preview') or {}
    path = (preview.get('rseq') or {}).get(sequence)
    if not path:
        return None
    home = (Path(__file__).resolve().parents[3] / 'modules/RePort/porting')
    if str(home) not in sys.path:
        sys.path.insert(0, str(home))
    from resource_model.rigs import parse_skeleton
    from resource_model.animations import parse_rseq

    rig = preview.get('rig_file')
    if not rig:
        raise ValueError('preview.rig_file is required to decode RSEQ ' + sequence)
    rig_path, rseq_path = (base / rig).resolve(), (base / path).resolve()
    bones = len(parse_skeleton(rig_path.read_bytes()).bones)
    parsed = parse_rseq(rseq_path.read_bytes(), bones, datapoint_mode='sampled')
    anim = parsed.animations[0] if parsed.animations else None
    fps = anim.fps if anim else 0.0
    frames = anim.frames if anim else 0
    seconds = (frames - 1) / fps if anim and fps > 0 and frames > 1 else 0.0
    return {
        'source': 'rseq',
        'path': str(rseq_path),
        'rig_file': str(rig_path),
        'name': parsed.name,
        'activity': parsed.activity_name,
        'fps': fps,
        'frames': frames,
        'duration': seconds,
        'events': [{'cycle': e.cycle, 'event': e.event, 'type': e.type, 'name': e.name} for e in parsed.events],
        'root_motion': 'not applied in preview',
    }


def actor_sources(seq, registry, *, game_roots=(), locator=True, locator_cache=None):
    """Per actor: resolved model (+ source) and package sequence assets for its animation clips."""
    rules = registry['actor_models']
    roots = assets_api.game_roots(game_roots)
    settings, folders = assets_api.load_settings(rules['aisettings'], roots) if roots else ({}, [])
    models = {a['id']: assets_api.resolve_actor_model(a, rules, settings, folders) for a in seq.get('actors', [])}
    index = assets_api.PackageIndex(locator_cache) if locator else None
    packages = (
        index.status
        if index
        else {'status': 'skipped', 'reason': 'Game files were not searched.', 'detail': 'locator disabled'}
    )
    sequences = {}
    if index and index.ok:
        try:
            names = sorted({m['model'] for m in models.values() if m['model']})
            located = index.models(names, registry.get('animation_sources', {}).get('chain', ()))
            for model in models.values():
                if model['model']:
                    found = assets_api.order_candidates(
                        located.get(model['model'], []), rules.get('package_preference')
                    )
                    # One GUID in several packages (base, mods, client/server) is one asset: use the copy the game loads.
                    model['package'] = found[0] if found and len({c['guid'] for c in found}) == 1 else None
                    model['package_candidates'] = found if len(found) > 1 else []
                    if not found:
                        model.setdefault('missing', []).append(
                            f'package asset "{model["model"]}" not in the locator cache {index.cache}'
                        )
                        model['message'] = 'Model not found in the game files.'
            assets = {m['package']['guid']: m['package'] for m in models.values() if m.get('package')}
            sequences = index.sequences(list(assets.values()), registry['animation_sources']['chain']) if assets else {}
        except (RuntimeError, ValueError, KeyError) as error:
            packages = {'status': 'failed', 'reason': 'The game files could not be searched.', 'detail': str(error)}
    return (
        models,
        sequences,
        {
            'packages': packages,
            'aisettings_folders': folders,
            'game_roots': [str(r) for r in roots],
            'settings_count': len(settings),
        },
    )


def _warn_lost_roots(seq, registry, report, locator_cache):
    """Warns on every step that plays an animation without the rotation of its root bone."""
    actors = {a['id']: a for a in seq.get('actors', [])}
    try:
        models, sequences, _ = actor_sources(seq, registry, locator_cache=locator_cache)
        index = assets_api.PackageIndex(locator_cache)
        lost = {}
        for owner, tree in sequences.items():
            rigs = [a for level in tree['chain'] for a in level['assets']]
            lost[owner] = index.lost_roots(rigs, list(tree['sequences'].values())) if rigs else set()
    except (RuntimeError, ValueError, KeyError, OSError) as error:
        report.detail('animation_roots_unchecked', '/tracks', str(error))
        return
    for ti, track in enumerate(seq.get('tracks', [])):
        package = (models.get(track.get('actor')) or {}).get('package')
        if track.get('muted') or not package:
            continue
        for ci, clip in enumerate(track.get('clips', [])):
            key = (registry['clip_types'][clip['type']].get('preview') or {}).get('sequence')
            name = (clip.get('params') or {}).get(key) if key else None
            hit = sequences.get(package['guid'], {}).get('sequences', {}).get(name)
            if hit and hit['guid'] in lost[package['guid']]:
                report.warn(
                    'animation_root_lost',
                    f'/tracks/{ti}/clips/{ci}/params/{key}',
                    f'The animation "{name}" of {_display(actors[track["actor"]])} lost the rotation of its root bone, so '
                    'the model lies on its side.',
                    'Put the scene in a ReBuild map, which packs a repaired copy, or pick another animation.',
                    f'{hit["name"]} stores no root rotation, unlike the other animations of its rig',
                )


def _animation_source(actor, model, sequences, name, base, packages):
    local = ((actor.get('preview') or {}).get('rseq') or {}).get(name)
    if local:
        rig = (actor.get('preview') or {}).get('rig_file')
        return {
            'status': 'local',
            'rseq': str((base / local).resolve()),
            'rig_file': str((base / rig).resolve()) if rig else None,
        }
    if not model.get('model'):
        return {
            'status': 'unresolved',
            'reason': model.get('message', 'No model.'),
            'detail': '; '.join(model.get('missing', [])),
        }
    if packages['status'] != 'ok':
        return {
            'status': 'unresolved',
            'reason': packages.get('reason') or 'The game files were not searched.',
            'detail': f'package lookup {packages["status"]}: {packages.get("detail", "")}',
        }
    if not model.get('package'):
        return {
            'status': 'unresolved',
            'reason': model.get('message', 'Model not found in the game files.'),
            'detail': f'model "{model["model"]}" not located in packages',
        }
    tree = sequences.get(model['package']['guid'], {'chain': [], 'sequences': {}})
    hit = tree['sequences'].get(name)
    if hit:
        return dict(hit, status='package', rig=[a for level in tree['chain'] for a in level['assets']])
    return {
        'status': 'unresolved',
        'reason': f'This model has no animation named "{name}".',
        'detail': f'no sequence "{name}" among {len(tree["sequences"])} sequences of {model["model"]}'
        + (
            ' ('
            + ', '.join(f'{lv["type"]}: ' + ', '.join(a['name'] for a in lv['assets']) for lv in tree['chain'])
            + ')'
            if tree['chain']
            else ' (no rig dependency)'
        ),
    }


_PREVIEW_PART = re.compile(r'^/(actors)/(\d+)|^/(tracks)/(\d+)(?:/clips/(\d+))?')


def previewable(seq, registry, evidence):
    """The scene the preview can show: what the errors point into (a clip, a track, a character) is left out, so 1
    broken part never stops the models and animations of the rest. Repeats until the rest checks clean, since leaving
    a part out can make what referred to it an error. None when an error is about the whole scene."""
    shown, left_out = seq, []
    while True:
        check = validate(shown, registry, evidence, locator=False)
        if not check['errors']:
            return shown, left_out, check
        actors, tracks, clips = set(), set(), set()
        for e in check['errors']:
            m = _PREVIEW_PART.match(e.get('path') or '')
            if not m:
                return None, left_out, check
            if m.group(1):
                actors.add(int(m.group(2)))
            elif m.group(5) is None:
                tracks.add(int(m.group(4)))
            else:
                clips.add((int(m.group(4)), int(m.group(5))))
        before = len(left_out)
        shown = copy.deepcopy(shown)
        removed = [a.get('id') or '' for i, a in enumerate(shown.get('actors', [])) if i in actors]
        gone = {x for x in removed if x}
        left_out += [{'actor': x} for x in removed]
        shown['actors'] = [a for i, a in enumerate(shown.get('actors', [])) if i not in actors]
        kept = []
        for ti, track in enumerate(shown.get('tracks', [])):
            if ti in tracks or (track.get('actor') and track.get('actor') in gone):
                left_out.append({'track': track.get('id', '')})
                continue
            out = [c for ci, c in enumerate(track.get('clips', [])) if (ti, ci) not in clips]
            left_out += [{'clip': c.get('id', '')} for ci, c in enumerate(track.get('clips', [])) if (ti, ci) in clips]
            kept.append(dict(track, clips=out))
        shown['tracks'] = kept
        if len(left_out) == before:
            return None, left_out, check  # the errors point at nothing that can be left out


def preview_data(seq, registry, *, fps=None, base=None, game_roots=(), locator=True, locator_cache=None):
    fps = float(fps or seq['fps'])
    duration = float(seq['duration'])
    count = int(math.floor(duration * fps + EPS)) + 1
    base = Path(base or '.').resolve()
    actors = {a['id']: a for a in seq.get('actors', [])}
    actor_models, sequences, source_status = actor_sources(
        seq, registry, game_roots=game_roots, locator=locator, locator_cache=locator_cache
    )
    per_actor = {aid: [] for aid in actors}
    camera, events, segments, notes = [], [], {aid: [] for aid in actors}, []
    idles = {aid: [] for aid in actors}
    move_anims = {aid: [] for aid in actors}
    roles = registry.get('preview_playback', {}).get('roles', {})
    views = {c.get('sets_state') for c in registry['clip_types'].values() if c.get('preview', {}).get('kind') == 'camera'} - {None}
    for track in seq.get('tracks', []):
        if track.get('muted'):
            continue
        for clip in track.get('clips', []):
            spec = registry['clip_types'][clip['type']]
            pv = spec.get('preview', {'kind': 'none'})
            actor_id = track.get('actor')
            if pv['kind'] != 'none':
                event = {
                    'time': clip['start'],
                    'frame': int(round(clip['start'] * fps)),
                    'kind': clip['type'],
                    'clip': clip['id'],
                    'track': track['id'],
                    'actor': actor_id,
                    'end_time': clip['start'] + clip['length'],
                    'params': clip.get('params', {}),
                }
                # Preview playback roles (audio, subtitle, effect, origin) resolved from the clip's params.
                playback = {}
                for role, name in pv.get('playback', {}).items():
                    if role not in roles or name not in spec.get('params', {}):
                        raise ValueError(
                            f'Registry {clip["type"]} preview.playback {role}: unknown role or param {name}'
                        )
                    value = clip.get('params', {}).get(name, spec['params'][name].get('default'))
                    if value not in (None, ''):
                        playback[role] = value
                if playback:
                    event['playback'] = playback
                events.append(event)
            if pv.get('approximation'):
                notes.append({'clip': clip['id'], 'note': pv['approximation']})
            if pv['kind'] == 'camera':
                camera.append((clip, pv, spec))
            elif spec.get('clears_state') in views:
                camera.append((clip, None, spec))
            elif actor_id in per_actor:
                per_actor[actor_id].append((clip, spec, pv))
            if pv['kind'] == 'move_anim' and actor_id in actors:
                move_anims[actor_id].append((clip['start'], clip['id'], clip['params'][pv['sequence']]))
            if pv['kind'] == 'idle' and actor_id in actors:
                seq_name = clip['params'][pv['sequence']]
                idles[actor_id].append(
                    {
                        'clip': clip['id'],
                        'track': track['id'],
                        'sequence': seq_name,
                        'start_time': clip['start'],
                        'start_frame': int(round(clip['start'] * fps)),
                        'source': _animation_source(
                            actors[actor_id],
                            actor_models[actor_id],
                            sequences,
                            seq_name,
                            base,
                            source_status['packages'],
                        ),
                    }
                )
            if pv['kind'] == 'animation' and actor_id in actors:
                seq_name = clip['params'][pv['sequence']]
                try:
                    info = _rseq_info(actors[actor_id], seq_name, base)
                except Exception as error:  # report and keep authored timing
                    info = None
                    notes.append(
                        {
                            'clip': clip['id'],
                            'note': 'This animation cannot be shown in the preview; its timing is kept.',
                            'detail': f'RSEQ preview unavailable: {error}',
                        }
                    )
                initial = float(clip['params'].get('initial_time') or 0.0)
                again = managed.repeats(clip, registry)
                segments[actor_id].append(
                    {
                        'clip': clip['id'],
                        'track': track['id'],
                        'sequence': seq_name,
                        'ref': clip['params'].get('ref') or '',
                        'ref_attachment': clip['params'].get('ref_attachment') or '',
                        'use_ref_attachment': bool(clip['params'].get('use_ref_attachment')),
                        'initial_time': initial,
                        'source': _animation_source(
                            actors[actor_id],
                            actor_models[actor_id],
                            sequences,
                            seq_name,
                            base,
                            source_status['packages'],
                        ),
                        'start_time': clip['start'],
                        'end_time': clip['start'] + clip['length'],
                        'start_frame': int(round(clip['start'] * fps)),
                        'end_frame': int(round((clip['start'] + clip['length']) * fps)),
                        'rseq': info,
                        **({'loop': True} if again else {}),
                    }
                )
                if info:
                    for event in info['events']:
                        if info['duration'] > 0:
                            first = clip['start'] + event['cycle'] * info['duration'] - initial
                            passes = int((clip['length'] + initial) / info['duration']) + 1 if again else 1
                            for at in (first + n * info['duration'] for n in range(passes)):
                                if not clip['start'] - EPS <= at <= clip['start'] + clip['length'] + EPS:
                                    continue
                                events.append(
                                    {
                                        'time': at,
                                        'frame': int(round(at * fps)),
                                        'kind': 'anim_event',
                                        'clip': clip['id'],
                                        'track': track['id'],
                                        'actor': actor_id,
                                        'params': event,
                                    }
                                )

    def param(clip, spec, key):
        if key is None:
            return None
        if key in clip.get('params', {}):
            return clip['params'][key]
        return spec['params'].get(key, {}).get('default')

    lives = {aid: lifetime(a, registry) for aid, a in actors.items()}

    def alive(aid, t):
        spawn, despawn = lives[aid]
        return t >= spawn - EPS and (despawn is None or t < despawn - EPS)

    def evaluate(aid, t, cache, stop=None):
        actor = actors[aid]
        state = {
            'origin': list(actor['origin']),
            'angles': list(actor.get('angles', [0, 0, 0])),
            'visible': True,
            'model': actor_models[aid]['model'],
        }
        for clip, spec, pv in per_actor[aid]:
            if clip is stop or clip['start'] > t + EPS:
                break
            kind, local = pv['kind'], t - clip['start']
            if kind in ('translate', 'rotate'):
                if clip['id'] not in cache:
                    cache[clip['id']] = evaluate(aid, clip['start'], cache, clip)
                begin = cache[clip['id']]
                f = _profile(
                    local,
                    clip['length'],
                    param(clip, spec, pv.get('accel')) or 0.0,
                    param(clip, spec, pv.get('decel')) or 0.0,
                )
                target = param(clip, spec, pv['target'])
                if kind == 'translate':
                    state['origin'] = [a + (b - a) * f for a, b in zip(begin['origin'], target)]
                else:
                    state['angles'] = _lerp_angles(begin['angles'], target, f)
            elif kind == 'snap' or (kind == 'animation' and pv.get('snap_origin')):
                for key, field in (
                    ('origin', pv.get('origin') or pv.get('snap_origin')),
                    ('angles', pv.get('angles') or pv.get('snap_angles')),
                ):
                    value = param(clip, spec, field)
                    if value is not None:
                        state[key] = list(value)
            elif kind == 'visibility':
                state['visible'] = pv['visible']
            elif kind == 'model':
                state['model'] = param(clip, spec, pv['model'])
        return state

    actors_out = []
    for aid in actors:
        per_actor[aid].sort(key=lambda row: (row[0]['start'], row[0]['id']))
        cache, origins, angles, visible, models = {}, [], [], [], []
        for frame in range(count):
            state = evaluate(aid, frame / fps, cache)
            origins.append([round(v, 4) for v in state['origin']])
            angles.append([round(v, 4) for v in state['angles']])
            visible.append(state['visible'] and alive(aid, frame / fps))
            models.append(state['model'])
        # The idle sequence an actor holds from each set-idle clip until the next one (the end of the sequence).
        idle = sorted(idles[aid], key=lambda row: (row['start_time'], row['clip']))
        for i, row in enumerate(idle):
            row['end_time'] = idle[i + 1]['start_time'] if i + 1 < len(idle) else duration
            row['end_frame'] = int(round(row['end_time'] * fps))
        # The move animation an actor plays during each movement clip whose preview uses it: the latest
        # set-move clip at or before the movement start; after the movement the idle (or default) sequence holds.
        moves = sorted(move_anims[aid])
        move_segments = []
        for clip, spec, pv in per_actor[aid]:
            if not pv.get('uses_move_anim'):
                continue
            chosen = [m for m in moves if m[0] <= clip['start'] + EPS]
            if not chosen:
                continue
            _, anim_clip, seq_name = chosen[-1]
            move_segments.append(
                {
                    'clip': clip['id'],
                    'anim_clip': anim_clip,
                    'sequence': seq_name,
                    'start_time': clip['start'],
                    'end_time': clip['start'] + clip['length'],
                    'start_frame': int(round(clip['start'] * fps)),
                    'end_frame': int(round((clip['start'] + clip['length']) * fps)),
                    'source': _animation_source(
                        actors[aid], actor_models[aid], sequences, seq_name, base, source_status['packages']
                    ),
                }
            )
        # Parent links over time: the authored link, then each parent / clear parent clip.
        link = (actors[aid].get('parent') or '', actors[aid].get('attachment', ''))
        parent_changes = [{'frame': 0, 'parent': link[0], 'attachment': link[1]}]
        for clip, spec, pv in per_actor[aid]:
            if pv['kind'] == 'parent':
                parent_changes.append(
                    {
                        'frame': int(round(clip['start'] * fps)),
                        'parent': param(clip, spec, pv.get('parent')) or '',
                        'attachment': param(clip, spec, pv.get('attachment')) or '',
                    }
                )
        changes = [{'frame': i, 'model': m} for i, m in enumerate(models) if i == 0 or m != models[i - 1]]
        actors_out.append(
            {
                'id': aid,
                'classname': actors[aid]['classname'],
                'origin': origins,
                'angles': angles,
                'visible': visible,
                'model': actor_models[aid],
                'model_changes': changes,
                'parent_changes': parent_changes,
                'animation_segments': segments[aid],
                'idle_segments': idle,
                'move_segments': move_segments,
                'lifetime': {'spawn': lives[aid][0], 'despawn': lives[aid][1]},
            }
        )
    camera_out = None
    if any(pv for _, pv, _ in camera):
        camera.sort(key=lambda row: (row[0]['start'], row[0]['id']))
        previous = previous_clips(seq, registry)
        by_id = {clip['id']: (clip, pv, spec) for clip, pv, spec in camera}
        fixed = {r['id']: r for table in ('triggers', 'skit_nodes') for r in seq.get(table, [])}
        paths, caches = {}, {}

        def target_at(target, t):
            if target in actors:
                gone = any(spec.get('ends_lifetime') and clip['start'] <= t + EPS for clip, spec, _ in per_actor[target])
                return evaluate(target, t, caches.setdefault(target, {})) if alive(target, t) and not gone else None
            row = fixed.get(target)
            return {'origin': row['origin'], 'angles': row.get('angles', [0, 0, 0])} if row else None

        def follow_at(clip, spec, t):
            """The camera at t; None from the moment the actor is gone. Same steps as Follow in the exported script."""
            if clip['id'] not in paths:
                settings, start, end = follow_settings(clip, spec), clip['start'], clip['start'] + clip['length']
                first = int(math.floor(start * fps + EPS)) + 1
                times = [start] + [f / fps for f in range(first, count) if f / fps < end - EPS]
                path, point, yaw = [], None, 0.0
                for i, now in enumerate(times):
                    state = target_at(settings['actor'], now)
                    if state is None:
                        path.append((now, None))
                        break
                    if point is None:
                        point, yaw = list(state['origin']), state['angles'][1]
                    else:
                        passed = now - times[i - 1]
                        part = passed / (passed + settings['smoothing'])
                        point = [a + (b - a) * part for a, b in zip(point, state['origin'])]
                        yaw = _lerp_angles([yaw], [state['angles'][1]], part)[0]
                    path.append((now, dict(follow_place(settings, point, yaw), target=settings['actor'], time=now)))
                paths[clip['id']] = path
            return next(place for now, place in reversed(paths[clip['id']]) if now <= t + EPS)

        def camera_at(clip, pv, spec, t):
            if pv.get('follow'):
                return follow_at(clip, spec, t)
            place = {'origin': clip['params'][pv['origin']], 'angles': clip['params'][pv['angles']]}
            prior = previous.get(clip['id'])
            if pv.get('accel') is not None and prior:
                row = by_id[prior['id']]
                if row[1].get('follow'):  # wherever it is by then, also after its actor is gone
                    follow_at(row[0], row[2], clip['start'])
                    reached = [p for now, p in paths[prior['id']] if p and now <= clip['start'] + EPS]
                    begin = reached[-1] if reached else None
                else:
                    begin = camera_at(*row, math.inf)
                if begin:
                    f = _profile(
                        t - clip['start'],
                        clip['length'],
                        clip['params'].get(pv['accel'], 0.0),
                        clip['params'].get(pv['decel'], 0.0),
                    )
                    place = {
                        'origin': [x + (y - x) * f for x, y in zip(begin['origin'], place['origin'])],
                        'angles': _lerp_angles(begin['angles'], place['angles'], f),
                    }
            return place

        camera_out = []
        for frame in range(count):
            t, current = frame / fps, None
            shot = next((row for row in reversed(camera) if row[0]['start'] <= t + EPS), None)
            place = camera_at(*shot, t) if shot and shot[1] else None
            if place:
                current = {
                    'clip': shot[0]['id'],
                    'origin': [round(v, 4) for v in place['origin']],
                    'angles': [round(v, 4) for v in place['angles']],
                }
                if 'target' in place:
                    current.update(follow=place['target'], follow_time=place['time'])
            camera_out.append(current)
    events.sort(key=lambda e: (e['time'], e.get('clip') or ''))
    return {
        'schema': 'rut-sequence-preview-v1',
        'name': seq['name'],
        'fps': fps,
        'duration': duration,
        'frame_count': count,
        'actors': actors_out,
        'camera': camera_out,
        'events': events,
        'markers': [
            {'id': m['id'], 'time': m['time'], 'frame': int(round(m['time'] * fps)), 'label': m.get('label', '')}
            for m in seq.get('markers', [])
        ],
        'skit_nodes': [
            {'id': n['id'], 'origin': n['origin'], 'angles': n.get('angles', [0, 0, 0])}
            for n in seq.get('skit_nodes', [])
        ],
        'triggers': [
            {'id': t['id'], 'classname': t['classname'], 'origin': t['origin'], 'angles': t.get('angles', [0, 0, 0])}
            for t in seq.get('triggers', [])
        ],
        'notes': notes,
        'project_dir': str(base),
        'sources': source_status,
        'scope': 'Transforms from authored clips (trapezoid profile for timed moves); AI navigation and physics are not simulated. Parenting and reference animations are resolved from model poses by the viewport.',
    }


# ---------------------------------------------------------------- inspect / CLI


def inspect(seq, registry, evidence, *, game_roots=()):
    support = registry_support(registry, evidence)
    rule = registry['actor_models']['aisettings']
    roots = assets_api.game_roots(game_roots)
    settings, folders = assets_api.load_settings(rule, roots) if roots else ({}, [])
    out = {
        'schema': 'rut-sequence-inspect-v1',
        'registry': {
            'clip_types': [
                {
                    'type': k,
                    'label': v.get('label', k),
                    'group': v.get('group'),
                    'receiver': v.get('receiver', 'any'),
                    'actor_categories': v.get('actor_categories'),
                    'help': v.get('help', ''),
                    'params': v.get('params', {}),
                    'preview': v.get('preview'),
                    'support': support['clip_types'][k],
                }
                for k, v in registry['clip_types'].items()
            ],
            'start_modes': {
                k: {'label': v.get('label', k), 'help': v.get('help', ''), 'requires': v.get('requires')}
                for k, v in registry['start_modes'].items()
            },
            'entity_modes': list(ENTITY_MODES),
            'entity_mode_names': registry.get('entity_modes', {}),
            'entity_kinds': {
                k: {'label': v.get('label', k), 'help': v.get('help', '')} for k, v in registry['entities'].items()
            },
            **{
                key: registry.get(key, {})
                for key in ('fields', 'clip_fields', 'groups', 'receivers', 'menus', 'categories', 'display_names')
            },
            'runtime_entities': support['runtime_entities'],
            'param_types': registry['param_types'],
            'asset_kinds': registry['asset_kinds'],
            'actor_fields': registry.get('actor_fields', {}),
            'actor_lifetime': registry.get('actor_lifetime', {}),
            'preview_playback': registry.get('preview_playback', {}),
        },
        'entity_classes': [
            {'classname': k, **{f: v[f] for f in ('native_class', 'category')}}
            for k, v in sorted(evidence.classes.items())
        ],
        'npc_settings': {
            'game_roots': [str(r) for r in roots],
            'folders': folders,
            'settings': assets_api.settings_summary(rule, settings),
        },
        'actor_catalog': catalog_api.build(evidence, settings, folders, character_rule=rule),
        'evidence': evidence.sources,
    }
    if seq is not None:
        tracks = seq.get('tracks', [])
        out['sequence'] = {
            'name': seq.get('name'),
            'fps': seq.get('fps'),
            'duration': seq.get('duration'),
            'actors': len(seq.get('actors', [])),
            'tracks': len(tracks),
            'clips': sum(len(t.get('clips', [])) for t in tracks),
            'skit_nodes': len(seq.get('skit_nodes', [])),
            'triggers': len(seq.get('triggers', [])),
            'markers': len(seq.get('markers', [])),
            'sha256': digest(seq),
        }
        out['project'] = seq
    return out


def parser():
    p = argparse.ArgumentParser(prog='sequence')
    p.add_argument('action', choices=['new', 'inspect', 'validate', 'export', 'install', 'preview-data', 'schema'])
    p.add_argument('--game', type=Path, help='install: game folder (its mods folder receives the scene mod)')
    p.add_argument('--input', type=Path, help='*.rutseq.json project')
    p.add_argument(
        '--output', type=Path, help='new: project path; schema/preview-data/validate/inspect: optional JSON output'
    )
    p.add_argument('--out', type=Path, help='export directory')
    p.add_argument('--name', default='new_sequence')
    p.add_argument('--fps', type=float)
    p.add_argument('--duration', type=float)
    p.add_argument(
        '--evidence', type=Path, help='Evidence root (default RESOURCE_SEQUENCE_EVIDENCE or retained references)'
    )
    p.add_argument(
        '--code-constants', type=Path, help='Engine code constants file (codeconsts_server.txt) to check const params'
    )
    p.add_argument('--registry', type=Path)
    p.add_argument('--locator-cache', type=Path, help='Asset locator cache (default beside the native host)')
    p.add_argument('--no-locator', action='store_true', help='Skip asset lookup (reported as unchecked)')
    p.add_argument(
        '--entities',
        choices=ENTITY_MODES,
        default='auto',
        help='Entity placement: auto = runtime creation, entity file only for items that need it (default); never = script only; always = all in the entity file',
    )
    p.add_argument(
        '--game-root',
        type=Path,
        action='append',
        default=[],
        help='Game or mod root with scripts/aisettings (repeatable, later roots override; default RESOURCE_SEQUENCE_GAME_ROOT)',
    )
    p.add_argument(
        '--project-dir',
        type=Path,
        help='Directory relative preview paths resolve against (default: the --input folder)',
    )
    p.add_argument('--allow-errors', action='store_true', help='export: write files even when validation has errors')
    return p


def main(args):
    opts = parser().parse_args(args)
    registry = load_registry(opts.registry)
    if opts.action == 'schema':
        result = json_schema(registry)
    elif opts.action == 'new':
        seq = new_sequence(opts.name, fps=opts.fps or 30.0, duration=opts.duration or 10.0, registry=registry)
        if opts.output:
            save_sequence(seq, opts.output)
        result = seq
    else:
        game_roots = list(opts.game_root) + ([opts.game] if opts.game else [])
        evidence = evidence_api.load(opts.evidence, code_constants=opts.code_constants, game_roots=game_roots)
        seq = load_sequence(opts.input) if opts.input else None
        if opts.action != 'inspect' and seq is None:
            raise ValueError('--input is required for ' + opts.action)
        if opts.action == 'inspect':
            result = inspect(seq, registry, evidence, game_roots=opts.game_root)
        elif opts.action == 'validate':
            result = validate(
                seq,
                registry,
                evidence,
                entity_mode=opts.entities,
                locator=not opts.no_locator,
                locator_cache=opts.locator_cache,
            )
        elif opts.action == 'export':
            if not opts.out:
                raise ValueError('--out is required for export')
            result = export(
                seq,
                registry,
                evidence,
                opts.out,
                entity_mode=opts.entities,
                locator=not opts.no_locator,
                locator_cache=opts.locator_cache,
                allow_errors=opts.allow_errors,
                game_roots=game_roots,
            )
        elif opts.action == 'install':
            if not opts.game:
                raise ValueError('--game is required for install')
            result = install(
                seq,
                registry,
                evidence,
                opts.game,
                entity_mode=opts.entities,
                locator=not opts.no_locator,
                locator_cache=opts.locator_cache,
            )
        else:
            shown, left_out, check = previewable(seq, registry, evidence)
            if shown is None:
                result = {'schema': 'rut-sequence-preview-v1', 'ok': False, 'validation': check}
            else:
                result = preview_data(
                    shown,
                    registry,
                    fps=opts.fps,
                    base=opts.project_dir or opts.input.parent,
                    game_roots=opts.game_root,
                    locator=not opts.no_locator,
                    locator_cache=opts.locator_cache,
                )
                result['ok'] = True
                result['left_out'] = left_out
    text = json.dumps(result, ensure_ascii=True)
    if opts.output and opts.action != 'new':
        opts.output.parent.mkdir(parents=True, exist_ok=True)
        opts.output.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
        print(json.dumps({'ok': result.get('ok', True), 'output': str(opts.output)}))
    else:
        print(text)
    return 1 if opts.action in ('validate', 'export', 'install', 'preview-data') and result.get('ok') is False else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
