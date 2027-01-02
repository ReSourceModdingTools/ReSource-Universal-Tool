"""Settings of a weapon: edits on the user's own file, or a new file made from the source game's settings.

A row for a weapon the target game has: {"from": source route, "copy": [setting], "bring": [setting], "set": {setting: value},
"remove": [setting]}. copy takes the value of the source game, bring only ports what it names. A row for a new weapon:
{"from": source route, "change": {setting: value, block or null}}. A setting is a path such as "Mods/r97_altfire_single/fire_rate".
Every value in a row is written with the names of the source game.
"""

import json
from pathlib import Path

import rut_paths  # noqa: F401  (finds the scripts of every module)
from pilots import config_edits
from rearmory import apply_operation, find_node, split_path
from weapon_config import BONE_MERGE, adapt_s3_weapon_config, adapt_s3_world_model, merges_world_model, parse_weapon_config

ROOT = 'WeaponData'
RENAMED = {
    'bolt_speed': 'projectile_launch_speed',
    'bolt_gravity_amount': 'projectile_gravity_scale',
    'projectile_damage_reduction_per_bounce': 'projectile_bounce_damage_reduction_scale',
    # Titanfall 1 counts the locks on a target by its class, Season 3 by its armor.
    'smart_ammo_target_max_locks_player': 'smart_ammo_target_max_locks_normal',
    'smart_ammo_target_max_locks_titan': 'smart_ammo_target_max_locks_heavy',
}
ENGINE = json.loads(Path(__file__).with_name('engine_settings.json').read_text('utf-8'))
IN_MODS = {name.casefold() for name in (*ENGINE['settings'], *ENGINE['mods_only'], *(
    effect + view for effect in ENGINE['effects'] for view in ('', '_1p', '_3p')))}
# An empty number is 0 for the engine, and a text for a script that reads the setting: a game with types ends there.
EMPTY = {name: zero for names, zero in ((ENGINE['floats'], '0.0'), (ENGINE['wholes'], '0')) for name in names}
# A gun of a pilot. The target game shares ammo between weapons unless this says no.
PILOT_GUN = {'weapon_type_flags': 'WPT_PRIMARY', 'uses_ammo_pool': '0'}

NPC_CORE_MOD = 'resource_npc_core'  # the scripts of titan-systems ask for it by this name


def class_settings(tree, kind):
    """What a weapon of the source game needs to be a class of its own. kind: whose weapon it is, as weaponClass of the source game says."""
    if kind == 'pilot':
        return PILOT_GUN
    mode = tree.get('fire_mode', ['', ''])[1].casefold()
    if mode == 'offhand_melee':
        flag = 'WPT_MELEE'
    elif any(name.startswith('core_') for name in tree):
        flag = 'WPT_ULTIMATE'
    else:
        flag = 'WPT_TACTICAL' if mode.startswith('offhand') else 'WPT_PRIMARY'
    return PILOT_GUN | {'weapon_type_flags': flag}


def look_up(tree, path):
    """(path as the source writes it, value) of a setting, or None."""
    names, value = [], tree
    for part in split_path(path):
        if not isinstance(value, dict) or part.casefold() not in value:
            return None
        key, value = value[part.casefold()]
        names.append(key)
    return None if isinstance(value, dict) else ('/'.join(names), value)


def taken(tree, row):
    """{setting: value} of the source game that a row copies or brings."""
    out = {}
    for path in [*row.get('copy', ()), *row.get('bring', ())]:
        if not (found := look_up(tree, path)):
            raise ValueError(f'{row["from"]} has no {path}')
        out[path] = found[1]
    return out


# The engine keeps the parts of a weapon in 1 number, made for the model in the hands and used again on the model in the world.
# So both models have the same parts in the same order, which only holds for models that were made together.
MODEL_PAIR = ('viewmodel', 'playermodel')


def split_pairs(tree, ours, inherited=None, place=''):
    """[(block, the setting that is not ours)] where 1 model of a weapon is one that we made (ours(model)) and the other is not.

    A mod that names 1 model keeps the other one of the weapon."""
    own = {k: tree[k][1] for k in MODEL_PAIR if k in tree}
    models = {**(inherited or {}), **own}
    mine = {k: bool(ours(model)) for k, model in models.items() if model}
    out = [(place, k) for k, made in mine.items() if not made] if own and len(mine) == 2 and len(set(mine.values())) == 2 else []
    for name, (key, child) in tree.items():
        if isinstance(child, dict):
            out += split_pairs(child, ours, models, f'{place}/{key}' if place else key)
    return out


def loose_world_model(tree, ours):
    """True when the world model of a finished weapon is one that we made (ours(model)) and nothing holds it to the bones of its owner.

    Its own sequences then move it away from the hand, which the source game never shows."""
    settings = {name: value for name, (_, value) in tree.items() if isinstance(value, str)}
    return ours(settings.get('playermodel', '')) and merges_world_model(settings) and not int(settings.get(BONE_MERGE) or 0)


def own_file(text, tree, row, value):
    """The user's own file with the edits of a row. value(key, text) gives what a source value becomes here."""
    if len(both := set(MODEL_PAIR) & {*row.get('copy', ()), *row.get('set', {})}) == 1:
        raise ValueError(f'{row["from"]}: {both.pop()} is taken without its other model, and the parts of the weapon would be wrong')
    text = text.replace('\r\n', '\n')
    found = taken(tree, row)
    # A setting without a closing quote runs into the next line; the game reads only its start.
    wanted = {path: found[path].strip() for path in row.get('copy', ())} | row.get('set', {})
    if 'playermodel' in wanted:  # The model of the source game is held the way the source game holds it.
        hand = look_up(tree, 'projectile_adjust_to_hand')
        held = merges_world_model({'playermodel': wanted['playermodel']} | ({hand[0]: hand[1]} if hand else {}))
        wanted = {BONE_MERGE: str(int(held))} | wanted
    for path, old in wanted.items():
        text = apply_operation(text, {'op': 'set', 'path': f'{ROOT}/{path}', 'value': value(split_path(path)[-1], old)})
    for path in row.get('remove', ()):
        if find_node(parse_weapon_config(text).nodes, f'{ROOT}/{path}'):
            text = apply_operation(text, {'op': 'remove', 'path': f'{ROOT}/{path}'})
    return text


def new_file(tree, row, value):
    def swap(tree):
        return {name: [key, swap(old) if isinstance(old, dict) else value(key, old)] for name, (key, old) in tree.items()}

    return adapt_s3_world_model(config_edits.text(swap(config_edits.edited(tree, {}, row.get('change', {})))))


def target_settings(tree):
    """The settings with the names the target engine reads, in the mods too. What it does not read stays, for the scripts."""
    out = {}
    for name, (key, value) in tree.items():
        if isinstance(value, str) and not value.strip():
            value = EMPTY.get(RENAMED.get(name, name), value)
        if isinstance(value, dict):
            out[name] = [key, target_settings(value)]
        elif name in RENAMED:
            if name == 'projectile_damage_reduction_per_bounce' and float(value):
                raise ValueError('No Season 3 setting is known for the damage a projectile loses at a bounce')
            out.setdefault(RENAMED[name], [RENAMED[name], value])
        elif name == 'npc_lead_time_scale':
            # The source scales the lead with the distance, the target engine works it out from the speed of the projectile.
            out.setdefault('npc_lead_projectiles', ['npc_lead_projectiles', str(int(float(value) != 0))])
        elif not name.startswith('npc_lead_time_'):
            out[name] = [key, value]
    return out


def readable_mods(text):
    """A weapon file whose mods have only settings that the engine knows: it ends the game at any other."""
    weapon = parse_weapon_config(text).weapon
    cuts = [setting for block in weapon.children if block.key.value.casefold() == 'mods' and block.close is not None
            for mod in block.children for setting in mod.children if setting.close is None and setting.key.value.casefold() not in IN_MODS]
    for setting in sorted(cuts, key=lambda node: -node.key.start):
        start = text.rfind('\n', 0, setting.key.start) + 1
        end = text.find('\n', (setting.value or setting.key).end) + 1
        if text[start:setting.key.start].strip() or text[(setting.value or setting.key).end:end].split('//')[0].strip():
            start, end = setting.key.start, (setting.value or setting.key).end  # other settings stand on this line
        text = text[:start] + text[end:]
    return text


def npc_core(tree):
    """The AI of Season 3 only begins a core that charges, the one of the source game also begins the others. A core that has
    an attack for an NPC and no charge gets a mod with the shortest one; the scripts put it on the core of an NPC, so the
    core of a player stays as it is."""
    def number(name):
        return float(tree.get(name, ['', '0'])[1] or 0)

    core = any(name.startswith('core_') for name in tree)
    if not core or 'onweaponnpcprimaryattack' not in tree or number('charge_time'):
        return {}
    return {'Mods': {NPC_CORE_MOD: {'charge_time': '0.01'}}}


def new_class(tree, change, callbacks, value, kind='pilot'):
    """A weapon of the source game as a class of its own. callbacks {source function: our function}."""
    own = class_settings(tree, kind) | npc_core(tree)
    tree = target_settings(config_edits.with_suppressed(tree))
    tree = {name: [key, callbacks.get(old, old) if isinstance(old, str) else old] for name, (key, old) in tree.items()}
    return readable_mods(adapt_s3_weapon_config(new_file(tree, {'change': own | change}, value)))


def with_game_mods(text, game):
    """The weapon file with the mods that only the target game's own file of this weapon has. text: a whole file,
    without #base. game: the settings of the own file.

    The scripts and the loot tables of the target game give the weapon those mods by name, and a name that the file lacks is a
    script error. They come last, so the mods of the source game keep their places."""
    weapon = parse_weapon_config(text).weapon
    own = next((n for n in weapon.children if n.key.value.casefold() == 'mods' and n.close is not None), None)
    names = {n.key.value.casefold() for n in own.children} if own else set()
    missing = {name: row for name, row in game.get('mods', ['', {}])[1].items() if name not in names}
    if not missing:
        return text
    depth = 2 if own else 1
    added = config_edits.lines(missing if own else {'mods': ['Mods', missing]}, depth)
    end = (own or weapon).close
    start = text.rfind('\n', 0, end) + 1
    if text[start:end].strip():  # The block closes on a line with other text.
        return text[:end] + '\n' + '\n'.join(added) + '\n' + '\t' * (depth - 1) + text[end:]
    return text[:start] + '\n'.join(added) + '\n' + text[start:]
