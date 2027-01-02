"""The Titans of Titanfall 1 for players and NPCs. What Titanfall 1 keeps in its server comes from the files of the same chassis in Titanfall 2."""

import json
from pathlib import Path
import re
import sys

import rut_paths

for _folder in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring', 'modules/ReInterface/rui'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import npc_mods  # noqa: E402
import ai_data  # noqa: E402
import port_materials  # noqa: E402
import port_vmt_vgui  # noqa: E402
import port_vtf_atlas  # noqa: E402
import rui_universal_port  # noqa: E402
import titan_classes  # noqa: E402
import titan_impacts  # noqa: E402
import titan_mods  # noqa: E402
import titan_npcs  # noqa: E402
import titans  # noqa: E402
import universal_mod_packs as packs  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
import weapon_config  # noqa: E402
from pilots import config_edits  # noqa: E402
from weapons import configs, stand_ins  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'mods/TitanfallOneTitansGameplay'
BODIES = 'TitanfallOneTitans'  # made by tf1-titans
WEAPONS = 'TitanfallOneWeapons'  # made by tf1-weapons
SYSTEMS = 'ResourceTitansCore'  # made by titan-systems
PACK = 'resource_tf1_titan_classes'
DATA = 'scripts/vscripts/sh_resource_tf1_titan_data.gnut'
CORE_DATA = 'scripts/vscripts/sh_resource_tf1_titan_cores.gnut'
HUD_DATA = 'scripts/vscripts/cl_resource_tf1_titan_huds.gnut'
WEAPON = 'scripts/weapons/{}.txt'
# What the files of Titanfall 1 do not say: what every Titan has besides the loadout of Titanfall 1. Each one lands with a dome, in
# the place that the kit for a Titanfall has among the passives. The HUD of Titanfall 1 reads the names of the weapons here too.
HERE = Path(__file__).resolve().parent
RULES = json.loads((HERE / 'titans.json').read_text(encoding='utf-8'))
TAG = json.loads((HERE.parent / 'tf1-weapons/edits/stand_ins.json').read_text(encoding='utf-8'))['tag']  # in the name of each converted weapon
TITAN = 'titan_'  # the name of a class is this and the chassis
LOADOUTS, CORES = 'scripts/vscripts/_loadouts.nut', 'scripts/vscripts/weapons/mp_titanability_fusion_core.nut'
DASH = '_dash_core'  # the end of the name of the type that dodges as with the core
# Its sounds are not in the files of the client that the port reads, and Titanfall 2 loads its assets another way.
KEEP = re.compile(r'sound_|footstep_type|autoprecache|\w+_(imc|militia)$')
SIDES = 'imc', 'militia'
LEAVE_OUT = {
    'painonrepeatdamagethreshold': 'Titanfall 1 has a part of the health here, Titanfall 2 an amount',
    'heavydamagethresholdamt': 'Titanfall 1 has a part of the health here, Titanfall 2 an amount',
    'painonsurprisehit': 'the pain animations are those of Titanfall 2',
    'defaultmodelname': 'the type names its own body', 'defaultweapon': 'the loadout has the weapon'}
# The icons of a Titan by the setting that names them, and what the HUD script of Titanfall 1 calls them.
HUD_SCRIPT = 'scripts/vscripts/client/cl_replacement_titan_hud.nut'
ICONS = {'core_building_icon': 'HUD_{}_CORE_BUILDING_ICON_MATERIAL', 'core_ready_icon': 'HUD_{}_CORE_ICON_MATERIAL',
         'hud_follow_icon': 'HUD_DPAD_TITAN_FOLLOW_MATERIAL', 'hud_guard_icon': 'HUD_DPAD_TITAN_GUARD_MATERIAL'}
ICON_PACK = 'resource_tf1_titan_icons'
CONSTANT = r'(?m)^\s*const\s+{}\s*=\s*([\d.]+)'


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


def values_of(text):
    """{key: value} of the first block of a settings file."""
    nodes = weapon_config.parse_keyvalues(titan_npcs.flat(titans.BASE.sub('', text))).nodes
    return {n.key.value: n.value.value for n in nodes[0].children if n.value is not None}


def constants(old, names):
    text = '\n'.join(old('scripts/vscripts/' + f) for f in ('_consts.nut', '_settings.nut'))
    return {name: re.search(CONSTANT.format(name), text)[1] for name in names}


def icons_of(chassis, script):
    """{setting: material} of the icons that Titanfall 1 shows for a chassis."""
    return {key: re.search(rf'(?m)^\s*const\s+{name.format(chassis.upper())}\s*=\s*"([^"]+)"', script)[1] for key, name in ICONS.items()}


def icon_name(material):
    return f'{ICON_PACK}/{material.casefold()}'


def picture(old_files, material):
    """(width, height, RGBA pixels) of a HUD material for the core meter, whose style takes premultiplied pictures."""
    values = port_materials.parse_vmt(old_files.text(f'materials/vgui/{material}.vmt'))['values']
    (texture,) = old_files.unpack([f'materials/{values["$basetexture"]}.vtf']).values()
    info = port_vtf_atlas.inspect_vtf_frames(texture)
    with texture.open('rb') as stream:
        stream.seek(info['mip_offsets'][0])
        pixels = port_vtf_atlas.decode_frame(stream.read(info['frame_bytes'][0]), info['width'], info['height'], info['format'])
    return info['width'], info['height'], port_vmt_vgui.widget_pixels(pixels, additive=values.get('$additive', '0') != '0', premultiplied=True)


def titan_class(chassis, read_old, read, known):
    """The class of a chassis, with the skin of each side."""
    older, newer = titan_classes.settings_of(f'titan_{chassis}.set', read_old), titan_classes.settings_of(f'titan_{chassis}.set', read)
    settings = titan_mods.class_of(older, newer, KEEP)
    skins = {}
    for key in ('bodymodel', 'armsmodel'):
        for side in SIDES:
            model, _, skin = older['global'][f'{key}_{side}'].partition(':')
            settings['global'][key] = model
            if key == 'bodymodel':
                skins[f'{side}Skin'] = int(skin or 0)
    name = f'npc_titan_tf1_{chassis}'
    settings['global'].update({'titancharactername': f'tf1_{chassis}', 'use_damage_states': '0', 'healthshield': known['TITAN_SHIELD_HEALTH'],
                               'healthdoomed': known['TITAN_DOOMED_HEALTH'], titan_classes.TYPE: name, titan_classes.CAMPAIGN_TYPE: name})
    for key in (titan_classes.TYPE, titan_classes.CAMPAIGN_TYPE):
        settings['top'].pop(key, None)
    return {'id': f'titan_tf1_{chassis}', 'chassis': chassis, 'type': name, 'settings': settings, 'skins': skins}


def drawn(row, routes, report):
    """The models of a class. A model that the port of the bodies does not have is reported."""
    wanted = {re.sub(r'[\\/]+', '/', v).casefold() for v in row['settings']['global'].values() if titans.MODEL.fullmatch(re.sub(r'[\\/]+', '/', v).casefold())}
    if lost := wanted - routes.keys():
        report(f'{row["id"]}: no converted model for ' + ', '.join(sorted(lost)))
    return sorted(wanted & routes.keys())


def npc_type(row, old, made, base, routes, classes):
    """The type of a chassis: the values of that type in Titanfall 2 with the senses and the melee of Titanfall 1. It holds them all
    itself, so it works without the Titans of Titanfall 2. made: the text of a type by its name.
    base: the values of the Titan type of this game, on which every type of a Titan is built."""
    name = f'npc_titan_{row["chassis"]}'
    chassis, landing = values_of(made(name)), titan_impacts.SETTING.search(titan_npcs.flat(made('npc_titan')))
    if landing:
        chassis = {landing['key']: landing['value'], **chassis}
    own = {'title': f'{row["chassis"].capitalize()} Titan', 'WeaponCapacity': 'FromLoadout',
           'DefaultModelName': row['settings']['global']['bodymodel'], 'npc_titan_player_settings': row['id'],
           **titan_mods.type_values(old, base, {k.casefold() for k in chassis}, LEAVE_OUT)}
    named = {k.casefold() for k in own}
    values = {**{k: v for k, v in chassis.items() if k.casefold() not in named}, **own}
    lines = ['#base "npc_titan.txt"', '', row['type'], '{', *(f'\t{key}\t\t"{value}"' for key, value in values.items()), '}', '']
    return titan_npcs.convert('\n'.join(lines), routes, classes)


def dash_type(row, made):
    """The same Titan while its dash core runs, as Titanfall 2 has it for its own. A type cannot change the body of an NPC."""
    values = {k: v for k, v in values_of(made(RULES['dash_type_from'])).items() if k.casefold() != 'defaultmodelname'}
    return '\n'.join([f'#base "{row["type"]}.txt"', '', row['type'] + DASH, '{', *(f'\t{key}\t\t"{value}"' for key, value in values.items()), '}', ''])


def converted(name, have, report):
    """The class that the port of the weapons made of a weapon of Titanfall 1. have: the names of all its classes."""
    own = stand_ins.own_name(name, TAG)
    if own not in have:
        report(f'{name} is not among the converted weapons of Titanfall 1: install {WEAPONS} again')
    return own


def loadout_of(row, have, report):
    """A loadout of Titanfall 1 as a row for the scripts."""
    chassis = row['setFile'].removeprefix(TITAN)
    weapons = {part: converted(row[part], have, report) for part in ('primary', 'ordnance', 'special')}
    every = {**RULES['every_titan'], 'antirodeo': converted(RULES['every_titan']['antirodeo'], have, report)}
    return {'titanRef': f'tf1_{chassis}', 'setFile': f'titan_tf1_{chassis}', 'mp_npcUseAllowed': 'true', 'difficulty': '1',
            'title': chassis.capitalize(), **every, **weapons}


CORE_STRUCT = """// What the core does for a Titan. npcType is the NPC type that an NPC has as long as the core runs.
global struct ResourceTF1TitanCore
{
	string titanClass
	string passive
	bool fillShield
	float damageBonus
	float dashDelayScale = 1.0
	float dashPowerScale = 1.0
	string npcType
}
"""


def dashes(effects):
    return 'dashDelayScale' in effects or 'dashPowerScale' in effects


def core_script(rows, effects):
    """The script with what the core does for each of these classes."""
    def value(given):
        return str(given).lower() if isinstance(given, bool) else titan_npcs.quote(given) if isinstance(given, str) else str(given)

    cores = []
    for row in rows:
        if found := effects.get(row['chassis']):
            kind = {'npcType': row['type'] + DASH} if dashes(found) else {}
            cores.append([f'{key} = {value(given)}' for key, given in {'titanClass': f'tf1_{row["chassis"]}', **found, **kind}.items()])
    name = 'ResourceTF1TitanData_Cores'
    return '\n'.join([f'global function {name}', '', CORE_STRUCT, *titan_npcs._list('ResourceTF1TitanCore', name, cores)])


def hud_script(rows, huds):
    """The script with the HUD of each of these classes. huds: {chassis, or * for all others: HUD}"""
    name = 'ResourceTF1TitanData_Huds'
    named = ((row['chassis'], huds.get(row['chassis'], huds.get('*'))) for row in rows)
    lines = [f'\thuds[{titan_npcs.quote(f"tf1_{chassis}")}] <- {titan_npcs.quote(hud)}' for chassis, hud in named if hud]
    return '\n'.join([f'global function {name}', '', '// Titan: the HUD that it has.', f'table<string, string> function {name}()', '{',
                      '\ttable<string, string> huds', *lines, '\treturn huds', '}', ''])


def core(read, known):
    """The weapon of the core: a core of Titanfall 2 with the times and the scripts of this one. read(route) gives a text of Titanfall 2."""
    charge, active = known['TITAN_CORE_CHARGE_TIME'], known['TITAN_CORE_ACTIVE_TIME']
    return configs.new_class(config_edits.flat(WEAPON.format(RULES['core_from']), read), {
        'printname': 'Titan Core', 'shortprintname': 'Core', 'readymessage': 'TITAN CORE ONLINE', 'readyhint': '`1%ability 1% `0Activate Titan Core',
        'OnWeaponPrimaryAttack': 'OnAbilityStart_Fusion_Core', 'OnWeaponChargeBegin': 'OnCoreCharge_Fusion_Core',
        'OnWeaponChargeEnd': 'OnCoreChargeEnd_Fusion_Core', 'charge_time': charge, 'chargeup_time': charge,
        'core_duration': active, 'charge_cooldown_delay': active, 'core_build_time': known['TITAN_CORE_BUILD_TIME']}, {}, lambda key, value: value, 'titan')


def build(job):
    folder = job.output / FOLDER
    for mod in (BODIES, WEAPONS, SYSTEMS):
        if not packs.folder(job.game, mod).is_dir():
            raise ValueError(f'Install the mod {mod} first')
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, 'tf2', job.sources['tf2'])
    files = SourceFiles(tools, source, job.work / 'files')
    old_files = SourceFiles(tools, tf2port.Source(tools, profile, 'tf1', job.sources['tf1']), job.work / 'old-files')
    old = old_files.text

    routes = json.loads((packs.folder(job.game, BODIES) / 'models.json').read_text(encoding='utf-8'))
    known = constants(old, ('TITAN_SHIELD_HEALTH', 'TITAN_DOOMED_HEALTH', 'TITAN_CORE_CHARGE_TIME', 'TITAN_CORE_ACTIVE_TIME', 'TITAN_CORE_BUILD_TIME'))
    started = titan_mods.starting_loadouts(old(LOADOUTS))
    rows = [titan_class(row['setFile'].removeprefix(TITAN), old, files.text, known) for row in started]
    effects = titan_mods.core_effects(old(CORES))
    script = old(HUD_SCRIPT)
    icons = {row['id']: icons_of(row['chassis'], script) for row in rows}
    for row in rows:
        row['settings']['global'].update({key: icon_name(material) for key, material in icons[row['id']].items()})
    materials = sorted({material for named in icons.values() for material in named.values()})
    pictures = rui_universal_port.pack_pictures({icon_name(m): picture(old_files, m) for m in materials}, job.work / 'icons', ICON_PACK)
    models = sorted({routes[m] for row in rows for m in drawn(row, routes, job.report)})
    label = titan_mods.labels(job, files)
    for row in rows:
        for values in (row['settings']['global'], *row['settings']['mods'].values()):
            values.update({key: row['chassis'].capitalize() if values is row['settings']['global'] else label(value)
                           for key, value in values.items() if key.casefold() == 'printname'})

    types, senses = folder / 'overrides' / titan_npcs.SETTINGS, values_of(old('scripts/aisettings/titan.txt'))
    classes = {row['id'] for row in rows}
    systems = packs.folder(job.game, SYSTEMS)

    def made(name):
        return titan_impacts.made(systems, files.text(f'{titan_npcs.SETTINGS}{name}.txt'))

    basis = f'{titan_npcs.SETTINGS}npc_titan.txt'
    own_basis = ai_data.find_file([job.game], *basis.rsplit('/', 1))
    base = values_of(own_basis.read_text(encoding='utf-8-sig') if own_basis else files.text(basis))
    for row in rows:
        write(types / f'{row["type"]}.txt', npc_type(row, senses, made, base, routes, classes))
        if dashes(effects.get(row['chassis'], {})):
            write(types / f'{row["type"]}{DASH}.txt', dash_type(row, made))

    def first_body(text):
        """The common type of every Titan needs a body and a class that are there: those of the first Titan."""
        text = titan_npcs._with_body(files.text(basis), rows[0]['settings']['global']['bodymodel'])
        text = titan_npcs.CLASS.sub(lambda m: f'{m[1]}"{rows[0]["id"]}"', text)
        return titan_npcs.convert(text, routes, classes, label)

    npc_mods.base_types(job.game, folder, lambda route: files.text(route) if route.casefold() in files.names else None, first_body, job.report)
    npc_mods.add_types(job.game, folder)

    write(folder / 'overrides' / WEAPON.format(RULES['every_titan']['coreAbility']), core(files.text, known))

    have = {path.stem for path in (packs.folder(job.game, WEAPONS) / 'overrides/scripts/weapons').glob('*.txt')}
    write(folder / DATA, titan_npcs.more('ResourceTF1TitanData_', rows, [loadout_of(row, have, job.report) for row in started], models))
    write(folder / CORE_DATA, core_script(rows, effects))
    write(folder / HUD_DATA, hud_script(rows, RULES['huds']))
    job.report(f'Making {len(rows)} Titan classes of Titanfall 1')
    titan_mods.add_classes(job, folder, rows, routes, source=source, tools=tools, profile=profile, mods=(BODIES, WEAPONS, SYSTEMS),
                           drawn=pictures, name=PACK)
