"""Titanfall 2 movement for every pilot of the user's Season 3, as 1 small pak for clients and 1 for servers."""

from pathlib import Path
import sys

import rut_paths

sys.path.insert(0, str(rut_paths.ROOT / 'modules/RePort/porting'))

import universal_tf2port as tf2port  # noqa: E402
from pilots import movement_profile, player_settings  # noqa: E402

FOLDER = 'mods/ReSourceTF2Movement'
PACK = 'resource_tf2_movement'
CLASS_FILE = 'pilot_mp.set'
PILOT = 2  # generalClass of a player class: 0 spectator, 2 pilot


def changed(document, values, poses):
    fields = document['data']['fields']
    rows = next(f['value'] for f in fields if f['name'] == 'poseSettings')
    # The layout has poses that Titanfall 2 does not have; those stay.
    poses = [player_settings.settings_object(row, poses[i] if i < len(poses) else {}) for i, row in enumerate(rows)]
    return player_settings.settings_object(fields, {**values, 'poseSettings': poses})


def build(job):
    profile, tools = tf2port.load_profile(), tf2port.Tools()
    (source_id, root), = job.sources.items()
    source = tf2port.Source(tools, profile, source_id, root)
    read = movement_profile.extract_sets(tools, source)
    job.report('Reading the movement values of Titanfall 2')
    chain = movement_profile.lineage(lambda name: read(name, job.work / 'sets'), CLASS_FILE)
    native = None
    for platform in profile['port']['platforms']:
        stock = job.game / 'paks' / platform / 'common.rpak'
        if not stock.is_file():
            continue
        work = job.work / platform
        game_settings = player_settings.StockSettings(tools, stock.parent, work)
        found = game_settings.export(['settings/player'], work / 'export')
        pilots = {n: d for n, d in found.items() if player_settings.value_of(d, 'generalClass') == PILOT
                  and d['data']['layout']['name'] == player_settings.PLAYER_LAYOUT}
        if not pilots:
            raise ValueError(f'{stock.parent} has no pilot settings')
        job.report(f'Making the movement of {len(pilots)} pilots')
        assets = {}
        with game_settings:
            for name, document in pilots.items():
                fields = document['data']['fields']
                native = native or movement_profile.native_defaults(source.file('server.dll'), fields)
                values, poses, _ = movement_profile.profile(fields, chain, native)
                assets[name] = {'layoutAsset': player_settings.PLAYER_LAYOUT, 'uniqueId': document['data']['uniqueId'],
                                'settings': changed(document, values, poses), **game_settings.modifiers(document)}
        layout = next(iter(pilots.values()))['data']['layout']
        pak = player_settings.pack(PACK, assets, {player_settings.PLAYER_LAYOUT: layout}, work, game_settings.packages)
        tf2port.stage_paks([pak], job.output / FOLDER, platform)
    if native is None:
        raise ValueError(f'{job.game} has no common.rpak')
