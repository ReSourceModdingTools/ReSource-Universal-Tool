"""Titanfall 2 Titans as Season 3 classes: 1 player settings asset for every Titan of the source game.

A Titan that walks on its own and a Titan that a player pilots read the same settings: bodies, health, shield, dash, speed, hull,
cockpit and gibs. What a class is made of comes from the source game: the defaults of its server, then its .set file and the files
that one is based on. Season 3 fields that Titanfall 2 does not have come from the target dummy class of the game.
"""

from pathlib import PurePosixPath
import re

from pilots import movement_profile, player_settings
from pilots.pilot_classes import unique_id
import titans
import weapon_config

PACK = 'resource_tf2_titan_classes'
TEMPLATE = 'settings/player/mp/pilot_survival_dummie.rpak'
SETS = 'scripts/players/mp/'
MODS = 'classmods'
# The engine reads a number where Titanfall 2 has a word.
WORDS = {'armortype': {'normal': 0, 'heavy': 1}, 'smartammolocktype': {'none': 0, 'small': 1, 'large': 2, 'special': 3, 'any': 4}}
TITAN = 1  # generalClass
GIBS = re.compile(r'precache_gibmodel(\d+)')
# Season 3 plays these from the view of the pilot and from outside; Titanfall 2 has 1 name.
SOUNDS = {'sound_crouchtostand': 'sound_crouchtostand_{}', 'sound_standtocrouch': 'sound_standtocrouch_{}', 'sound_wallrunimpact': 'sound_wallrunimpact_{}'}
# The engine reads a number up to the first letter that does not belong to it, so "250//280" is 250.
LEADING = re.compile(r'[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?=//)')
TYPE, CAMPAIGN_TYPE = 'aisettingsfile', 'sp_aisettingsfile'
CHANGE = re.compile(r'([+-]?(?:\d+(?:\.\d*)?|\.\d+))(\+\+|--)')
# A line for the campaign or for multiplayer only. Season 3 is multiplayer.
CONDITION = re.compile(r'^(?P<line>[^\r\n]*?)[ \t]*\[(?P<no>!?)\$(?P<name>\w+)\](?P<rest>[ \t]*(?://[^\r\n]*)?)$', re.M)


def multiplayer(text):
    """The text as a multiplayer game reads it."""
    def line(found):
        return found['line'] + found['rest'] if (found['name'].casefold() == 'mp') != bool(found['no']) else ''
    return CONDITION.sub(line, text)


def _tree(nodes):
    return {n.key.value.casefold(): _tree(n.children) if n.value is None else n.value.value for n in nodes}


def settings_of(name, read):
    """{'top': {}, 'global': {}, pose: {}, 'mods': {name: {field: value}}} of a .set file with everything it is based on."""
    chain, seen = [], set()
    while name and name.casefold() not in seen:
        seen.add(name.casefold())
        text = read(SETS + name)
        base = titans.BASE.search(text)
        nodes = weapon_config.parse_keyvalues(multiplayer(titans.BASE.sub('', text))).nodes
        chain.insert(0, nodes[0])
        name = base and base[1]
    out = {'top': {}, 'mods': {}, 'global': {}, **{pose: {} for pose in movement_profile.POSES}}
    for node in chain:
        tree = _tree(node.children)
        named = {k: v for k, v in tree.items() if isinstance(v, str)}
        # A class that is only in the campaign names its NPC type there; the inherited name is the type of another class.
        if CAMPAIGN_TYPE in named:
            named.setdefault(TYPE, named[CAMPAIGN_TYPE])
        out['top'].update(named)
        for block, values in tree.items():
            if block not in out or not isinstance(values, dict):
                continue
            out[block].update({k: v for k, v in values.items() if isinstance(v, str)})
            for key, inner in values.items():
                if key == MODS and block == 'global':
                    # The names of the mods keep the letters of the file, because scripts give them.
                    names = next(n for n in node.children if n.key.value.casefold() == block)
                    for mod in next(n for n in names.children if n.key.value.casefold() == MODS).children:
                        out['mods'].setdefault(mod.key.value, {}).update(_tree(mod.children))
    return out


def roster(names, read):
    """[{'id', 'settings', 'models'}] of the player classes of the source game that are Titans and have a body."""
    out = []
    for titan in titans.roster(names, read):
        if titan['kind'] == 'player':
            settings = settings_of(titan['id'] + '.set', read)
            if settings['global'].get('bodymodel'):
                out.append({'id': titan['id'], 'settings': settings, 'models': sorted(titans.models([titan]))})
    return out


def route(ident):
    return f'settings/player/mp/{ident}.rpak'


def _word(name, value):
    return WORDS.get(name.casefold(), {}).get(value.casefold(), value) if isinstance(value, str) else value


def _value(name, value, field, models):
    """The value for a Season 3 field, or None when its type does not fit."""
    value = _word(name, value)
    if titans.MODEL.fullmatch(model := re.sub(r'[\\/]+', '/', str(value)).casefold()):
        return models.get(model, '')
    if isinstance(value, int):
        return value
    # A colour or a direction can be written with commas.
    parts = value.replace(',', ' ').split()
    if field['type'] in ('float2', 'float3'):
        return [float(v) for v in parts] if len(parts) == int(field['type'][-1]) and all(map(movement_profile.NUMBER.fullmatch, parts)) else None
    if field['type'] in ('int32', 'float', 'bool') and (number := LEADING.match(value)):
        value = number[0]
    return movement_profile.convert(value, field['type'], name) if movement_profile.convertible(value, field['type'], name) else None


def class_changes(row, fields, native, models):
    """({field: value}, source fields that Season 3 has no place for)."""
    known, pose_defaults = native
    settings, own = row['settings'], {f['name'].casefold(): f for f in fields}
    source = {**{k: v for k, v in known.items() if v is not None}, **settings['top'], **settings['global']}
    for old, new in SOUNDS.items():
        source.update({new.format(view): source[old] for view in ('1p', '3p') if old in source and new.format(view) in own})
    values, unplaced = {}, []
    for key, value in source.items():
        field = own.get(key)
        if field is None:
            if key in settings['top'] or key in settings['global']:
                unplaced.append(key)
        elif not field['type'].endswith('_array'):
            made = _value(key, value, field, models)
            if made is None:
                if key in settings['top'] or key in settings['global']:
                    raise ValueError(f'{row["id"]}.set: {key} is "{value}", which is not a {field["type"]}')
            else:
                values[field['name']] = made
    # A name that Titanfall 2 knows and this class leaves empty is empty; the class the rest comes from is a person.
    for key in known.keys() - source.keys():
        if key in own and own[key]['type'] in ('string', 'asset_path', 'string7'):
            values[own[key]['name']] = ''
    fixed = {**movement_profile.FORMER_CONVARS, **movement_profile.WITHOUT_LIMITS}
    values.update({own[k.casefold()]['name']: movement_profile.convert(v, own[k.casefold()]['type'], k) for k, v in fixed.items() if k.casefold() in own})
    values.update({'generalClass': TITAN, 'classActivityModifier': ''})
    gibs = [source[k] for k in sorted((k for k in source if GIBS.fullmatch(k)), key=lambda k: int(GIBS.fullmatch(k)[1]))]
    gibs = [made for g in gibs if (made := models.get(re.sub(r'[\\/]+', '/', g).casefold()))]
    for name in ('gibModels', 'gibModelsSoftened', 'gibAttachments'):
        rows = own[name.casefold()]['value']
        given = gibs if name == 'gibModels' else []
        values[name] = [player_settings.settings_object(r, {f['name']: given[i] if i < len(given) else '' for f in r}) for i, r in enumerate(rows)]
    poses = []
    for pose, rows in zip(movement_profile.POSES, own['posesettings']['value']):
        given = {f['name'].casefold(): f for f in rows}
        made = {f['name']: v for k, f in given.items() if k in pose_defaults and (v := _value(k, pose_defaults[k], f, models)) is not None}
        for key, value in settings[pose].items():
            if key not in given:
                unplaced.append(f'{pose}.{key}')
            elif (v := _value(key, value, given[key], models)) is None:
                raise ValueError(f'{row["id"]}.set: {key} of {pose} is "{value}", which is not a {given[key]["type"]}')
            else:
                made[given[key]['name']] = v
        poses.append(player_settings.settings_object(rows, made))
    return {**values, 'poseSettings': poses}, sorted(set(unplaced) - SOUNDS.keys() - {k for k in unplaced if GIBS.fullmatch(k)})


def modifiers(row, layout, template, models):
    """The mods of the class as records of the engine, after those of the template, which scripts give to every class."""
    fields = {f['name'].casefold(): f for f in layout['fields']}
    names, records, unplaced = list(template.get('$modNames', [])), list(template.get('$modValues', [])), []
    # A mod that both have is the one of the Titan.
    replaced = {names.index(m) for m in row['settings']['mods'] if m in names}
    records = [r for r in records if r['index'] not in replaced]
    for mod, changes in row['settings']['mods'].items():
        if mod not in names:
            names.append(mod)
        for key, value in changes.items():
            field = fields.get(key)
            if field is None:
                unplaced.append(f'{mod}.{key}')
                continue
            if found := CHANGE.fullmatch(value):
                number = float(found[1]) * (1 if found[2] == '++' else -1)
                kind, value = ('int_add', int(number)) if field['type'] == 'int32' else ('float_add', number)
            else:
                value = _value(key, value, field, models)
                kind = {'bool': 'bool', 'int32': 'number', 'float': 'number'}.get(field['type'], 'string')
                if value is None:
                    raise ValueError(f'{row["id"]}.set: the mod {mod} gives {key} a value that is not a {field["type"]}')
            records.append({'index': names.index(mod), 'type': kind, 'offset': field['offset'], 'value': value})
    return {'$modFlags': template['$modFlags'], '$modNames': names, '$modValues': records}, unplaced


def without_absent(values, fields, held):
    """({field: value}, [asset]): the engine stops while it loads a class that names an asset no loaded pak has, so that name is left empty."""
    kinds = {f['name']: f['type'] for f in fields}
    absent = {k: v for k, v in values.items() if kinds.get(k) == 'asset_path' and v and not held(v)}
    return {**values, **dict.fromkeys(absent, '')}, [f'{k} ({v})' for k, v in absent.items()]


def build(rows, models, *, tools, stock, server, work, held, report=lambda text: None, name=PACK):
    """The pak with these classes, for the package of the game that holds its own ones. models: {source path: route}.
    held( name ) says whether the game loads an asset of this name."""
    template = player_settings.export(tools, stock, [TEMPLATE], work / 'export').get(TEMPLATE)
    if template is None:
        raise ValueError(f'{stock} has no {TEMPLATE}')
    data = template['data']
    image = movement_profile.Image(server)
    known = {n: d if k in (1, 4) and d and movement_profile.NUMBER.fullmatch(d) else None for n, k, d in image.rows([f['name'] for f in data['fields']])}
    poses = image.table([f['name'] for f in next(f for f in data['fields'] if f['name'] == 'poseSettings')['value'][0]])
    assets, nowhere, gone = {}, set(), set()
    with player_settings.RawSettings(stock, work) as raw:
        base, taken = raw.modifiers(template), raw.unique_ids
    for row in rows:
        path = route(row['id'])
        changes, unplaced = class_changes(row, data['fields'], (known, poses), models)
        changes, absent = without_absent(changes, data['fields'], held)
        gone.update(absent)
        mods, more = modifiers(row, data['layout'], base, models)
        nowhere |= {*unplaced, *more}
        assets[path] = {'layoutAsset': data['layout']['name'], 'uniqueId': unique_id(path, taken),
                        'settings': player_settings.settings_object(data['fields'], {**changes, 'assetName': path}), **mods}
    if nowhere:
        report('Season 3 has no place for these settings of a Titan: ' + ', '.join(sorted(nowhere)))
    if gone:
        report('These assets of the Titans are not in the game and stay empty: ' + ', '.join(sorted(gone)))
    return player_settings.pack(name, assets, {data['layout']['name']: data['layout']}, work, [stock])
