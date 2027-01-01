"""The boosts of Titanfall 2 as a script: the rows of its table, with what this mod adds to a row."""

from pathlib import Path

from pilots import config_edits

TABLE = 'burn_meter_rewards'
CARD = 'mp_ability_burncardweapon'  # the weapon of a boost that has none of its own: a script does the work
ICONS = 'resource_titanfall_hud/'  # the HUD brings the images of Titanfall 2 under this name
# {what a row of boosts.json can add: its type in the script}. use and allowed are functions of the server.
ADDED = {'use': 'bool functionref( entity )', 'allowed': 'bool functionref( entity )', 'gives': 'int', 'limit': 'int', 'random': 'bool'}
FIELDS = {'id': 'int', 'ref': 'string', 'label': 'string', 'description': 'string', 'icon': 'asset', 'weapon': 'string', 'mod': 'string',
          'skin': 'int', 'threshold': 'float', 'userType': 'string', 'selectable': 'bool', 'works': 'bool', **ADDED}
COLUMNS = {'ref': 'itemRef', 'weapon': 'weaponName', 'mod': 'extraWeaponMod', 'skin': 'skinIndex', 'threshold': 'activationCost',
           'userType': 'rewardAvailableFor', 'selectable': 'selectable', 'label': 'name', 'description': 'description', 'icon': 'image'}
DEFAULTS = {'gives': 1, 'limit': -1}


def rewards(table, added, weapons):
    """The rows of the script. added: {boost: what this mod adds}; a boost that the table lacks gives all columns itself.
    weapons: {weapon of the source game: name of our copy}."""
    rows = {row['itemRef']: dict(row) for row in table}
    for ref, more in added.items():
        rows[ref] = {**rows.get(ref, {'itemRef': ref}), **more}
    out = []
    for ref, row in rows.items():
        unknown = added.get(ref, {}).keys() - ADDED.keys() - set(COLUMNS.values())
        if unknown:
            raise ValueError(f'The boost {ref} has unknown fields: {", ".join(sorted(unknown))}')
        missing = [name for name in COLUMNS.values() if name not in row]
        if missing:
            raise ValueError(f'The boost {ref} lacks {", ".join(missing)}')
        made = {'id': len(out), **{name: row[column] for name, column in COLUMNS.items()}}
        made['works'] = row['weaponName'] != CARD or 'use' in row or bool(row.get('random'))
        made['weapon'] = weapons.get(row['weaponName'], row['weaponName'])
        made['icon'] = ICONS + row['image']
        out.append(made | {name: row[name] for name in ADDED if name in row})
    return out


def copies(edits):
    """{weapon of the source game: name of our copy} of the weapons that the mod takes over."""
    return {Path(change['source']).stem: Path(route).stem for route, change in edits.items()}


def _value(kind, value):
    if kind in ('string', 'asset'):
        text = config_edits.quote(value).replace('\\\\n', '\\n')  # the texts of the game write a new line as \n
        return '$' + text if kind == 'asset' else text
    return {'bool': lambda v: str(bool(v)).lower(), 'float': lambda v: str(float(v)), 'int': lambda v: str(int(v))}.get(kind, str)(value)


def script(rows, weapons, text=lambda value: value):
    """The script with the boosts and the list of our weapons. text(key) gives the text of a '#KEY'."""
    out = ['// Made by ReSource Universal Tool from the boosts of Titanfall 2.', 'global function ResourceTF2BoostData_Rewards',
           'global function ResourceTF2BoostData_Weapons', '', 'global struct ResourceTF2BoostReward', '{']
    out += [f'    {kind} {name}' + (f' = {DEFAULTS[name]}' if name in DEFAULTS else '') for name, kind in FIELDS.items()]
    out += ['}', '', 'array<ResourceTF2BoostReward> function ResourceTF2BoostData_Rewards()', '{', '    array<ResourceTF2BoostReward> rewards']
    for row in rows:
        row = row | {name: text(row[name]) for name in ('label', 'description')}
        lines = {name: f'        reward.{name} = {_value(FIELDS[name], value)}' for name, value in row.items()}
        server = [lines.pop(name) for name in ('use', 'allowed') if name in lines]
        out += ['    {', '        ResourceTF2BoostReward reward', *lines.values(), *(['#if SERVER', *server, '#endif'] if server else []),
                '        rewards.append( reward )', '    }']
    out += ['    return rewards', '}', '', 'array<string> function ResourceTF2BoostData_Weapons()', '{', '    array<string> weapons']
    out += [f'    weapons.append( "{name}" )' for name in sorted(set(weapons.values()))]
    return '\n'.join([*out, '    return weapons', '}']) + '\n'
