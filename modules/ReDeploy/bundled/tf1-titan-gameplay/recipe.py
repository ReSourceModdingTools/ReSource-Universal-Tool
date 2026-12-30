"""The Titans of Titanfall 1 for players and NPCs, on top of the classes and NPC types of the same chassis in Titanfall 2."""

import json
from pathlib import Path
import re
import sys

import rut_paths

for _folder in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring', 'modules/ReInterface/rui'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import npc_mods  # noqa: E402
import port_materials  # noqa: E402
import port_vtf_atlas  # noqa: E402
import rui_universal_port  # noqa: E402
import titan_classes  # noqa: E402
import titan_mods  # noqa: E402
import titan_npcs  # noqa: E402
import titans  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
import weapon_config  # noqa: E402
from pilots import config_edits  # noqa: E402
from weapons.source_files import SourceFiles, decode  # noqa: E402

FOLDER = 'mods/TitanfallOneTitansGameplay'
BODIES = 'TitanfallOneTitans'  # made by tf1-titans
WEAPONS = 'ResourceTitanWeapons'  # made by tf2-titan-weapons
GAMEPLAY = 'ResourceTitansGameplay'  # made by tf2-titan-gameplay
PACK = 'resource_tf1_titan_classes'
DATA = 'scripts/vscripts/sh_resource_tf1_titan_data.gnut'
MOD = 'resource_tf1'  # the mod with the values of Titanfall 1
CORE, CORE_FROM = 'mp_titanability_fusion_core', 'mp_titancore_dash_core'
# The Titans a player starts with in Titanfall 1, and the weapon of Titanfall 2 that came from each of its weapons.
PRIMARY = {'atlas': 'mp_titanweapon_xo16', 'ogre': 'mp_titanweapon_40mm', 'stryder': 'mp_titanweapon_rocket_launcher'}
SPECIAL, ORDNANCE = 'mp_titanweapon_vortex_shield', 'mp_titanweapon_salvo_rockets'
BECAME = {'mp_titanweapon_40mm': 'mp_titanweapon_sticky_40mm', 'mp_titanweapon_rocket_launcher': 'mp_titanweapon_rocketeer_rocketstream'}
# Its sounds are not in the files of the client that the port reads, and Titanfall 2 loads its assets another way.
KEEP = re.compile(r'sound_|footstep_type|autoprecache|\w+_(imc|militia)$')
SIDES = 'imc', 'militia'
LEAVE_OUT = {
    'painonrepeatdamagethreshold': 'Titanfall 1 has a part of the health here, Titanfall 2 an amount',
    'heavydamagethresholdamt': 'Titanfall 1 has a part of the health here, Titanfall 2 an amount',
    'painonsurprisehit': 'the pain animations are those of Titanfall 2',
    'defaultmodelname': 'the type names its own body', 'defaultweapon': 'the loadout has the weapon'}
DASH, DASH_TYPE = '_dash_core', 'npc_titan_stryder_rocketeer_dash_core'  # how a Titan dodges with this core
# Every Titan of Titanfall 1 lands with a dome. It takes the place that the kit for a Titanfall has among the passives of Titanfall 2.
PASSIVES = ['', '', 'pas_bubbleshield']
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


def constants(root, names):
    text = '\n'.join(decode((root / 'scripts/vscripts' / f).read_bytes()) for f in ('_consts.nut', '_settings.nut'))
    return {name: re.search(CONSTANT.format(name), text)[1] for name in names}


def icons_of(chassis, script):
    """{setting: material} of the icons that Titanfall 1 shows for a chassis."""
    return {key: re.search(rf'(?m)^\s*const\s+{name.format(chassis.upper())}\s*=\s*"([^"]+)"', script)[1] for key, name in ICONS.items()}


def icon_name(material):
    return f'{ICON_PACK}/{material.casefold()}'


def picture(root, material):
    """(width, height, RGBA pixels) of a HUD material. One that adds its light to the view is as solid as it is bright."""
    values = port_materials.parse_vmt(decode((root / f'materials/vgui/{material}.vmt').read_bytes()))['values']
    texture = root / 'materials' / (re.sub(r'[\\/]+', '/', values['$basetexture']) + '.vtf')
    info = port_vtf_atlas.inspect_vtf_frames(texture)
    with texture.open('rb') as stream:
        stream.seek(info['mip_offsets'][0])
        pixels = port_vtf_atlas.decode_frame(stream.read(info['frame_bytes'][0]), info['width'], info['height'], info['format'])
    if values.get('$additive', '0') != '0':
        for at in range(0, len(pixels), 4):
            if solid := max(pixels[at : at + 3]):
                pixels[at : at + 3] = bytes(value * 255 // solid for value in pixels[at : at + 3])
            pixels[at + 3] = solid
    return info['width'], info['height'], bytes(pixels)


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


def npc_type(row, old, made, routes, classes):
    """The type of a chassis: that of Titanfall 2 with the senses and the melee of Titanfall 1."""
    name = f'npc_titan_{row["chassis"]}'
    chassis, base = values_of(made(name)), values_of(made('npc_titan'))
    values = {'title': f'{row["chassis"].capitalize()} Titan', 'WeaponCapacity': 'FromLoadout',
              'DefaultModelName': row['settings']['global']['bodymodel'], 'npc_titan_player_settings': row['id'],
              **titan_mods.type_values(old, base, {k.casefold() for k in chassis}, LEAVE_OUT)}
    lines = [f'#base "{name}.txt"', '', row['type'], '{', *(f'\t{key}\t\t"{value}"' for key, value in values.items()), '}', '']
    return titan_npcs.convert('\n'.join(lines), routes, classes)


def dash_type(row, made):
    """The same Titan while its dash core runs, as Titanfall 2 has it for its own. A type cannot change the body of an NPC."""
    values = {k: v for k, v in values_of(made(DASH_TYPE)).items() if k.casefold() != 'defaultmodelname'}
    return '\n'.join([f'#base "{row["type"]}.txt"', '', row['type'] + DASH, '{', *(f'\t{key}\t\t"{value}"' for key, value in values.items()), '}', ''])


def core(text, known):
    """The weapon of the core: a core of Titanfall 2 with the times and the scripts of this one."""
    tree = config_edits.block(weapon_config.parse_weapon_config(text).nodes[0].children)
    charge, active = known['TITAN_CORE_CHARGE_TIME'], known['TITAN_CORE_ACTIVE_TIME']
    return config_edits.text(config_edits.edited(tree, {}, {
        'printname': 'Titan Core', 'shortprintname': 'Core', 'readymessage': 'TITAN CORE ONLINE', 'readyhint': '`1%ability 1% `0Activate Titan Core',
        'OnWeaponPrimaryAttack': 'OnAbilityStart_Fusion_Core', 'OnWeaponChargeBegin': 'OnCoreCharge_Fusion_Core',
        'OnWeaponChargeEnd': 'OnCoreChargeEnd_Fusion_Core', 'charge_time': charge, 'chargeup_time': charge,
        'core_duration': active, 'charge_cooldown_delay': active, 'core_build_time': known['TITAN_CORE_BUILD_TIME']}))


def build(job):
    old_root, root, folder = Path(job.sources['tf1']), Path(job.sources['tf2']), job.output / FOLDER
    for mod in (BODIES, WEAPONS, GAMEPLAY):
        if not (job.game / 'mods' / mod).is_dir():
            raise ValueError(f'Install the mod {mod} first')
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    files = SourceFiles(tools, tf2port.Source(tools, profile, 'tf2', root), job.work / 'files')

    def old(route):
        return decode((old_root / route).read_bytes())

    def installed(mod, route):
        return decode((job.game / 'mods' / mod / 'overrides' / route).read_bytes())

    routes = json.loads((job.game / 'mods' / BODIES / 'models.json').read_text(encoding='utf-8'))
    known = constants(old_root, ('TITAN_SHIELD_HEALTH', 'TITAN_DOOMED_HEALTH', 'TITAN_CORE_CHARGE_TIME', 'TITAN_CORE_ACTIVE_TIME', 'TITAN_CORE_BUILD_TIME'))
    rows = [titan_class(chassis, old, files.text, known) for chassis in PRIMARY]
    script = old(HUD_SCRIPT)
    icons = {row['id']: icons_of(row['chassis'], script) for row in rows}
    for row in rows:
        row['settings']['global'].update({key: icon_name(material) for key, material in icons[row['id']].items()})
    materials = sorted({material for named in icons.values() for material in named.values()})
    pictures = rui_universal_port.pack_pictures({icon_name(m): picture(old_root, m) for m in materials}, job.work / 'icons', ICON_PACK)
    models = sorted({routes[m] for row in rows for m in drawn(row, routes, job.report)})
    label = titan_mods.labels(job, files)
    for row in rows:
        for values in (row['settings']['global'], *row['settings']['mods'].values()):
            values.update({key: row['chassis'].capitalize() if values is row['settings']['global'] else label(value)
                           for key, value in values.items() if key.casefold() == 'printname'})

    types, senses = folder / 'overrides' / titan_npcs.SETTINGS, values_of(old('scripts/aisettings/titan.txt'))
    classes = {row['id'] for row in rows}
    for row in rows:
        def made(name):
            return installed(GAMEPLAY, f'{titan_npcs.SETTINGS}{name}.txt')
        write(types / f'{row["type"]}.txt', npc_type(row, senses, made, routes, classes))
        if row['chassis'] == 'stryder':
            write(types / f'{row["type"]}{DASH}.txt', dash_type(row, made))
    npc_mods.add_types(job.game, folder)

    loadouts = [{'titanRef': f'tf1_{chassis}', 'setFile': f'titan_tf1_{chassis}', 'mp_npcUseAllowed': 'true', 'difficulty': '1',
                 'title': chassis.capitalize(), 'passives': PASSIVES,
                 'primary': BECAME.get(primary, primary), 'melee': 'melee_titan_punch', 'ordnance': ORDNANCE, 'special': SPECIAL,
                 'antirodeo': 'mp_titanability_smoke', 'coreAbility': CORE,
                 **{f'{part}Mods': [MOD] for part in ('primary', 'ordnance', 'special')}} for chassis, primary in PRIMARY.items()]
    for name in (*PRIMARY.values(), ORDNANCE, SPECIAL):
        route = f'scripts/weapons/{BECAME.get(name, name)}.txt'
        text = installed(WEAPONS, route)
        source, target = ({key: value for key, (_, value) in config_edits.block(nodes).items() if isinstance(value, str)} for nodes in (
            weapon_config.parse_weapon_config(titan_classes.multiplayer(old(f'scripts/weapons/{name}.txt'))).nodes[0].children,
            weapon_config.parse_weapon_config(text).nodes[0].children))
        write(folder / 'overrides' / route, titan_mods.with_mod(text, MOD, titan_mods.weapon_values(source, target)))
    write(folder / f'overrides/scripts/weapons/{CORE}.txt', core(installed(WEAPONS, f'scripts/weapons/{CORE_FROM}.txt'), known))

    write(folder / DATA, titan_npcs.more('ResourceTF1TitanData_', rows, loadouts, models))
    job.report(f'Making {len(rows)} Titan classes of Titanfall 1')
    titan_mods.add_classes(job, folder, rows, routes, root=root, tools=tools, profile=profile, mods=(BODIES, WEAPONS, GAMEPLAY),
                           drawn=pictures, name=PACK)
