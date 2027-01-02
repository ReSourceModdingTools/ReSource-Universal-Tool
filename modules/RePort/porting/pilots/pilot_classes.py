"""Titanfall 2 pilots as Season 3 classes: player settings, character and skin of every multiplayer pilot of the source game.

What a class is made of comes from the source game: its .set file and the files it is based on. Season 3 fields that Titanfall 2
does not have come from the target dummy class of the game. Routes and ids depend on the class name alone, so they stay the same.
"""

import hashlib
from pathlib import Path, PurePosixPath
import re

from pilots import movement_profile, player_settings

PACK = 'resource_tf2_pilot_classes'
FILE = re.compile(r'pilot_(?P<id>(?P<family>\w+)_(?:male|female))\.set')
# Place in a class menu; a family that is not named here comes after these.
ORDER = ('light', 'medium', 'heavy', 'boost', 'geist', 'nomad', 'stalker', 'grapple', 'coliseum')
TEMPLATES = {'player': 'settings/player/mp/pilot_survival_dummie.rpak', 'character': 'settings/itemflav/character/dummie.rpak',
             'skin': 'settings/itemflav/character_skin/dummie/dummie_blue.rpak', 'grapple': 'settings/itemflav/ability/pathfinder_tac_grapple.rpak'}
GRAPPLE = 'settings/itemflav/ability/resource_tf2_pilot_grapple.rpak'
GRAPPLE_ICON = 'resource_titanfall_hud/rui/pilot_loadout/suit/grapple'
# What a class is besides its movement and models.
CLASS_FIELDS = ('subclass', 'health', 'healthShield', 'mechanical', 'gibSpeed')
WEIGHTS = ('light', 'medium', 'heavy')


def roster(names, read):
    """The classes among the .set files of a game: [{'id', 'family', 'chain', 'body', 'arms'}], men first in each family."""
    out = []
    for name in names:
        found = FILE.fullmatch(PurePosixPath(name).name)
        if not found:
            continue
        chain = movement_profile.lineage(read, found[0])
        settings = movement_profile.merged(chain, 'global')
        if settings.get('bodymodel') and settings.get('armsmodel'):
            out.append({'id': found['id'], 'family': found['family'], 'chain': chain, 'body': settings['bodymodel'], 'arms': settings['armsmodel']})
    place = {family: i for i, family in enumerate(ORDER)}
    return sorted(out, key=lambda r: (place.get(r['family'], len(place)), r['family'], r['id'].endswith('_female')))


def label(row):
    return 'Titanfall 2 ' + row['id'].replace('_', ' ').title()


def routes(ident):
    return {'player': f'settings/player/mp/pilot_tf2_{ident}.rpak', 'character': f'settings/itemflav/character/resource_tf2_{ident}.rpak',
            'skin': f'settings/itemflav/character_skin/resource_tf2_{ident}/standard.rpak'}


def unique_id(route, taken):
    value = int.from_bytes(hashlib.sha256(route.encode()).digest()[:4], 'little') & 0x7FFFFFFF
    while not value or value in taken:
        value = (value + 1) & 0x7FFFFFFF
    taken.add(value)
    return value


def player_changes(row, fields, native, models):
    values, poses, _ = movement_profile.profile(fields, row['chain'], native)
    rows = next(f['value'] for f in fields if f['name'] == 'poseSettings')
    settings = movement_profile.merged(row['chain'], 'global')
    weight = PurePosixPath(row['body']).stem.split('_')[1]
    if weight not in WEIGHTS:
        raise ValueError(f'{row["body"]} does not name a body weight')
    source, own = {**native[0], **settings}, {f['name']: f for f in fields}
    values.update({n: movement_profile.convert(source[n.lower()], own[n]['type'], n) for n in CLASS_FIELDS if n in own and n.lower() in source})
    return {**values, 'poseSettings': [player_settings.settings_object(r, poses[i] if i < len(poses) else {}) for i, r in enumerate(rows)],
            'bodyModel': models[row['body']], 'armsModel': models[row['arms']], 'bodyModelRigWeight': weight,
            'footstep_type': settings.get('footstep_type', 'human'), 'classActivityModifier': settings.get('classactivitymodifier', '')}


def settings_assets(rows, models, templates, native, modifiers, taken):
    """({route: asset}, {route: layout}) for these classes. templates: {'player' | ...: exported document of the game}."""
    data = {k: d['data'] for k, d in templates.items()}
    assets = {}

    def add(kind, route, changes, extra=()):
        assets[route] = {'layoutAsset': data[kind]['layout']['name'], 'uniqueId': unique_id(route, taken),
                         'settings': player_settings.settings_object(data[kind]['fields'], changes), **dict(extra)}

    add('grapple', GRAPPLE, {'assetName': GRAPPLE, 'devDescription': 'Titanfall 2 Pilot Grapple', 'icon': GRAPPLE_ICON})
    for index, row in enumerate(rows):
        path, name = routes(row['id']), label(row)
        add('player', path['player'], player_changes(row, data['player']['fields'], native, models), modifiers)
        add('character', path['character'], {
            'assetName': path['character'], 'devDescription': name, 'setFile': path['player'],
            **dict.fromkeys(('localizationKey_NAME', 'localizationKey_NAME_SHORT', 'localizationKey_DESCRIPTION_LONG', 'localizationKey_DESCRIPTION_SHORT'), name),
            'shippingCharacter': True, 'characterMenuButtonIndex': index,
            'skins': [player_settings.Fields([('flavor', path['skin']), ('featureFlag', '')])],
            **({'tacticalAbility': GRAPPLE} if row['family'] == 'grapple' else {})})
        add('skin', path['skin'], {
            'assetName': path['skin'], 'devDescription': name + ' Standard', 'localizationKey_NAME': 'Standard', 'localizationKey_NAME_SHORT': 'Standard',
            'grxRef': '', 'bodyModel': models[row['body']], 'armsModel': models[row['arms']], 'skinName': '', 'camoIndex': 0})
    return assets, {d['layout']['name']: d['layout'] for d in data.values()}


def build(rows, models, *, tools, stock, server, work):
    """The pak with these classes, for the package of the game that holds its own ones. models: {source path: route}."""
    with player_settings.StockSettings(tools, Path(stock).parent, work) as own:
        found = own.export(TEMPLATES.values(), work / 'export')
        missing = [name for name in TEMPLATES.values() if name not in found]
        if missing:
            raise ValueError(f'{Path(stock).parent} has no {", ".join(missing)}')
        templates = {kind: found[name] for kind, name in TEMPLATES.items()}
        native = movement_profile.native_defaults(server, templates['player']['data']['fields'])
        assets, layouts = settings_assets(rows, models, templates, native, own.modifiers(templates['player']), own.unique_ids)
    return player_settings.pack(PACK, assets, layouts, work, own.packages)
