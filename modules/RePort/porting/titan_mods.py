"""What the recipes of every mod that brings Titans share."""

import csv
from pathlib import Path
import re

import package_listings
import titan_classes
import universal_mod_packs as packs
import universal_tf2port as tf2port
from pilots import config_edits
from weapons import lacking

ENGLISH = 'resource/r1_english.txt'


def converted_models(job, tools, profile, source, names, mod):
    """{source model: its place in Season 3} from the paks of a mod that is installed before."""
    paks = sorted((packs.folder(job.game, mod) / 'paks/Win64').glob('*.rpak'))
    if not paks:
        raise ValueError(f'{mod} is not in {job.game}. Install it first.')
    content = sorted({a['name'] for a in tools.listed(paks) if a['type'] == 'mdl_'})
    routes = {}
    for name, found in zip(names, source.named_models(names)):
        if not found:
            continue
        places = tf2port.ported_routes(profile, content, found[1], tf2port.model_identity(*found))
        if len(places) != 1:
            raise ValueError(f'{mod} has {len(places)} models for {name}. Install it again.')
        routes[name] = places[0]
    return routes


def labels(job, files):
    """'#KEY' -> the text of the source game when this Season 3 does not know the key."""
    known = set()
    for path in (job.game / 'platform/resource/localization').rglob('*english*.txt'):
        known |= config_edits.translations(path.read_bytes()).keys()
    words = config_edits.translations(files.unpack([ENGLISH])[ENGLISH].read_bytes())
    return lambda key: config_edits.labelled(key, known, words).replace('"', "'")


def table_file(tools, pak, name, work):
    tf2port.export_data(tools, pak, ['--type', 'dtbl', '--guid', tf2port.name_guid(f'datatable/{name}.rpak')], work)
    path = next(work.rglob('*.csv'), None)
    if path is None:
        raise ValueError(f'{pak} has no table {name}')
    return path


def table(tools, pak, name, work):
    with table_file(tools, pak, name, work).open(encoding='utf-8', newline='') as stream:
        return list(csv.DictReader(stream))[:-1]  # the last row has the types of the columns


def add_classes(job, folder, rows, routes, *, source, tools, profile, mods, drawn=(), name=titan_classes.PACK):
    """Put the pak of these classes into the mod, on the client after the paks of what it draws.

    source: the universal_tf2port.Source of Titanfall 2. mods: the mods it is made for, which count even while the user has them switched off."""
    installed = tf2port.installed_guids(tools, job.game)[0].union(
        *map(tf2port.by_guid, tf2port.listings(tools, [
            pak for mod in mods for pak in (packs.folder(job.game, mod) / 'paks/Win64').glob('*.rpak')]).values()))
    for platform in profile['port']['platforms']:
        stock = job.game / 'paks' / platform / 'common.rpak'
        if stock.is_file():
            work = job.work / 'classes' / platform
            work.mkdir(parents=True, exist_ok=True)
            always = package_listings.opened(stock.parent, *lacking.ALWAYS)
            loaded = installed | {tf2port.guid_key(a['guid']) for a in tools.listed(always) if a.get('guid')}
            pak = titan_classes.build(rows, routes, tools=tools, stock=stock, server=source.file('server.dll'), work=work,
                                      held=lambda asset: tf2port.name_guid(asset) in loaded, report=job.report, name=name)
            if late := tf2port.loaded_too_late(tools, job.game, folder, pak):
                raise ValueError(f'{folder.name} needs assets of mods that the game loads after it: ' + ', '.join(sorted(late)))
            # A dedicated server draws nothing.
            tf2port.stage_paks([*drawn, pak] if platform == lacking.CLIENT else [pak], folder, platform, game=job.game, report=job.report)


STARTING = re.compile(r'(?ms)^[ \t]*loadout\.clear\(\)(.*?)titanLoadouts\.append')
FIELD = re.compile(r'(?m)^[ \t]*loadout\.(\w+)[ \t]*<-[ \t]*"([^"]*)"')


def starting_loadouts(script):
    """[{field: value}] of the Titans a player of Titanfall 1 starts with, in the order of its script. A Pilot has a list of their own."""
    return [dict(FIELD.findall(body.rsplit('loadout.clear()', 1)[-1])) for body in STARTING.findall(script.replace('\r\n', '\n'))]


# What a call in the script of the core of Titanfall 1 does to a Titan: our field, and its value from the number in the call.
CORE_CALLS = {'SetShieldHealth': ('fillShield', lambda number: True), 'AddToTitanDamageScaling': ('damageBonus', lambda number: round(number - 1, 6)),
              'SetDodgePowerDelayScale': ('dashDelayScale', float), 'SetPowerRegenRateScale': ('dashPowerScale', float)}
READS = {'GetShieldHealthMax'}


def core_effects(script):
    """{chassis: {'passive': name, field of CORE_CALLS: value}}: what the core of Titanfall 1 does for each kind of Titan."""
    script = '\n'.join(line.split('//')[0] for line in script.replace('\r\n', '\n').split('\n'))
    cases = re.search(r'(?s)switch \( GetSoulTitanType\( soul \) \)\s*\{(.*?)\n\t\}', script)[1]
    out = {}
    for chassis, body in re.findall(r'(?s)case "(\w+)":(.*?)\bbreak\b', cases):
        row = out[chassis] = {}
        if found := re.search(r'\bpassive = (\w+)', body):
            row['passive'] = found[1].casefold()
        for name in re.findall(r'\bstart\w+Func = (\w+)', body):
            start = re.search(rf'(?ms)^function {name}\(.*?\)\n\{{(.*?)^\}}', script)[1]
            for call, number in re.findall(r'\b(\w+)\((?:[^()]*?([\d.]+))?[^()]*\)', start):
                if call in CORE_CALLS:
                    field, value = CORE_CALLS[call]
                    row[field] = value(float(number or 0))
                elif call not in READS:
                    raise ValueError(f'The core of the {chassis} does something that the scripts of Season 3 do not know: {call}')
    return out


# How strong and how fast a weapon is. How it looks, sounds and spreads belongs to the weapon it is put on.
STRENGTH = re.compile(r'(npc_)?((damage|explosion_damage)_?(near|far|heavy)?_?(distance|value|armor)?(_titanarmor)?|explosion_inner_radius|explosionradius)'
                      r'|critical_hit(_damage_scale)?|fire_rate|ammo_clip_size|reload(empty)?_time(_late\d)?|burst_fire_count|npc_(min|max)_(burst|range)'
                      r'|npc_rest_time_between_bursts_(min|max)|charge_(time|cooldown_time|cooldown_delay)|impulse_force')
REST = 'rest_time_between_bursts_'


def _same(one, two):
    try:
        return float(one) == float(two)
    except (TypeError, ValueError):
        return one == two


def _number(value):
    return f'{round(value, 3):g}'


def weapon_values(source, target):
    """{key: value} that makes the weapon target as strong and as fast as source, a weapon of an older game. Both are {key: text}
    in lower case. Only what differs is in it."""
    old = {('npc_' + key if key.startswith(REST) else key): value for key, value in source.items()}
    # An older weapon has the same damage for everyone when it has no value of its own for NPCs.
    old = {**{key: old[key[4:]] for key in target if key.startswith('npc_') and key[4:] in old}, **old}
    out = {key: value for key, value in old.items() if STRENGTH.fullmatch(key)}
    shot = int(target.get('ammo_per_shot', 1))
    if 'regen_ammo_refill_rate' in target and int(old.get('burst_fire_count', 0)) > 1:
        # The older weapon waits after a burst. This one waits until its ammo is back: 1 burst empties it.
        clip, wait = int(target['ammo_clip_size']), float(old['burst_fire_delay'])
        out.pop('ammo_clip_size', None)
        out['ammo_per_shot'] = str(clip // int(old['burst_fire_count']))
        out['regen_ammo_refill_rate'] = _number(clip / (wait - float(target.get('regen_ammo_refill_start_delay', 0))))
        out.update({key: _number(wait + float(old[key])) for key in ('npc_' + REST + 'min', 'npc_' + REST + 'max') if key in old})
    elif 'ammo_clip_size' in out:
        out['ammo_clip_size'] = str(int(out['ammo_clip_size']) * shot)
    return {key: value for key, value in out.items() if not _same(value, target.get(key))}


def with_mod(text, name, values):
    """The text of a weapon with 1 more mod, after its other mods. All else stays byte for byte."""
    found = re.search(r'(?im)^[ \t]*"?Mods"?[ \t]*(//[^\n]*)?\r?\n[ \t]*\{', text)
    if found is None:
        raise ValueError(f'The weapon has no mods to add {name} to')
    depth, at = 1, found.end()
    for part in re.compile(r'//[^\n]*|"[^"\n]*"|[{}]').finditer(text, found.end()):
        depth += {'{': 1, '}': -1}.get(part[0], 0)
        if not depth:
            at = text.rindex('\n', 0, part.start()) + 1
            break
    end = '\r\n' if '\r\n' in text else '\n'
    lines = [f'\t\t"{name}"', '\t\t{', *(f'\t\t\t"{key}"\t"{value}"' for key, value in values.items()), '\t\t}', '']
    return text[:at] + end.join(lines) + text[at:]


def type_values(source, target, own, leave_out):
    """{key: value} of the NPC type source of an older game that the type target has too, with another value.
    own: keys that the types above target set themselves. leave_out: {key in lower case: why}."""
    have = {key.casefold(): (key, value) for key, value in target.items()}
    return {have[low][0]: value for key, value in source.items()
            if (low := key.casefold()) in have and low not in leave_out and low not in own and not _same(value, have[low][1])}


def class_of(older, newer, keep):
    """The settings of a class with those of the same class of an older game on top. keep: a pattern of the names that stay."""
    out = {**newer, 'mods': newer['mods']}
    for block in newer.keys() - {'mods', 'top'}:
        out[block] = {**newer[block], **{k: v for k, v in older.get(block, {}).items() if not keep.match(k)}}
    return out
