"""The loadout catalog: every choice of the Titanfall 2 pilot loadout menu, read from the user's own install.

The catalog names each choice and how the script finds it in the game. It never says that a choice is there: the server
tests that when the menu opens, so the menu needs no new build when weapon, ordnance or pilot mods change.
"""

import json
from pathlib import Path, PurePosixPath
import re
import struct

from pilots import pilot_classes
from weapon_config import scalar_settings

from .game import decode
from .kv import Scheme, descendants, parse

PREFIX = 'resource_r2_'  # The class names of ported weapons: mp_weapon_car becomes mp_weapon_resource_r2_car.
SLOTS = {
    'primary': ('inventorySlot', 0), 'secondary': ('inventorySlot', 1), 'weapon3': ('inventorySlot', 4),
    'tactical': ('offhandSlot', 1), 'ordnance': ('offhandSlot', 0),
}
GUNS = ('primary', 'secondary', 'weapon3')
ENVIRONMENT = 'models/menu/default_environment.mdl'
FIRST_BOOST = 'burnmeter_amped_weapons'  # What the ported boosts give a player who has not chosen.
# Saved loadouts are values in this order, so a new field goes to the end.
SAVED = (
    'suit race primary primaryAttachment primaryMod1 primaryMod2 primaryMod3 secondary secondaryMod1 secondaryMod2 secondaryMod3 '
    'weapon3 weapon3Mod1 weapon3Mod2 weapon3Mod3 ordnance passive1 passive2 execution camoIndex primaryCamoIndex secondaryCamoIndex '
    'weapon3CamoIndex'
).split()
OWN_KITS = ('pas_fast_health_regen', 'pas_enemy_death_icons')  # The scripts of this menu do these two.
NAME_CONTROLS = {
    'suit': 'TacticalName', 'ordnance': 'OrdnanceName', 'primary': 'PrimaryName', 'secondary': 'SecondaryName',
    'weapon3': 'Weapon3Name', 'passive1': 'Kit1Name', 'passive2': 'Kit2Name', 'execution': 'ExecutionName',
}
FIELD_TYPES = {
    'primary': 'PILOT_PRIMARY', 'secondary': 'PILOT_SECONDARY', 'weapon3': 'PILOT_WEAPON3', 'ordnance': 'PILOT_ORDNANCE',
    'race': 'RACE', 'passive1': 'PILOT_PASSIVE1', 'passive2': 'PILOT_PASSIVE2', 'execution': 'PILOT_EXECUTION',
    'mod': 'PILOT_PRIMARY_MOD', 'mod3': 'PILOT_WEAPON_MOD3', 'attachment': 'PILOT_PRIMARY_ATTACHMENT', 'camo': 'CAMO_SKIN',
}
SWATCHES = ('rui/menu/common/warpaint_appearance_button', 'rui/menu/common/appearance_button_swatch')


def model_key(route):
    route = re.sub(r'^(?:models|mdl)/', '', route.replace('\\', '/').casefold())
    return re.sub(r'\.r?mdl$', '', route)


def named_blocks(text, names):
    """The names that are blocks in the text. Mod names can be written with or without quotes."""
    text = re.sub(r'//[^\n]*', '', text)
    return [n for n in names if re.search(r'(?m)^\s*"?' + re.escape(n) + r'"?\s*\{', text)]


class TargetWeapons:
    """Class names of the target game by the world model that they use."""

    def __init__(self, folder):
        self.names, self.by_model = set(), {}
        for path in sorted(Path(folder).glob('*.txt')):
            text = decode(path.read_bytes())
            if re.search(r'\bWeaponData\b', text, re.I):
                self.names.add(path.stem)
                if model := scalar_settings(text).get('playermodel'):
                    self.by_model.setdefault(model_key(model), []).append(path.stem)


def ported(name):
    game, kind, rest = name.split('_', 2)
    return f'{game}_{kind}_{PREFIX}{rest}'


def weapon_classes(name, config, targets, gun):
    """The classes that can hold this source weapon, best first: our prefix on the source name, or on the target game's name
    for the same model when the target renamed it, then the source name itself. The server accepts the last one only when the
    game does not own it. A class with another beginning (npc_ instead of mp_) and one that only adds to the source name
    (mp_weapon_car_r2) are variants of the gun, no new names of it: they differ from game to game."""
    kind = name.rsplit('_', name.count('_') - 1)[0] + '_' if name.count('_') > 1 else ''
    same = targets.by_model.get(model_key(config.get('playermodel', '')), []) if gun and name not in targets.names else []
    renamed = [n for n in same if n.startswith(kind) and not n.startswith(name + '_')]
    out = [ported(name), *map(ported, sorted(renamed))]
    return list(dict.fromkeys([*out, name] if gun or name not in targets.names else out))


def model_facts(game, model):
    """The number of skins and the SHA-256 of a source model."""
    found = game.source.named_model(model) if model else None
    if not found:
        return None
    path = game.work / 'models' / found[1]
    if not path.is_file():
        path = game.tools.extract(found[0], found[1], game.work / 'models')
    data = path.read_bytes()
    if data[:4] != b'IDST' or struct.unpack_from('<i', data, 4)[0] != 53:
        raise ValueError(f'{model} is not a Titanfall 2 model')
    bounds = struct.unpack_from('<6f', data, 108)
    return dict(families=struct.unpack_from('<i', data, 228)[0], sha256=found[2], bounds=dict(mins=bounds[:3], maxs=bounds[3:]), path=path)


def camo_rows(text):
    """The skins that show a camo, from the constants of the source game: (of a pilot, of a gun)."""
    found = dict(re.findall(r'^\s*global const int (\w+)_SKIN_INDEX_CAMO\s*=\s*(\d+)', text, re.M))
    return int(found['PILOT']), int(found['WEAPON'])


def camo_row(row, families):
    """The skin of a model that shows a camo, -1 for a model without it."""
    return row if row < families else -1


def route(model, sha256):
    """The path the porter gives a model."""
    import universal_tf2port as tf2port

    stem = tf2port.porter_stem(PurePosixPath(model.replace('\\', '/')).stem)
    return f'mdl/ports/{stem}_{sha256[:8]}/{stem}.rmdl'


def pilot_settings(game, name):
    """(values, text) of a pilot settings file with all the files it is based on."""
    files = game.folder('scripts/players/mp/')
    text, values, todo = '', {}, [f'{name}.set']
    while todo:
        path = files.get('scripts/players/mp/' + todo.pop().casefold())
        if path is None:
            return None, ''
        own = decode(path.read_bytes())
        for node in descendants(parse(own)):
            if node.key.casefold() == '#base':
                todo.append(node.value)
            elif node.value is not None:
                values.setdefault(node.key.casefold(), node.value)
        text += own
    return values, text


def pilots(game):
    """The pilots of the source game, as the pilot port reads them."""
    start = 'scripts/players/mp/'
    files = game.folder(start)
    return pilot_classes.roster(sorted(n.removeprefix(start) for n in files), lambda name: decode(files[start + name.casefold()].read_bytes()))


def suits(rows, properties):
    """[(family, its pilots, its row in the suit table)]: the suits of the table, then the pilots that the game has no row for.
    Those take the row of the suit whose pilots have the same body."""
    families = {}
    for row in rows:
        families.setdefault(row['family'], []).append(row)
    bodies = {}
    for row in properties:
        for pilot in families.get(row['type'], ()):
            bodies.setdefault(model_key(pilot['body']), row)
    out = [(row['type'], families.pop(row['type'], []), row) for row in properties]
    for family, members in families.items():
        if row := next((bodies[k] for k in (model_key(p['body']) for p in members) if k in bodies), None):
            out.append((family, members, row))
    return out


def boosts(game):
    """The boosts that a player can choose, in the order of the game."""
    return [r for r in game.table('burn_meter_rewards') if r['selectable']]


def executions(text):
    """{execution: its fields} from the source game's synchronized melee script."""
    rows = {}
    for match in re.finditer(r'syncedMelee\.ref\s*=\s*"(execution_[^"]+)"', text):
        start = text.rfind('SyncedMelee syncedMelee', 0, match.start())
        chunk = text[start : text.index('AddSyncedMelee(', match.end())]
        row = dict(isAttackerRef=True, randomSelector=match[1] == 'execution_random')
        for name, value in re.findall(r'syncedMelee\.(\w+)\s*=\s*([^\r\n]+)', chunk):
            value = value.split('//')[0].strip()
            if name in ('attackerAnimation3p', 'targetAnimation3p') and value.startswith('"'):
                row[name] = json.loads(value)
            elif name == 'isAttackerRef':
                row[name] = value == 'true'
        rows[match[1]] = row
    return rows


def menu_fields(game, controls, words):
    """The loadout fields, in the order of the buttons in the source layout."""
    display = words.split('string function GetDisplayNameFromItemType( int itemType )', 1)[1]
    titles, waiting = {}, []
    for line in display.split('\n}', 1)[0].splitlines():
        if case := re.search(r'case eItemTypes\.(\w+):', line):
            waiting.append(case[1])
        if title := re.search(r'displayName\s*=\s*"([^"]+)"', line):
            titles.update((kind, game.words(title[1])) for kind in waiting)
        if title or 'break' in line:
            waiting = []
    fields = []
    for control in controls:
        if control.get('ControlName') != 'RuiButton':
            continue
        name = control.get('scriptID') or ('camoIndex' if control.key == 'ButtonPilotCamo' else '')
        if not name:
            continue
        weapon = next((w for w in GUNS if name.startswith(w)), None)
        group = (
            'camo' if name.casefold().endswith('camoindex')
            else 'attachment' if name.endswith('Attachment')
            else 'mod3' if name.endswith('Mod3')
            else 'mod' if 'Mod' in name
            else name
        )
        label = game.words('#MENU_SUIT') if group == 'suit' else titles.get(FIELD_TYPES.get(group, ''), '')
        row = dict(field=name, group=group, button=control.key, labelControl=NAME_CONTROLS.get(name, ''), label=label or (game.words('#CAMO') if group == 'camo' else ''))
        if weapon:
            row['previewWeaponField'] = weapon
            if group in ('mod', 'mod3', 'attachment'):
                row['parentField'] = weapon
        fields.append(row)
    return fields


def build_catalog(game, target):
    """The catalog. target: the folder of the game that gets the mod."""
    targets = TargetWeapons(Path(target) / 'platform/scripts/weapons')
    items = game.text('scripts/vscripts/_items.nut')
    groups = 'pilot suit race primary secondary weapon3 ordnance tactical passive1 passive2 execution mod mod3 attachment camo boost'
    catalog = {k: {} for k in groups.split()}
    passives = [r for r in game.table('pilot_passives') if not r['hidden']]
    kits = [r['passive'] for r in passives]
    pilot_camo, gun_camo = camo_rows(game.text('scripts/vscripts/sh_consts.gnut'))

    def weapon(name, slot, gun=False):
        text, config = game.config(name)
        row = dict(
            label=game.words(config.get('printname', name)), description=game.words(config.get('description', '')),
            image=config.get('menu_icon', config.get('hud_icon', '')), sourceClass=name,
            weaponClasses=weapon_classes(name, config, targets, gun), menuAnimClass=config.get('menu_anim_class', 'medium'),
            menuCategory=config.get('menu_category', ''), mods=[], passiveMods=named_blocks(text, kits), **dict([SLOTS[slot]]),
        )
        world, view = (model_facts(game, config.get(k)) if gun else None for k in ('playermodel', 'viewmodel'))
        if world and view:
            row.update(
                baseSkinIndex=0, camoSkinIndex=camo_row(gun_camo, view['families']), previewCamoSkinIndex=camo_row(gun_camo, world['families']),
                skinFamilies=min(world['families'], view['families']),
            )
        return row

    for row in game.table('pilot_abilities'):
        if not row['hidden']:
            group = 'tactical' if row['type'] == 'PILOT_SPECIAL' else 'ordnance'
            catalog[group][row['itemRef']] = weapon(row['itemRef'], group)
    races = re.findall(r'eItemTypes\.RACE,\s*"([^"]+)"', items)
    for race in races:
        sex = race.rpartition('_')[2]
        catalog['race'][race] = dict(label=game.words('#' + sex.upper()), description='', image=f'rui/menu/common/gender_button_{sex}')
    for family, members, row in suits(pilots(game), game.table('pilot_properties')):
        by_race = {}
        for pilot in members:
            name = pilot['id']
            race = next((r for r in races if name.endswith('_' + r.rpartition('_')[2])), None)
            body, arms = (model_facts(game, pilot[k]) for k in ('body', 'arms'))
            if not race or not body or not arms:
                continue
            text = pilot_settings(game, f'pilot_{name}')[1]
            by_race[race] = name
            catalog['pilot'][name] = dict(
                bodyModel=route(pilot['body'], body['sha256']), armsModel=route(pilot['arms'], arms['sha256']),
                playerSettings=pilot_classes.routes(name)['player'], baseSkinIndex=0,
                camoSkinIndex=camo_row(pilot_camo, body['families']), armsCamoSkinIndex=camo_row(pilot_camo, arms['families']),
                passiveMods=named_blocks(text, kits),
            )
        tactical = catalog['tactical'].get(row['tactical']) or weapon(row['tactical'], 'tactical')
        catalog['suit'][family] = {
            **tactical, 'image': row['image'], 'tactical': row['tactical'], 'pilots': by_race,
            'defaultPassive1': row['defaultPassive1'], 'defaultPassive2': row['defaultPassive2'],
            **({} if family == row['type'] else {'label': family.replace('_', ' ').title()}),
        }
    for row in game.table('pilot_weapons'):
        if row['hidden'] or row['type'] == 'PILOT_MELEE':
            continue
        for group in ('primary',) if row['type'] == 'PILOT_PRIMARY' else ('secondary', 'weapon3'):
            catalog[group][row['itemRef']] = {
                **weapon(row['itemRef'], group, gun=True),
                'defaults': {k: row[k] for k in ('defaultAttachment', 'defaultMod1', 'defaultMod2', 'defaultMod3')},
            }
    for row in passives:
        catalog['passive1' if row['type'] == 'PILOT_PASSIVE1' else 'passive2'][row['passive']] = dict(
            label=game.words(row['name']), description=game.words(row['description']), image=row['image'], passive=row['passive']
        )
    moves = executions(game.text('scripts/vscripts/melee/sh_melee_synced_human.gnut'))
    for row in game.table('pilot_executions'):
        if not row['hidden'] and row['ref'] in moves:
            catalog['execution'][row['ref']] = dict(
                label=game.words(row['name']), description=game.words(row['description']), image=row['image'],
                execution=row['ref'], **moves[row['ref']],
            )
    parents = {}
    for row in game.table('pilot_weapon_mods'):
        if not row['hidden']:
            parents.setdefault(row['mod'], set()).add(row['weapon'])
    for row in game.table('pilot_weapon_mods_common'):
        catalog[row['type']][row['mod']] = dict(
            label=game.words(row['name']), description=game.words(row['description']), image=row['image'],
            parents=sorted(parents.get(row['mod'], ())), mod=row['mod'],
        )
    for group in ('mod', 'mod3', 'attachment'):
        catalog[group][''] = dict(label=game.words('#FACTORY_ISSUE_NAME'), description='', image='ui/menu/items/mod_icons/none', mod='', parents=[])
    camos = game.table('camo_skins')
    for index, row in enumerate(camos):
        text = game.words(row['description'])
        catalog['camo'][str(index)] = dict(
            label=game.words(row['name']), description='' if text.startswith('#') else text, image=row['image'],
            # The texture of the pattern, not a number: the engine's number depends on the mods that are on.
            camoTexture=row['image'] if index else '', camoIndex=index, category=row['category'], categoryLabel=game.words(f'#MENU_TITAN_CAMO_CATEGORY_{row["category"]}'),
        )
    guns = {name: row for group in GUNS for name, row in catalog[group].items()}
    paints = max((row['category'] for row in camos), default=0) + 1
    for row in game.table('weapon_skins'):
        # A warpaint is a skin of the gun's own model, so a model without that skin cannot show it.
        if row['skinIndex'] < guns.get(row['weaponRef'], {}).get('skinFamilies', 0):
            catalog['camo'][row['ref']] = dict(
                label=game.words(row['name']), description='', image=row['image'], camoTexture='', camoIndex=0, weaponSkinIndex=row['skinIndex'],
                parents=[row['weaponRef']], category=paints, categoryLabel=game.words('#ITEM_TYPE_WEAPON_SKIN'),
            )
    scheme = Scheme(game.text('resource/basemodui_scheme.res'))
    panel = scheme.expand(parse(game.text('resource/ui/menus/panels/pilotloadout.res')))
    fields = menu_fields(game, [n for n in panel[0].children if n.value is None], items)
    for row in fields:
        if row['group'] == 'mod3':
            row['label'] = next((r['label'] for key, r in catalog['mod3'].items() if key), row['label'])
    defaults = game.table('default_pilot_loadouts')
    for row in defaults:
        row['name'] = game.words(row['name'])
        row['execution'] = next(iter(catalog['execution']), '')
        for field in fields:
            row.setdefault(field['field'], '0' if field['group'] == 'camo' else '')
    for row in boosts(game):
        if card := model_facts(game, row['model']):
            catalog['boost'][row['itemRef']] = dict(
                label=game.words(row['name']), description=game.words(row['description']), image=row['image'],
                boostModel=route(row['model'], card['sha256']), skinIndex=row['skinIndex'], activationCost=round(row['activationCost'] * 100),
                weaponClasses=[ported(row['weaponName'])],
            )
    names = [f['field'] for f in fields]
    room = model_facts(game, ENVIRONMENT)
    preview = dict(pilotField='suit', raceField='race', camoField='camoIndex', weaponField='primary', weaponCamoField='primaryCamoIndex')
    if room:
        preview.update(environmentModel=route(ENVIRONMENT, room['sha256']), environmentBounds=room['bounds'])
    classes = {c for k in (*SLOTS, 'suit', 'boost') for r in catalog[k].values() for c in r['weaponClasses']}
    sources = {r['sourceClass'] for k in (*SLOTS, 'suit') for r in catalog[k].values()}
    catalog.update(
        _candidates=dict(
            weapons=sorted(classes), shared=sorted(classes & sources),
            models=sorted({r[k] for r in catalog['pilot'].values() for k in ('bodyModel', 'armsModel')}),
        ),
        _persistence=dict(
            active='resource_tf2_loadout_active',
            slots=[{k: f'resource_tf2_loadout_{i}_{k}' for k in ('name', 'data')} for i in range(len(defaults))],
            boost='resource_tf2_boost', firstBoost=FIRST_BOOST if FIRST_BOOST in catalog['boost'] else next(iter(catalog['boost']), ''),
            dataFields=[f for f in SAVED if f in names] + [f for f in names if f not in SAVED],
        ),
        _fields=fields, _defaults=defaults, _applyFields=names,
        _weaponSwapGroups=[['secondary', 'weapon3']],
        _preview=preview, _ownKits=list(OWN_KITS),
        _order={k: list(v) for k, v in catalog.items()},
    )
    return catalog


def images(catalog):
    found = {r['image'] for k, group in catalog.items() if not k.startswith('_') for r in group.values() if r.get('image')}
    return sorted(found | set(SWATCHES))


ASSETS = {'image', 'bodyModel', 'armsModel', 'playerSettings', 'environmentModel', 'boostModel', 'models'}


def squirrel(value, key='', aliases={}):
    if isinstance(value, dict):
        return '{\n' + ',\n'.join(f'[{json.dumps(k)}] = {squirrel(v, k, aliases)}' for k, v in value.items()) + '\n}'
    if isinstance(value, (list, tuple)):
        return '[' + ', '.join(squirrel(v, key, aliases) for v in value) + ']'
    if key in ASSETS:
        return '$' + json.dumps(aliases.get(value, value))
    return json.dumps(value, ensure_ascii=True)


def catalog_script(catalog, aliases):
    names = (*SWATCHES, 'rui/borders/menu_border_button')
    cases = ''.join(f' case {json.dumps(n)}: return ${json.dumps(aliases.get(n, n))}\n' for n in names)
    return SCRIPT % dict(catalog=squirrel(catalog, aliases=aliases), cases=cases)


SCRIPT = """untyped

global function TF2PilotLoadouts_GetCatalog
global function TF2PilotLoadouts_NewCatalog
global function TF2PilotLoadouts_ImageForName

struct
{
 table catalog
 bool built = false
} file

table function TF2PilotLoadouts_GetCatalog()
{
 if (!file.built)
 {
  file.catalog = TF2PilotLoadouts_NewCatalog()
  file.built = true
 }
 return file.catalog
}

asset function TF2PilotLoadouts_ImageForName(string sourcePath)
{
 switch (sourcePath)
 {
%(cases)s }
 return $""
}

table function TF2PilotLoadouts_NewCatalog()
{
return %(catalog)s
}
"""
