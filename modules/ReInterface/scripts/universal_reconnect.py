"""ReConnect module backend: author S3 (R5Valkyrie) use prompts and their gameplay.

A *.rutinteract.json document becomes 1 SDK mod (mod.vdf, scripts.rson, generated Squirrel,
UTF-16 localization). Contract: research/interact_module.md. Docs: docs/RECONNECT.md.

Engine ground truth (read-only, DEVSDKBUILD/platform/scripts/vscripts):
- sh_codecallbacks.gnut CodeCallback_OnUseEntity: handlers get (ent, player, useInputFlags);
  USE_INPUT_DEFAULT / USE_INPUT_LONG / USE_INPUT_ALT. cfg/config_default_pc.cfg binds
  e = "+use; +use_long", x = "+use_alt", so 1 key press carries tap and hold.
- sh_extended_use.gnut ExtendedUse/ExtendedUseSettings: timed hold, client RUI
  ui/extended_use_hint.rpak with DefaultExtendedUseRui, failureFunc on the server only,
  exclusiveUse restores usability on success unless setUsableOnSuccess is false.
- client/cl_codecallbacks.gnut AddEntityCallback_GetUseEntOverrideText: per-entity prompt
  text, "" falls back to SetUsePrompts, " " blanks it (ExtendedUseTextOverride).
- SDK mod init: <CodeCallback|ClientCodeCallback>_<mod id, "." -> "_">_ModInit (universal_mod_files).
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import argparse
import hashlib
import json
import math
import re
import shutil
import sys
from pathlib import Path

import rut_scratch
import universal_mod_files as modfiles

FORMAT = 'rutinteract'
VERSION = 1
SLOTS = ('tap', 'hold', 'alt')
PLACES = ('spawn', 'map')
# SetUsableByGroup values used by the stock scripts.
GROUPS = ('pilot', 'owner pilot', 'friendlies pilot', 'enemies pilot', 'enemies')
# Document "prio" is an index into the engine's usable priority constants.
PRIORITIES = ('USABLE_PRIORITY_LOW', 'USABLE_PRIORITY_MEDIUM', 'USABLE_PRIORITY_HIGH')
# Prompt placeholders each slot is triggered by (sh_survival_loot.gnut SURVIVAL_BuildStringForAction).
SLOT_KEYS = {'tap': ('%use%', '%&use%'), 'hold': ('%use_long%', '%&use_long%'), 'alt': ('%use_alt%', '%&use_alt%')}
# The progress RUI of the stock hold actions, filled by the stock DefaultExtendedUseRui (sh_extended_use.gnut).
HOLD_RUI = 'ui/extended_use_hint.rpak'
# The progress RUI of the stock hold actions that show a picture.
HOLD_PICTURE_RUI = 'ui/health_use_progress.rpak'
# Defaults that come from the game: ExtendedUseSettings.duration = 1.0; 0.3 s is the stock
# tap/hold split for loot swaps, death boxes and the zipline panel.
DEFAULT_HOLD = 1.0
DEFAULT_TAP_WINDOW = 0.3
DEFAULT_TAP_TEXT = '#PRESS_TO_ACTIVATE_GENERIC'
DEFAULT_CLASS = 'prop_dynamic'
# Map entity lump id, as read by tfc_environment (Source/rBSP lump 0 = entities).
ENTITY_LUMP = 0

IDENT = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')
ITEM_ID = re.compile(r'[a-z][a-z0-9_]*')
SIMPLE = re.compile(r'[^\s"\\]+')  # sound aliases, assets, sequences, script names, loot refs
CLASSNAME = re.compile(r'[A-Za-z_][A-Za-z0-9_]*')
NUMBER = r'[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?'
VEC = re.compile(rf'\s*({NUMBER})\s*,\s*({NUMBER})\s*,\s*({NUMBER})\s*')


# ---------------------------------------------------------------- value kinds


def _vec(text):
    match = VEC.fullmatch(text or '')
    if not match:
        raise ValueError('Enter 3 numbers with commas between them, for example 0,0,64')
    values = [float(v) for v in match.groups()]
    if not all(math.isfinite(v) for v in values):
        raise ValueError('The 3 numbers are too large')
    return values


def _seconds(text):
    try:
        value = float(text)
    except ValueError:
        raise ValueError('Enter the time as a number of seconds') from None
    if not math.isfinite(value) or value <= 0:
        raise ValueError('The time must be more than 0 seconds')
    return value


def _simple(text, what):
    text = (text or '').strip()
    if not SIMPLE.fullmatch(text):
        raise ValueError(f'Enter a {what} without spaces, quotes or backslashes')
    return text


def _parts(value, low, high):
    parts = [p.strip() for p in (value or '').split(';')]
    if not low <= len(parts) <= high:
        raise ValueError(f'Enter {low} to {high} values with a semicolon between them')
    return parts


def parse_door(value):
    parts = [p.strip() for p in (value or 'toggle').split(':', 1)]
    mode = parts[0] or 'toggle'
    if mode not in DOOR_MODES:
        raise ValueError('Start with 1 of these words: ' + ', '.join(DOOR_MODES))
    return {'mode': mode, 'target': _simple(parts[1], 'script name') if len(parts) > 1 and parts[1] else ''}


def parse_move(value):
    parts = _parts(value, 1, 2)
    return {'offset': _vec(parts[0]), 'seconds': _seconds(parts[1]) if len(parts) > 1 else DEFAULT_HOLD}


def parse_zip(value):
    parts = _parts(value, 2, 3)
    start, end = _vec(parts[0]), _vec(parts[1])
    if start == end:
        raise ValueError('The zipline starts and ends at the same place. Change 1 of the 2 positions')
    return {'start': start, 'end': end, 'seconds': _seconds(parts[2]) if len(parts) > 2 else None}


def parse_spawn(value):
    parts = _parts(value, 1, 2)
    return {'ref': _simple(parts[0], 'loot name'), 'offset': _vec(parts[1]) if len(parts) > 1 else None}


def parse_text(value):
    if not (value or '').strip():
        raise ValueError('Write the message that players see')
    return {'text': value}


def parse_identifier(value):
    value = (value or '').strip()
    if not IDENT.fullmatch(value):
        raise ValueError('Enter the function name only, without brackets or spaces')
    return {'name': value}


DOOR_MODES = ('toggle', 'open', 'close', 'lock', 'unlock')

# Action registry. To add an action type, add an entry: parse(value) -> fields,
# code(fields, names) -> Squirrel lines run on the server with `ent` and `player` in scope,
# apis = engine/script functions it calls (verified by verify_apis), helper = shared helper it needs.
ACTIONS = {
    'door': {
        'parse': parse_door,
        'helper': 'doors',
        'apis': ['IsDoor', 'IsDoorOpen', 'OpenDoor', 'CloseDoor', 'IsCodeDoor', 'SetDoorLocked', 'SetUsePrompts', 'GetEntArrayByScriptName'],
    },
    'sound': {'parse': lambda v: {'alias': _simple(v, 'sound name')}, 'apis': ['EmitSoundOnEntity']},
    'fx': {
        'parse': lambda v: {'asset': _simple(v, 'particle effect name')},
        'apis': ['StartParticleEffectInWorld', 'GetParticleSystemIndex', 'PrecacheParticleSystem'],
    },
    'anim': {'parse': lambda v: {'sequence': _simple(v, 'sequence name')}, 'apis': ['PlayAnim']},
    'move': {'parse': parse_move, 'helper': 'move', 'apis': ['CreateScriptMover', 'SetParent', 'NonPhysicsMoveTo']},
    'spawn': {'parse': parse_spawn, 'apis': ['SpawnGenericLoot', 'GetBoundingMaxs']},
    'zip': {'parse': parse_zip, 'apis': ['CreateZipline', 'DeployZipline', 'VectorToAngles']},
    'message': {'parse': parse_text, 'apis': ['Dev_PrintMessage']},
    'function': {'parse': parse_identifier, 'apis': []},
}

# Functions the item template itself calls.
CORE_APIS = [
    'AddCallback_EntitiesDidLoad',
    'AddCreateCallback',
    'AddCallback_OnUseEntity_ClientServer',
    'AddEntityCallback_GetUseEntOverrideText',
    'IsBitFlagSet',
    'ExtendedUse',
    'DefaultExtendedUseRui',
    'CreateEntity',
    'SetValueForModelKey',
    'SetOrigin',
    'SetAngles',
    'DispatchSpawn',
    'PrecacheModel',
    'SetScriptName',
    'GetScriptName',
    'GetEntArrayByScriptName',
    'SetUsable',
    'UnsetUsable',
    'SetUsableByGroup',
    'SetUsableFOVByDegrees',
    'SetUsablePriority',
    'SetUsableDistanceOverride',
    'SetUsePrompts',
    'AddUsableValue',
    'Localize',
    'IsLobby',
    'GetMapName',
    'IsInputCommandHeld',
    'IsAlive',
    'Time',
]


# ---------------------------------------------------------------- document


def item_defaults():
    return {
        'name': '',
        'id': '',
        'place': 'map',
        'classname': DEFAULT_CLASS,
        'model': '',
        'target': '',
        'pos': [0, 0, 0],
        'ang': [0, 0, 0],
        'group': GROUPS[0],
        'dist': 0,
        'fov': 0,
        'prio': 0,
        'cooldown': 0,
        'single': False,
        'tap': {'on': False, 'text': '', 'actions': []},
        'hold': {
            'on': False,
            'text': '',
            'busy': '',
            'duration': DEFAULT_HOLD,
            'tapWindow': DEFAULT_TAP_WINDOW,
            'icon': '',  # no picture: the hold looks like the game's own holds
            'lockMovement': False,
            'holster': False,
            'exclusive': False,
            'loopSound': '',
            'doneSound': '',
            'actions': [],
        },
        'alt': {'on': False, 'text': '', 'actions': []},
    }


def new_doc(mod='RUT.Interact'):
    return {'format': FORMAT, 'version': VERSION, 'mod': mod, 'map': '', 'items': []}


def load_doc(path):
    data = json.loads(Path(path).read_text(encoding='utf-8-sig'))
    if not isinstance(data, dict):
        raise ValueError('This is not a prompts file')
    return data


def save_doc(doc, path):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(doc, indent=2) + '\n', encoding='utf-8')


def _merged(item):
    """Item with every contract field present (missing fields take their defaults)."""
    out = item_defaults()
    if not isinstance(item, dict):
        return out
    for key, value in item.items():
        if key in SLOTS and isinstance(value, dict):
            out[key] = {**out[key], **value}
        else:
            out[key] = value
    return out


# ---------------------------------------------------------------- validation


class Report:
    def __init__(self):
        self.errors, self.warnings = [], []

    def error(self, item, field, message):
        self.errors.append({'item': item, 'field': field, 'message': message})

    def warn(self, item, field, message):
        self.warnings.append({'item': item, 'field': field, 'message': message})


def _finite(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _check_text(text, rep, index, field):
    if not isinstance(text, str):
        rep.error(index, field, 'This text cannot be read. Type it again')
        return False
    if '\0' in text:
        rep.error(index, field, 'This text has an unreadable character in it. Type it again')
        return False
    if text.startswith('#') and not re.fullmatch(r'#[A-Za-z0-9_]+', text):
        rep.error(
            index, field, 'After # only letters, digits and _ are allowed. The game looks up its own text by that name'
        )
        return False
    return True


def validate(doc):
    """Return (report, plan). plan holds parsed items used by the generator."""
    rep = Report()
    plan = {'items': []}
    if not isinstance(doc, dict):
        rep.error(-1, '', 'This is not a prompts file')
        return rep, plan
    if doc.get('format') != FORMAT:
        rep.error(-1, 'format', 'This is not a prompts file. Open one that ReConnect saved')
    if doc.get('version') != VERSION:
        rep.error(
            -1, 'version', f'This file was saved in another version of the format. This RUT reads version {VERSION}'
        )
    mod = doc.get('mod')
    error = modfiles.mod_id_error(mod)
    if error:
        rep.error(-1, 'mod', error)
    level = doc.get('map', '') or ''
    if not isinstance(level, str) or (level and not SIMPLE.fullmatch(level)):
        rep.error(-1, 'map', 'Enter a map name without spaces or quotes, or leave Attach to empty for every map')
    plan['map'] = level if isinstance(level, str) else ''
    items = doc.get('items')
    if not isinstance(items, list):
        rep.error(-1, 'items', 'The list of prompts in this file cannot be read')
        return rep, plan
    if not items:
        rep.warn(-1, 'items', 'There are no prompts yet. Choose New to add one')
    ids, script_names = set(), {}
    for index, raw in enumerate(items):
        if not isinstance(raw, dict):
            rep.error(index, '', 'This prompt cannot be read. Delete it and make it again')
            continue
        item = _merged(raw)
        parsed = {'index': index, 'item': item, 'slots': {}}
        if not isinstance(item['name'], str) or not item['name'].strip():
            rep.error(index, 'name', 'Enter a name for this prompt')
        iid = item['id']
        if not isinstance(iid, str) or not ITEM_ID.fullmatch(iid):
            rep.error(index, 'id', 'The script id must start with a small letter and may use only a-z, 0-9 and _')
        elif iid in ids:
            rep.error(index, 'id', f'Another prompt already has the script id {iid}. Change 1 of them')
        else:
            ids.add(iid)
        place = item['place']
        if place not in PLACES:
            rep.error(index, 'place', 'Choose Spawn model or Map entity under Source')
        if not isinstance(item['classname'], str) or not CLASSNAME.fullmatch(item['classname']):
            rep.error(index, 'classname', f'Enter a class, for example {DEFAULT_CLASS}')
        elif place == 'spawn' and item['classname'] != DEFAULT_CLASS:
            rep.error(
                index, 'classname', f'A spawned model always has the class {DEFAULT_CLASS}. Change Class back to it'
            )
        target = item['target']
        if target and (not isinstance(target, str) or not SIMPLE.fullmatch(target)):
            rep.error(index, 'target', 'A script name cannot contain spaces, quotes or backslashes')
        elif place == 'map' and not target:
            rep.error(index, 'target', 'Enter the script name of the map entity, or set Source to Spawn model')
        if place == 'spawn':
            model = item['model']
            if not isinstance(model, str) or not SIMPLE.fullmatch(model or ''):
                rep.error(index, 'model', 'Enter the path of the model to spawn, without spaces or quotes')
            elif not model.endswith('.rmdl'):
                rep.warn(index, 'model', 'Season 3 models end in .rmdl. Check the path')
            for field in ('pos', 'ang'):
                vec = item[field]
                if not (isinstance(vec, list) and len(vec) == 3 and all(_finite(v) for v in vec)):
                    rep.error(index, field, 'Enter 3 numbers')
        if item['group'] not in GROUPS:
            rep.error(index, 'group', 'Choose who can use it from the list')
        for field in ('dist', 'fov', 'cooldown'):
            if not _finite(item[field]) or item[field] < 0:
                rep.error(index, field, 'Enter a number of 0 or more')
        prio = item['prio']
        if not _finite(prio) or prio != int(prio) or not 0 <= prio < len(PRIORITIES):
            rep.error(index, 'prio', 'Choose a priority from the list')
        if not isinstance(item['single'], bool):
            rep.error(index, 'single', 'Turn Single use on or off again')
        enabled = [slot for slot in SLOTS if isinstance(item[slot], dict) and item[slot].get('on') is True]
        if not enabled:
            rep.error(index, 'tap', 'Turn on at least 1 of Press, Hold or Alternate')
        for slot in SLOTS:
            spec = item[slot]
            if not isinstance(spec, dict) or not isinstance(spec.get('on'), bool):
                rep.error(index, slot, 'Turn this key press on or off again')
                continue
            if not spec['on']:
                continue
            text = spec.get('text', '')
            if _check_text(text, rep, index, slot + '.text'):
                if not text.strip():
                    rep.error(index, slot + '.text', 'Write the prompt text that players see')
                elif not text.startswith('#') and not any(key in text for key in SLOT_KEYS[slot]):
                    rep.warn(
                        index,
                        slot + '.text',
                        f'The prompt does not show its key. Write {SLOT_KEYS[slot][0]} where the key should appear',
                    )
            actions = spec.get('actions')
            if not isinstance(actions, list):
                rep.error(index, slot + '.actions', 'The actions cannot be read. Remove them and add them again')
                actions = []
            parsed_actions = []
            for number, action in enumerate(actions):
                where = f'{slot}.actions[{number}]'
                if not isinstance(action, dict) or action.get('type') not in ACTIONS:
                    rep.error(index, where + '.type', 'Choose an action from the list')
                    continue
                value = action.get('value', '')
                if not isinstance(value, str):
                    rep.error(index, where + '.value', 'This value cannot be read. Type it again')
                    continue
                try:
                    fields = ACTIONS[action['type']]['parse'](value)
                except ValueError as exc:
                    rep.error(index, where + '.value', str(exc))
                    continue
                parsed_actions.append((action['type'], fields))
            if not actions:
                rep.warn(
                    index, slot + '.actions', 'No actions yet, so using the object does nothing. Choose Add action'
                )
            parsed['slots'][slot] = parsed_actions
            if slot == 'hold':
                for field in ('duration', 'tapWindow'):
                    if not _finite(spec.get(field)) or spec.get(field) <= 0:
                        rep.error(index, 'hold.' + field, 'Enter a time of more than 0 seconds')
                if (
                    'tap' in enabled
                    and _finite(spec.get('tapWindow'))
                    and _finite(spec.get('duration'))
                    and spec['tapWindow'] >= spec['duration']
                ):
                    rep.error(
                        index,
                        'hold.tapWindow',
                        'Tap window must be shorter than Hold for, or a press can never be told from a hold',
                    )
                icon = spec.get('icon')
                if not isinstance(icon, str) or (icon and not SIMPLE.fullmatch(icon)):
                    rep.error(index, 'hold.icon', 'The picture path cannot contain spaces or quotes')
                for field in ('lockMovement', 'holster', 'exclusive'):
                    if not isinstance(spec.get(field), bool):
                        rep.error(index, 'hold.' + field, 'Turn this setting on or off again')
                busy = spec.get('busy', '')
                _check_text(busy, rep, index, 'hold.busy')
                for field in ('loopSound', 'doneSound'):
                    sound = spec.get(field, '')
                    if sound and (not isinstance(sound, str) or not SIMPLE.fullmatch(sound)):
                        rep.error(index, 'hold.' + field, 'A sound name cannot contain spaces or quotes')
        name = _script_name(doc, item) if isinstance(iid, str) and ITEM_ID.fullmatch(iid or '') else None
        if name:
            key = (name, item['classname'])
            if key in script_names:
                rep.error(
                    index,
                    'target',
                    f'{script_names[key]} already uses the script name {name}. Change or delete 1 of them',
                )
            script_names.setdefault(key, item['name'])
        plan['items'].append(parsed)
    return rep, plan


# ---------------------------------------------------------------- names


def _camel(text):
    return ''.join(part[:1].upper() + part[1:] for part in text.split('_') if part)


def names(doc):
    mod = doc['mod']
    prefix = modfiles.normalized_mod_id(mod)
    lower = prefix.lower()
    return {
        'prefix': prefix,
        'lower': lower,
        'token': prefix.upper(),
        'shared': f'{lower}_interact_shared.gnut',
        'init': f'{lower}_interact_init.gnut',
        'localization': f'resource/{lower}_english.txt',
    }


def _script_name(doc, item):
    if item.get('target'):
        return item['target']
    if not isinstance(doc.get('mod'), str):
        return None
    return modfiles.normalized_mod_id(doc['mod']).lower() + '_' + item['id']


# ---------------------------------------------------------------- Squirrel


def sq_str(text):
    return (
        '"'
        + str(text)
        .replace('\\', '\\\\')
        .replace('"', '\\"')
        .replace('\r', '')
        .replace('\n', '\\n')
        .replace('\t', '\\t')
        + '"'
    )


def sq_num(value):
    value = float(value)
    return repr(int(value)) if value == int(value) and abs(value) < 1e15 else repr(value)


def sq_float(value):
    text = sq_num(value)
    return text if any(ch in text for ch in '.e') else text + '.0'


def sq_vec(values):
    return '< ' + ', '.join(sq_num(v) for v in values) + ' >'


def sq_bool(value):
    return 'true' if value else 'false'


def _action_lines(kind, fields, n):
    p = n['prefix']
    if kind == 'door':
        call = {
            'open': ['\t\tOpenDoor( door, null )'],
            'close': ['\t\tCloseDoor( door, null )'],
            'lock': [f'\t\t{p}_LockDoor( door, true )'],
            'unlock': [f'\t\t{p}_LockDoor( door, false )'],
            'toggle': [
                '\t{',
                '\t\tif ( IsDoorOpen( door ) )',
                '\t\t\tCloseDoor( door, null )',
                '\t\telse',
                '\t\t\tOpenDoor( door, null )',
                '\t}',
            ],
        }[fields['mode']]
        if fields['mode'] == 'toggle':
            call = [line[1:] if line.startswith('\t\t') and line.strip() in ('{', '}') else line for line in call]
        return [f'\tforeach ( entity door in {p}_Doors( ent, {sq_str(fields["target"])} ) )', *call]
    if kind == 'sound':
        return [f'\tEmitSoundOnEntity( ent, {sq_str(fields["alias"])} )']
    if kind == 'fx':
        return [
            f'\tStartParticleEffectInWorld( GetParticleSystemIndex( ${sq_str(fields["asset"])} ), ent.GetOrigin(), ent.GetAngles() )'
        ]
    if kind == 'anim':
        return [f'\tthread PlayAnim( ent, {sq_str(fields["sequence"])} )']
    if kind == 'move':
        return [f'\t{p}_MoveBy( ent, {sq_vec(fields["offset"])}, {sq_float(fields["seconds"])} )']
    if kind == 'spawn':
        offset = sq_vec(fields['offset']) if fields['offset'] else '< 0, 0, ent.GetBoundingMaxs().z >'
        return [f'\tSpawnGenericLoot( {sq_str(fields["ref"])}, ent.GetOrigin() + {offset}, < -1, -1, -1 >, 1 )']
    if kind == 'zip':
        start, end = sq_vec(fields['start']), sq_vec(fields['end'])
        if fields['seconds'] is None:
            return [f'\tCreateZipline( {start}, {end} )']
        return [
            f'\tthread DeployZipline( {sq_float(fields["seconds"])}, {start}, {end}, false, VectorToAngles( {end} - {start} ) )'
        ]
    if kind == 'message':
        return [f'\tDev_PrintMessage( player, {sq_str(fields["text"])} )']
    if kind == 'function':
        return [f'\t{fields["name"]}( ent, player )']
    raise ValueError('This version of RUT does not know the action ' + kind)


def _prompt(doc, parsed, n):
    """Localization tokens and prompt wiring for 1 item."""
    item = parsed['item']
    base = f'{n["token"]}_{item["id"].upper()}'
    own, lines = {}, []
    for slot in SLOTS:
        if slot not in parsed['slots']:
            continue
        text = item[slot]['text']
        if text.startswith('#'):
            lines.append((text, None))
        else:
            token = f'{base}_{slot.upper()}'
            own[token] = text
            lines.append(('#' + token, text))
    busy = ''
    if 'hold' in parsed['slots']:
        busy = item['hold'].get('busy', '') or ''
        if busy and not busy.startswith('#'):
            own[f'{base}_BUSY'] = busy
            busy = f'#{base}_BUSY'
    override = None
    if len(lines) == 1:
        static = lines[0][0]
    elif all(plain is not None for _, plain in lines):
        own[f'{base}_PROMPT'] = '\n'.join(plain for _, plain in lines)
        static = f'#{base}_PROMPT'
    else:
        static = lines[0][0]
        override = ' + "\\n" + '.join(f'Localize( {sq_str(token)} )' for token, _ in lines)
    return {
        'tokens': own,
        'static': static,
        'override': override,
        'busy': busy,
        'custom': override is not None or 'hold' in parsed['slots'],
    }


def _item_script(doc, parsed, n, level):
    item = parsed['item']
    slots = parsed['slots']
    f = f'{n["prefix"]}_{_camel(item["id"])}'
    sn = _script_name(doc, item)
    prompt = _prompt(doc, parsed, n)
    tap, hold, alt = ('tap' in slots), ('hold' in slots), ('alt' in slots)
    after = []
    if item['single']:
        after = ['\tent.UnsetUsable()']
    elif item['cooldown'] > 0:
        after = [f'\tthread {n["prefix"]}_Cooldown( ent, {sq_float(item["cooldown"])}, {f}_MakeUsable )']
    fx = sorted({fields['asset'] for actions in slots.values() for kind, fields in actions if kind == 'fx'})
    o = [
        f'// Generated by ReSource Universal Tool (ReConnect) from {doc["mod"]} item "{item["id"]}".',
        '// Edit the .rutinteract.json document and export again instead of editing this file.',
        f'global function {f}_Init',
        '',
    ]
    if tap and hold:
        o += ['#if SERVER', 'struct', '{', '\ttable<entity, float> holdStart', '} file', '#endif', '']
    guard = ['\tif ( IsLobby() )', '\t\treturn']
    if level:
        guard += [f'\tif ( GetMapName() != {sq_str(level)} )', '\t\treturn']
    o += [f'void function {f}_Init()', '{', '#if SERVER']
    if item['place'] == 'spawn':
        o.append(f'\tPrecacheModel( ${sq_str(item["model"])} )')
    o += [f'\tPrecacheParticleSystem( ${sq_str(asset)} )' for asset in fx]
    o += [
        f'\tAddCallback_EntitiesDidLoad( {f}_EntitiesDidLoad )',
        '#endif',
        '#if CLIENT',
        f'\tAddCreateCallback( {sq_str(item["classname"])}, {f}_OnCreated )',
        '#endif',
        '}',
        '',
    ]
    o += ['#if SERVER', f'void function {f}_EntitiesDidLoad()', '{', *guard]
    if item['place'] == 'spawn':
        o += [
            # The client reads the script name when the prop arrives, so it is set before the spawn. Not every game's
            # CreatePropDynamic can leave the spawn to the caller.
            '\tentity ent = CreateEntity( "prop_dynamic" )',
            f'\tent.SetValueForModelKey( ${sq_str(item["model"])} )',
            '\tent.kv.fadedist = -1',
            '\tent.kv.solid = SOLID_VPHYSICS',
            f'\tent.SetOrigin( {sq_vec(item["pos"])} )',
            f'\tent.SetAngles( {sq_vec(item["ang"])} )',
            f'\tent.SetScriptName( {sq_str(sn)} )',
            '\tDispatchSpawn( ent )',
            f'\tent.SetOrigin( {sq_vec(item["pos"])} ) // the spawn rounds the place to whole units',
            f'\t{f}_Setup( ent )',
        ]
    else:
        o += [f'\tforeach ( entity ent in GetEntArrayByScriptName( {sq_str(sn)} ) )', f'\t\t{f}_Setup( ent )']
    o += [
        '}',
        '',
        f'void function {f}_MakeUsable( entity ent )',
        '{',
        '\tent.SetUsable()',
        f'\tent.SetUsableByGroup( {sq_str(item["group"])} )',
    ]
    if item['fov'] > 0:
        o.append(f'\tent.SetUsableFOVByDegrees( {sq_float(item["fov"])} )')
    o.append(f'\tent.SetUsablePriority( {PRIORITIES[int(item["prio"])]} )')
    if item['dist'] > 0:
        o.append(f'\tent.SetUsableDistanceOverride( {sq_float(item["dist"])} )')
    o.append(f'\tent.SetUsePrompts( {sq_str(prompt["static"])}, {sq_str(prompt["static"])} )')
    if prompt['custom']:
        o.append('\tent.AddUsableValue( USABLE_CUSTOM_HINTS )')
    o += ['}', '#endif', '']
    o += [
        '#if CLIENT',
        f'void function {f}_OnCreated( entity ent )',
        '{',
        f'\tif ( ent.GetScriptName() != {sq_str(sn)} )',
        '\t\treturn',
        *guard,
        f'\t{f}_Setup( ent )',
        '}',
    ]
    if prompt['custom']:
        o += ['', f'string function {f}_PromptText( entity ent )', '{']
        if hold:
            o += ['\tif ( ent.e.isBusy )', '\t\treturn " "']
        o += [f'\treturn {prompt["override"]}' if prompt['override'] else '\treturn ""', '}']
    o += [
        '#endif',
        '',
        f'void function {f}_Setup( entity ent )',
        '{',
        '#if SERVER',
        f'\t{f}_MakeUsable( ent )',
        '#endif',
    ]
    if prompt['custom']:
        o += ['#if CLIENT', f'\tAddEntityCallback_GetUseEntOverrideText( ent, {f}_PromptText )', '#endif']
    o += [
        f'\tAddCallback_OnUseEntity_ClientServer( ent, {f}_OnUse )',
        '}',
        '',
        f'void function {f}_OnUse( entity ent, entity player, int useInputFlags )',
        '{',
    ]
    if alt:
        o += [
            '\tif ( IsBitFlagSet( useInputFlags, USE_INPUT_ALT ) )',
            '\t{',
            '#if SERVER',
            f'\t\t{f}_Alt( ent, player )',
            '#endif',
            '\t\treturn',
            '\t}',
            '',
        ]
    if hold:
        h = item['hold']
        o += [
            (
                '\t// The default bind sends +use and +use_long together; the hold decides tap or hold.'
                if tap
                else '\t// Hold only: react to the long-use input.'
            ),
            '\tif ( !IsBitFlagSet( useInputFlags, USE_INPUT_LONG ) )',
            '\t\treturn',
            '',
            '\tExtendedUseSettings settings',
            f'\tsettings.duration = {sq_float(h["duration"])}',
            '\tsettings.useInputFlag = IN_USE_LONG',
            f'\tsettings.successFunc = {f}_HoldDone',
        ]
        if tap:
            o.append(f'\tsettings.startFunc = {f}_HoldStart')
        if tap or h['exclusive']:
            o.append(f'\tsettings.failureFunc = {f}_HoldReleased')
        if h.get('loopSound'):
            o.append(f'\tsettings.loopSound = {sq_str(h["loopSound"])}')
        if h.get('doneSound'):
            o.append(f'\tsettings.successSound = {sq_str(h["doneSound"])}')
        o += [
            '#if CLIENT',
            f'\tsettings.hint = {sq_str(prompt["busy"])}',
            *(
                [
                    f'\tsettings.displayRui = ${sq_str(HOLD_PICTURE_RUI)}',
                    f'\tsettings.displayRuiFunc = {f}_HoldRui',
                    f'\tsettings.icon = ${sq_str(h["icon"])}',
                ]
                if h['icon']
                else [
                    f'\tsettings.displayRui = ${sq_str(HOLD_RUI)}',
                    '\tsettings.displayRuiFunc = DefaultExtendedUseRui',
                ]
            ),
            '#endif',
            '#if SERVER',
            f'\tsettings.holsterWeapon = {sq_bool(h["holster"])}',
            f'\tsettings.movementDisable = {sq_bool(h["lockMovement"])}',
            f'\tsettings.exclusiveUse = {sq_bool(h["exclusive"])}',
        ]
        if after or h['exclusive']:
            # ExtendedUse restores exclusive items as SetUsableByGroup( "pilot" ); the item re-applies its own settings.
            o.append('\tsettings.setUsableOnSuccess = false')
        o += ['#endif', '\tthread ExtendedUse( ent, player, settings )']
    elif tap:
        o += [
            '\tif ( !IsBitFlagSet( useInputFlags, USE_INPUT_DEFAULT ) )',
            '\t\treturn',
            '#if SERVER',
            f'\t{f}_Tap( ent, player )',
            '#endif',
        ]
    o += ['}']
    if hold and item['hold']['icon']:
        o += [
            '',
            '#if CLIENT',
            f'void function {f}_HoldRui( entity ent, entity player, var rui, ExtendedUseSettings settings )',
            '{',
            '\tRuiSetBool( rui, "isVisible", true )',
            '\tRuiSetImage( rui, "icon", settings.icon )',
            '\tRuiSetGameTime( rui, "startTime", Time() )',
            '\tRuiSetGameTime( rui, "endTime", Time() + settings.duration )',
            '\tRuiSetString( rui, "hintKeyboardMouse", settings.hint )',
            '\tRuiSetString( rui, "hintController", settings.hint )',
            '}',
            '#endif',
        ]
    if hold:
        o += [
            '',
            f'void function {f}_HoldDone( entity ent, entity player, ExtendedUseSettings settings )',
            '{',
            '#if SERVER',
            *([f'\t{f}_MakeUsable( ent )'] if item['hold']['exclusive'] and not after else []),
            f'\t{f}_Hold( ent, player )',
            '#endif',
            '}',
        ]
        restore = [f'\tif ( IsValid( ent ) )', f'\t\t{f}_MakeUsable( ent )'] if item['hold']['exclusive'] else []
        if tap:
            o += [
                '',
                f'void function {f}_HoldStart( entity ent, entity player, ExtendedUseSettings settings )',
                '{',
                '#if SERVER',
                '\tfile.holdStart[ player ] <- Time()',
                '#endif',
                '}',
                '',
                '// Runs on the server when the hold ends early: a short press is the tap.',
                f'void function {f}_HoldReleased( entity ent, entity player, ExtendedUseSettings settings )',
                '{',
                '#if SERVER',
                *restore,
                '\tif ( !( player in file.holdStart ) )',
                '\t\treturn',
                '\tfloat heldFor = Time() - file.holdStart[ player ]',
                '\tdelete file.holdStart[ player ]',
                f'\tif ( !IsValid( ent ) || !IsAlive( player ) || player.IsInputCommandHeld( IN_USE_LONG ) || heldFor > {sq_float(item["hold"]["tapWindow"])} )',
                '\t\treturn',
                f'\t{f}_Tap( ent, player )',
                '#endif',
                '}',
            ]
        elif restore:
            o += [
                '',
                '// Runs on the server when the hold ends early.',
                f'void function {f}_HoldReleased( entity ent, entity player, ExtendedUseSettings settings )',
                '{',
                '#if SERVER',
                *restore,
                '#endif',
                '}',
            ]
    o += ['', '#if SERVER']
    for slot, label in (('tap', 'Tap'), ('hold', 'Hold'), ('alt', 'Alt')):
        if slot not in slots:
            continue
        body = [line for kind, fields in slots[slot] for line in _action_lines(kind, fields, n)]
        o += [
            f'void function {f}_{label}( entity ent, entity player )',
            '{',
            *(body or ['\t// No actions']),
            *after,
            '}',
            '',
        ]
    o[-1:] = ['#endif'] if o[-1] == '' else [o[-1], '#endif']
    return f, prompt, '\n'.join(o) + '\n'


def _shared_script(n, helpers):
    p = n['prefix']
    o = ['// Generated by ReSource Universal Tool (ReConnect): helpers shared by this mod\'s items.', '#if SERVER']
    if 'cooldown' in helpers:
        o.append(f'global function {p}_Cooldown')
    if 'doors' in helpers:
        o += [f'global function {p}_Doors', f'global function {p}_LockDoor']
    if 'move' in helpers:
        o += [f'global function {p}_MoveBy', '', 'struct', '{', '\ttable<entity, entity> movers', '} file']
    if 'cooldown' in helpers:
        o += [
            '',
            '// Unusable for the cooldown, then usable again with the item\'s own settings.',
            f'void function {p}_Cooldown( entity ent, float seconds, void functionref( entity ) makeUsable )',
            '{',
            '\tent.EndSignal( "OnDestroy" )',
            '\tent.UnsetUsable()',
            '\twait seconds',
            '\tmakeUsable( ent )',
            '}',
        ]
    if 'doors' in helpers:
        o += [
            '',
            '// The item itself when no script name is given, else every door with that script name.',
            f'array<entity> function {p}_Doors( entity ent, string scriptName )',
            '{',
            '\tarray<entity> found',
            '\tarray<entity> candidates',
            '\tif ( scriptName == "" )',
            '\t\tcandidates.append( ent )',
            '\telse',
            '\t\tcandidates = GetEntArrayByScriptName( scriptName )',
            '\tforeach ( entity door in candidates )',
            '\t{',
            '\t\tif ( IsValid( door ) && IsDoor( door ) )',
            '\t\t\tfound.append( door )',
            '\t}',
            '\treturn found',
            '}',
            '',
            '// The game keeps its own lock function private. A code door has a lock, a script door is switched off.',
            f'void function {p}_LockDoor( entity door, bool locked )',
            '{',
            '\tif ( IsCodeDoor( door ) )',
            '\t{',
            '\t\tdoor.SetDoorLocked( locked )',
            '\t\treturn',
            '\t}',
            '\tdoor.e.isDisabled = locked',
            '\tstring prompt = locked ? "#SURVIVAL_LOCKED_DOOR" : door.e.isOpen ? "#SURVIVAL_CLOSE_DOOR" : "#SURVIVAL_OPEN_DOOR"',
            '\tif ( locked && door.e.isOpen )',
            '\t\tprompt = "#EMPTY_STRING"',
            '\tdoor.SetUsePrompts( prompt, prompt )',
            '}',
        ]
    if 'move' in helpers:
        o += [
            '',
            '// 1 script mover per entity, reused so repeated moves add up.',
            f'void function {p}_MoveBy( entity ent, vector offset, float seconds )',
            '{',
            '\tif ( !( ent in file.movers ) || !IsValid( file.movers[ ent ] ) )',
            '\t{',
            '\t\tentity created = CreateScriptMover( ent.GetOrigin(), ent.GetAngles() )',
            '\t\tent.SetParent( created )',
            '\t\tfile.movers[ ent ] <- created',
            '\t}',
            '\tentity mover = file.movers[ ent ]',
            '\tmover.NonPhysicsMoveTo( mover.GetOrigin() + offset, seconds, 0.0, 0.0 )',
            '}',
        ]
    o.append('#endif')
    return '\n'.join(o) + '\n'


def _init_script(doc, inits):
    o = ['// Generated by ReSource Universal Tool (ReConnect): SDK mod entry points.']
    for context in ('SERVER', 'CLIENT'):
        name = modfiles.mod_init_callback(doc['mod'], context)
        o += [
            f'#if {context}',
            f'global function {name}',
            '',
            f'void function {name}()',
            '{',
            *[f'\t{f}_Init()' for f in inits],
            '}',
            '#endif',
            '',
        ]
    return '\n'.join(o)


def lint_squirrel(text):
    """Structural check of generated Squirrel: brackets, #if/#endif and global definitions."""
    problems, depth, stack, pp = [], 0, [], 0
    pairs = {')': '(', ']': '[', '}': '{'}
    for number, line in enumerate(text.splitlines(), 1):
        stripped = line.strip()
        if stripped.startswith('#if'):
            pp += 1
            continue
        if stripped.startswith('#endif'):
            pp -= 1
            if pp < 0:
                problems.append(f'line {number}: #endif without #if')
                pp = 0
            continue
        code = re.sub(r'"(?:\\.|[^"\\])*"', '""', line)
        code = code.split('//', 1)[0]
        for ch in code:
            if ch in '([{':
                stack.append((ch, number))
            elif ch in ')]}':
                if not stack or stack[-1][0] != pairs[ch]:
                    problems.append(f'line {number}: unbalanced {ch}')
                else:
                    stack.pop()
        if '"' in code.replace('""', ''):
            problems.append(f'line {number}: unterminated string')
    problems += [f'line {n}: unclosed {c}' for c, n in stack]
    if pp:
        problems.append('#if without #endif')
    for name in re.findall(r'^global function (\w+)', text, re.M):
        if not re.search(rf'^\w[\w<>, ]*\s+function\s+{name}\s*\(', text, re.M):
            problems.append('global function without a definition: ' + name)
    return problems


def generate(doc, *, game=None, evidence=None):
    """Return the result object for `generate` (files + validation), never writing."""
    rep, plan = validate(doc)
    result = {'files': []}
    if rep.errors:
        return _finish(rep, result)
    n = names(doc)
    files, inits, tokens, helpers, scripts = [], [], {}, set(), []
    for parsed in plan['items']:
        f, prompt, text = _item_script(doc, parsed, n, plan['map'])
        for slot_actions in parsed['slots'].values():
            helpers.update(ACTIONS[kind].get('helper') for kind, _ in slot_actions if ACTIONS[kind].get('helper'))
        if parsed['item']['cooldown'] > 0 and not parsed['item']['single']:
            helpers.add('cooldown')
        tokens.update(prompt['tokens'])
        inits.append(f)
        path = f'{n["lower"]}_{parsed["item"]["id"]}.gnut'
        scripts.append(path)
        files.append(
            {
                'label': parsed['item']['name'] or parsed['item']['id'],
                'path': f'{modfiles.SCRIPT_ROOT}/{path}',
                'text': text,
            }
        )
    order = []
    if helpers:
        files.insert(
            0,
            {
                'label': 'Shared helpers',
                'path': f'{modfiles.SCRIPT_ROOT}/{n["shared"]}',
                'text': _shared_script(n, helpers),
            },
        )
        order.append(n['shared'])
    order += scripts + [n['init']]
    files.append({'label': 'Mod init', 'path': f'{modfiles.SCRIPT_ROOT}/{n["init"]}', 'text': _init_script(doc, inits)})
    files.append(
        {
            'label': 'scripts.rson',
            'path': f'{modfiles.SCRIPT_ROOT}/scripts.rson',
            'text': modfiles.scripts_rson([('SERVER || CLIENT', order)]),
        }
    )
    localization = [n['localization']] if tokens else []
    files.append(
        {
            'label': 'mod.vdf',
            'path': 'mod.vdf',
            'text': modfiles.mod_vdf(
                {
                    'name': doc['mod'],
                    'id': doc['mod'],
                    'author': 'ReSource Universal Tool',
                    'description': 'Use prompts authored in ReSource Universal Tool (ReConnect).',
                    'version': '1.0.0',
                },
                localization_files=localization,
            ),
        }
    )
    if tokens:
        files.append({'label': 'Localization', 'path': n['localization'], 'text': modfiles.localization_text(tokens)})
    for file in files:
        if file['path'].endswith('.gnut'):
            for problem in lint_squirrel(file['text']):
                rep.error(-1, file['path'], 'The script that was made has a mistake: ' + problem)
    text = '\n'.join(file['text'] for file in files if file['path'].endswith('.gnut'))
    plain = set(re.findall(r'(?<![\w.])([A-Za-z_]\w*)\s*\(', text))
    members = set(re.findall(r'\.([A-Za-z_]\w*)\s*\(', text)) - plain
    verify_apis(plan, rep, game=game, evidence=evidence, members=members)
    result['files'] = files
    return _finish(rep, result)


# ---------------------------------------------------------------- API verification


def _used_apis(plan):
    apis = set(CORE_APIS)
    custom = set()
    for parsed in plan['items']:
        for actions in parsed['slots'].values():
            for kind, fields in actions:
                apis.update(ACTIONS[kind]['apis'])
                if kind == 'function':
                    custom.add(fields['name'])
    return apis, custom


def _game_functions(game):
    """What a new script can call in this game, read from its scripts: (functions they share, those and the engine
    functions they call, those a script keeps to itself). Calling one of the last does not compile."""
    root = Path(game) / 'platform' / 'scripts' / 'vscripts'
    if not root.is_dir():
        raise ValueError('The game scripts are missing. Check the game folder in Settings: ' + str(root))
    shared, private, called = set(), set(), set()
    for path in root.rglob('*'):
        if path.suffix not in ('.nut', '.gnut') or not path.is_file():
            continue
        text = path.read_text(encoding='utf-8', errors='replace')
        text = re.sub(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', ' ', text, flags=re.S)
        defined = set(re.findall(r'\bfunction\s+([A-Za-z_]\w*)\s*\(', text))
        if re.search(r'^\s*globalize_all_functions\b', text, flags=re.M):
            shared |= defined
        else:
            own = defined & set(re.findall(r'\bglobal\s+function\s+([A-Za-z_]\w*)', text))
            shared |= own
            private |= defined - own
        called.update(re.findall(r'([A-Za-z_]\w*)\s*\(', text))
    return shared, shared | (called - private), private - shared


def _engine_names(game, names):
    """Those of names that the program of this game or a DLL of its SDK holds: functions are registered by name there."""
    found = set()
    for path in [Path(game) / 'r5apex.exe', *sorted(Path(game).glob('*.dll'))]:
        if names - found and path.is_file():
            data = path.read_bytes()
            found |= {name for name in names - found if b'\0' + name.encode() + b'\0' in data}
    return found


def verify_apis(plan, rep, *, game=None, evidence=None, members=frozenset()):
    """Every function the mod calls must be one a script of the chosen game can call. evidence: a list of more engine
    functions, for those the game's own scripts never call. members: names the mod only calls on an object; a script's
    own function of the same name has nothing to do with them."""
    apis, custom = _used_apis(plan)
    natives = set()
    symbols = Path(evidence) if evidence else None
    if symbols and symbols.is_dir():
        symbols = symbols / 'squirrel-registered-api' / 'symbols.jsonl'
    if symbols and symbols.is_file():
        for line in symbols.read_text(encoding='utf-8').splitlines():
            if line.strip():
                row = json.loads(line)
                if not row.get('source_marks_unimplemented'):
                    natives.add(row['name'])
    if not game:
        rep.warn(
            -1,
            'apis',
            'The game functions this mod uses were not checked. Set the game folder in Settings to check them',
        )
        return
    shared, callable_names, private = _game_functions(game)
    missing = apis - natives - callable_names
    for api in sorted(missing - _engine_names(game, missing - (private - members))):
        rep.error(-1, 'apis', f'This game has no function named {api} that a mod can call')
    for name in sorted(custom - shared):
        rep.error(-1, 'apis', f'Run function: the game scripts share no function named {name}')


def _finish(rep, result):
    return {'ok': not rep.errors, **result, 'errors': rep.errors, 'warnings': rep.warnings}


# ---------------------------------------------------------------- export / install


def export(doc, out, *, game=None, evidence=None):
    result = generate(doc, game=game, evidence=evidence)
    if not result['ok']:
        result.pop('files', None)
        return {**result, 'written': []}
    root = Path(out) / doc['mod']
    if root.exists():
        _check_owned(root, doc['mod'])
        shutil.rmtree(root)
    written = _write(root, doc, result['files'])
    return {'ok': True, 'written': written, 'errors': result['errors'], 'warnings': result['warnings']}


MARKER = 'rutinteract.json'


def _write(root, doc, files):
    tree = {file['path']: file['text'] for file in files}
    tree[MARKER] = (
        json.dumps(
            {
                'format': FORMAT,
                'mod': doc['mod'],
                'source': hashlib.sha256(json.dumps(doc, sort_keys=True).encode()).hexdigest(),
                'document': doc,
            },
            indent=2,
        )
        + '\n'
    )
    return modfiles.write_tree(root, tree)


def _check_owned(folder, mod_id):
    marker = folder / MARKER
    try:
        owned = json.loads(marker.read_text(encoding='utf-8')).get('format') == FORMAT
    except (OSError, ValueError):
        owned = False
    if not owned:
        raise ValueError(
            f'{folder} was made by something other than ReConnect, so it was left alone. Choose another mod name'
        )
    existing = modfiles.read_mod_id(folder / 'mod.vdf')
    if existing not in (None, mod_id):
        raise ValueError(f'{folder} belongs to the mod {existing}, so it was left alone. Choose another mod name')


def install(doc, game, *, evidence=None):
    game = Path(game).resolve()
    mods = game / 'mods'
    if not (game / 'r5apex.exe').is_file() and not (game / 'platform').is_dir():
        raise ValueError('This is not a Season 3 game folder. Choose the folder with r5apex.exe in it: ' + str(game))
    result = generate(
        doc, game=game if (game / 'platform' / 'scripts' / 'vscripts').is_dir() else None, evidence=evidence
    )
    if not result['ok']:
        result.pop('files', None)
        return {**result, 'written': []}
    mod_id = doc['mod']
    target = mods / mod_id
    # Never take over another mod's id or folder.
    if mods.is_dir():
        for vdf in mods.glob('*/mod.vdf'):
            if vdf.parent.resolve() != target.resolve() and modfiles.read_mod_id(vdf) == mod_id:
                raise ValueError(f'The mod in {vdf.parent} already has the name {mod_id}. Choose another mod name')
    if target.exists():
        _check_owned(target, mod_id)
    mods.mkdir(exist_ok=True)
    # Stage outside mods/ so the SDK mod scan never sees a half-written copy.
    staging = rut_scratch.make('.rut-interact-', game)
    try:
        stage = staging / mod_id
        _write(stage, doc, result['files'])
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
    written = [str(target / file['path']) for file in result['files']] + [str(target / MARKER)]
    warnings = list(result['warnings'])
    if modfiles.mod_status(game, mod_id) is False:
        warnings.append(
            {
                'item': -1,
                'field': 'mod',
                'message': f'{mod_id} is installed but turned off. Turn it on in the mod menu of the game',
            }
        )
    return {'ok': True, 'written': written, 'errors': result['errors'], 'warnings': warnings}


# ---------------------------------------------------------------- import-map


def _entity_payloads(path):
    """Entity text blocks of a map: an .ent file, or a .bsp lump 0 plus its <stem>_*.ent siblings."""
    from tfc_container import ENTRY, HEADER, START, siblings

    path = Path(path).resolve(strict=True)
    if path.suffix.lower() == '.ent':
        return [(path.name, path.read_bytes())], None
    if path.suffix.lower() != '.bsp':
        raise ValueError('Choose a .bsp or .ent map file')
    with path.open('rb') as stream:
        header = stream.read(START)
        if len(header) < START or header[:4] != b'rBSP':
            raise ValueError('This is not a compiled Titanfall or Apex map: ' + str(path))
        offset, length, _, fourcc = ENTRY.unpack_from(header, HEADER.size + ENTITY_LUMP * ENTRY.size)
        external = siblings(path).get(ENTITY_LUMP)
        if external:
            data = external.read_bytes()
        elif fourcc:
            raise ValueError(
                'The entities inside this .bsp are compressed and cannot be read. Choose its .ent file instead'
            )
        else:
            stream.seek(offset)
            data = stream.read(length)
    payloads = [(f'{path.name} lump {ENTITY_LUMP}', data)] if data.strip(b'\0 \r\n') else []
    payloads += [(ent.name, ent.read_bytes()) for ent in sorted(path.parent.glob(path.stem + '_*.ent'))]
    return payloads, path.stem


def read_map_entities(path):
    from tfc_environment_entities import parse_entities

    payloads, level = _entity_payloads(path)
    rows = []
    for source, data in payloads:
        data = data.replace(b'\r\n', b'\n')
        if data.startswith(b'ENTITIES'):
            data = data.split(b'\n', 1)[1] if b'\n' in data else b''
        if not data.strip(b'\0 \n'):
            continue
        try:
            rows += [(source, dict(row)) for row in parse_entities(b'ENTITIES01\n' + data)]
        except ValueError as exc:
            raise ValueError(f'{source}: {exc}') from None
    return rows, level


def _vec3(text):
    try:
        values = [float(v) for v in str(text).split()]
    except ValueError:
        return [0, 0, 0]
    return [int(v) if v == int(v) else v for v in values] if len(values) == 3 else [0, 0, 0]


def import_map(map_path, doc):
    """Add every script-named entity with a model as a place "map" item (existing targets are kept)."""
    rows, level = read_map_entities(map_path)
    items = doc.setdefault('items', [])
    have = {item.get('target') for item in items if isinstance(item, dict)}
    ids = {item.get('id') for item in items if isinstance(item, dict)}
    added, seen = 0, set()
    for _, row in rows:
        name = row.get('script_name', '').strip()
        classname = row.get('classname', '')
        if not name or not row.get('model') or name in have or (name, classname) in seen:
            continue
        if not SIMPLE.fullmatch(name) or not CLASSNAME.fullmatch(classname):
            continue
        seen.add((name, classname))
        base = re.sub(r'[^a-z0-9_]+', '_', name.lower()).strip('_') or 'entity'
        base = base if base[0].isalpha() else 'e_' + base
        iid, number = base, 2
        while iid in ids:
            iid, number = f'{base}_{number}', number + 1
        ids.add(iid)
        item = item_defaults()
        item.update(
            {
                'name': name,
                'id': iid,
                'place': 'map',
                'classname': classname,
                'target': name,
                'model': row.get('model', ''),
                'pos': _vec3(row.get('origin', '0 0 0')),
                'ang': _vec3(row.get('angles', '0 0 0')),
            }
        )
        item['tap'].update({'on': True, 'text': DEFAULT_TAP_TEXT})
        items.append(item)
        added += 1
    if level and not doc.get('map'):
        doc['map'] = level
    return added


# ---------------------------------------------------------------- CLI


def parser():
    p = argparse.ArgumentParser(prog='interact', description='ReConnect prompt authoring (S3 / R5Valkyrie)')
    p.add_argument('action', choices=['new', 'generate', 'validate', 'export', 'install', 'import-map'])
    p.add_argument('--doc', type=Path, help='*.rutinteract.json document')
    p.add_argument('--out', type=Path, help='new: document path; export: output folder')
    p.add_argument('--mod', default='RUT.Interact', help='new: mod id (letters, "." and "_")')
    p.add_argument(
        '--game', type=Path, help='install: game folder; generate/validate/export: check APIs against its scripts'
    )
    p.add_argument('--map', type=Path, help='import-map: .bsp or .ent file')
    p.add_argument('--evidence', type=Path, help='Squirrel API evidence (symbols.jsonl or the references root)')
    return p


def run(opts):
    if opts.action == 'new':
        if not opts.out:
            raise ValueError('--out is required for new')
        doc = new_doc(opts.mod)
        rep = Report()
        if modfiles.mod_id_error(opts.mod):
            rep.error(-1, 'mod', modfiles.mod_id_error(opts.mod))
            return _finish(rep, {'path': None})
        save_doc(doc, opts.out)
        return _finish(rep, {'path': str(opts.out), 'document': doc})
    if not opts.doc:
        raise ValueError('--doc is required for ' + opts.action)
    if opts.action == 'import-map':
        if not opts.map:
            raise ValueError('--map is required for import-map')
        doc = load_doc(opts.doc) if opts.doc.exists() else new_doc()
        added = import_map(opts.map, doc)
        save_doc(doc, opts.doc)
        rep, _ = validate(doc)
        return _finish(rep, {'added': added, 'map': doc.get('map', '')})
    doc = load_doc(opts.doc)
    if opts.action == 'validate':
        result = generate(doc, game=opts.game, evidence=opts.evidence)
        result.pop('files', None)
        return result
    if opts.action == 'generate':
        return generate(doc, game=opts.game, evidence=opts.evidence)
    if opts.action == 'export':
        if not opts.out:
            raise ValueError('--out is required for export')
        return export(doc, opts.out, game=opts.game, evidence=opts.evidence)
    if not opts.game:
        raise ValueError('--game is required for install')
    return install(doc, opts.game, evidence=opts.evidence)


def main(args):
    opts = parser().parse_args(args)
    try:
        result = run(opts)
    except (ValueError, OSError) as exc:
        result = {'ok': False, 'errors': [{'item': -1, 'field': '', 'message': str(exc)}], 'warnings': []}
    print(json.dumps(result, ensure_ascii=True))
    return 0 if result.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
