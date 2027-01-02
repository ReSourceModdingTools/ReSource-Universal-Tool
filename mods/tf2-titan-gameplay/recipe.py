"""The Titans of Titanfall 2 for players and as NPCs: classes, NPC types, loadouts, damage and voices. titan-systems makes them work."""

from pathlib import PurePosixPath
import sys

import rut_paths

for _folder in ('modules/RePort/porting', 'modules/ReBuild/ai_authoring', 'modules/ReInterface/rui'):
    if str(rut_paths.ROOT / _folder) not in sys.path:
        sys.path.insert(0, str(rut_paths.ROOT / _folder))

import ai_data  # noqa: E402
import npc_mods  # noqa: E402
import runtime_skins  # noqa: E402
import titan_classes  # noqa: E402
import titan_damage  # noqa: E402
import titan_impacts  # noqa: E402
import titan_mods  # noqa: E402
import port_sounds  # noqa: E402
import titan_npcs  # noqa: E402
import titan_voices  # noqa: E402
import titans  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

FOLDER = 'mods/ResourceTitansGameplay'  # the game loads paks in the order of the folder names and never waits for a later one: this name comes after ResourceTitans
BODIES = 'ResourceTitans'  # made by tf2-titans
WEAPONS = 'ResourceTitanWeapons'  # made by tf2-titan-weapons
SYSTEMS = 'ResourceTitansCore'  # made by titan-systems
LANDING = 'scripts/vscripts/titan/_titan_hotdrop.gnut'
DATA = 'scripts/vscripts/sh_resource_tf2_titan_roster_data.gnut'
VOICE = 'scripts/vscripts/sh_resource_tf2_titan_voice_lines.gnut'
DAMAGE = 'scripts/vscripts/cl_resource_tf2_titan_damage.gnut'


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')


def voice_lines(job, tools, root, common, rows):
    """The script with what the Titans say to their Pilot; without the sound bank of the source game the Titans stay silent."""
    from miles_v13_import import LegacyBank

    conversations = titan_mods.table(tools, common, 'titan_os_conversations', job.work / 'conversations')
    bank = port_sounds.source_install([root])[1]
    if bank is None:
        job.report('The source game has no sound bank, so the Titans do not speak')
    names = titan_voices.voices(rows)
    spoken = titan_voices.lines(names, [row['conversationname'] for row in conversations], LegacyBank(bank).events if bank else ())
    if bank and (silent := [name for name in names if name not in spoken]):
        job.report('These Titan voices have no sounds in the source game: ' + ', '.join(silent))
    return titan_voices.lines_script('ResourceTF2TitanVoiceLines_', spoken)


def nose_arts(entries, routes):
    """[(converted model, the skin mods of its nose arts)] from the list of the source game with the skins of its models."""
    mods = {route: runtime_skins.decal_mods(entries.get(PurePosixPath(model.replace('\\', '/')).name.casefold(), {})) for model, route in routes.items()}
    return sorted((route, names) for route, names in mods.items() if names)


def npc_types(job, folder, files, classes, routes, label, landing):
    """Write the types. Season 3 has 2 of the types itself; those get the class and body of the source game."""
    texts, missing = titan_npcs.types(files.names, files.text, classes)
    if missing:
        job.report(f'{len(missing)} NPC types name a class that Titanfall 2 itself does not have: ' + ', '.join(sorted(missing)))
    out = folder / 'overrides'
    index = {name.casefold() for name in ai_data.index_names([job.game])}
    for name, text in texts.items():
        text = landing.setting(text)
        if f'{name}.txt' in index:
            own = titan_npcs.flat(text)
            rows = [(key, pattern.search(own)) for key, pattern in (('DefaultModelName', titan_npcs.MODEL), ('npc_titan_player_settings', titan_npcs.CLASS))]
            values = {key: titan_npcs.convert(found[0], routes, classes).split('"')[1] for key, found in rows if found}
            if found := titan_impacts.SETTING.search(own):
                values[found['key']] = found['value']
            npc_mods.set_values(job.game, folder, f'{name}.txt', [{'key': k, 'value': v} for k, v in values.items()])
        else:
            write(out / titan_npcs.SETTINGS / f'{name}.txt', titan_npcs.convert(text, routes, classes, label))
    npc_mods.add_types(job.game, folder)
    return sorted(texts)


def build(job):
    ((source_id, root),) = job.sources.items()
    folder = job.output / FOLDER
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    source = tf2port.Source(tools, profile, source_id, root)
    files = SourceFiles(tools, source, job.work / 'files')
    rows = titan_classes.roster(files.names, files.text)
    if not rows:
        raise ValueError(f'{source.data["label"]} has no Titan classes')
    everything = titans.roster(files.names, files.text)
    routes = titan_mods.converted_models(job, tools, profile, source, sorted({m for r in rows for m in r['models']} | set(titans.models(everything))), BODIES)
    damage = titan_damage.families(files.names, files.text)
    broken = {**routes, **titan_mods.converted_models(job, tools, profile, source, titan_damage.gibs(damage), BODIES)}
    write(folder / DAMAGE, titan_damage.script(damage, titan_damage.bodies(rows, damage), broken, titan_damage.helpers(damage, files.text)))
    common = source.package('common')
    properties = titan_npcs.with_passives(titan_mods.table(tools, common, 'titan_properties', job.work / 'table'),
                                          titan_mods.table(tools, common, 'default_titan_loadouts', job.work / 'defaults'))
    label = titan_mods.labels(job, files)
    # Gives the classes and types the names of the tables that titan-systems has.
    landing = titan_impacts.LandingTables(files, job.game, (job.game / 'platform' / LANDING).read_text(encoding='utf-8', errors='replace'), rows, titan_impacts.NAMESPACE)
    kinds = npc_types(job, folder, files, {row['id']: row['settings']['global']['bodymodel'] for row in rows}, routes, label, landing)
    for row in rows:
        for values in (row['settings']['global'], *row['settings']['mods'].values()):
            values.update({key: label(value) for key, value in values.items() if key.casefold() == 'printname'})
    write(folder / DATA, titan_npcs.more('ResourceTF2TitanRoster_', rows, properties, sorted(set(routes.values())), nose_arts(source.runtime_skins(), routes)))
    write(folder / VOICE, voice_lines(job, tools, root, common, rows))
    job.report(f'Making {len(rows)} Titan classes and {len(kinds)} NPC types')
    # The mods this one is made for count even while the user has them switched off.
    titan_mods.add_classes(job, folder, rows, routes, source=source, tools=tools, profile=profile, mods=(BODIES, WEAPONS, SYSTEMS))
