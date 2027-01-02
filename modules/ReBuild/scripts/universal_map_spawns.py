"""Original source-linked player spawn restoration for supported target classes.

The generated standalone script augments team staging and the SDK TDM stub.
The installed survival and winterexpress playlists own live match rules.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'modules/ReInterface/rui'))
from weapon_config import parse_keyvalues  # noqa: E402


from map_naming import is_map_name
import copy
import hashlib
import json
import math
from pathlib import Path
from tfc_gameplay_scripts import scripts
import re
from universal_map_tf2_s3_entities import text_budget


def playlists(game):
    """The names of the playlists that a game has, from its own file."""
    file = Path(game) / 'platform/playlists_r5_patch.txt'
    rows = parse_keyvalues(file.read_text(encoding='utf-8-sig', errors='replace')).nodes
    return [row.key.value for top in rows for part in top.children if part.key.value.casefold() == 'playlists'
            for row in part.children]


def restore(bootstrap_path, output, *, map_name, playlist=None, game=None):
    source = Path(bootstrap_path).resolve(strict=True)
    if source.stat().st_size > text_budget():
        raise ValueError('Spawn bootstrap exceeds the available memory')
    raw = source.read_bytes()
    original = json.loads(raw)
    if original.get('schema') != 'resource-map-world-bootstrap-entities-v1':
        raise ValueError('Player spawn restoration needs a source bootstrap')
    if not is_map_name(map_name):
        raise ValueError('Invalid explicit map name')
    if playlist is not None:
        if not game:
            raise ValueError('A playlist needs the folder of the game that has it (--game-root)')
        names = {name.casefold(): name for name in playlists(game)}
        if playlist.casefold() not in names:
            raise ValueError(f'{game} has no playlist {playlist}. It has: {", ".join(sorted(names.values()))}')
        playlist = names[playlist.casefold()]
    result = copy.deepcopy(original)
    selected = {row['entity'] for row in result['entities']}
    classes = {'info_spawnpoint_human', 'info_spawnpoint_human_start'}
    added, pending, counts, teams = [], [], {}, {}
    # The entity converter can already have included all or part of the player set.
    for row in result['entities']:
        if row['classname'] in classes:
            values = dict(row['properties'])
            team = values.get('TeamNum', values.get('teamnum', values.get('teamnumber', '0')))
            teams[team] = teams.get(team, 0) + 1
            counts[row['classname']] = counts.get(row['classname'], 0) + 1
            added.append(row['entity'])
    for row in result['deferred_entities']:
        name = row.get('classname')
        if name not in classes:
            pending.append(row)
            continue
        if row.get('native_factory_registered') is not True or row.get('native_class') != 'CHumanSpawnPoint':
            pending.append(row)
            continue
        if row['entity'] in selected:
            raise ValueError('Duplicate player spawn identity')
        pairs = row.get('source_properties')
        if not isinstance(pairs, list):
            raise ValueError('Invalid source player spawn metadata')
        kept, omitted, seen = [], [], set()
        for key, value in pairs:
            if (
                not all(
                    isinstance(s, str) and not any(c in s for c in ('\0', '\r', '\n'))
                    for s in (key, value)
                )
                or key in seen
            ):
                raise ValueError('Invalid/duplicate source player spawn KV')
            seen.add(key)
            # These are new target point definitions, not source visual prop
            # imports. Their positions/teams and selection metadata are carried;
            # editor meshes are not dependencies of the gameplay spawn location.
            if key == 'model' or key == 'editorclass' or key.startswith('_resource_'):
                omitted.append([key, value])
                continue
            # Preserve authored fields accepted by the registered spawn factory.
            if key in {'origin', 'angles'}:
                values = [float(s) for s in value.split()]
                if len(values) != 3 or not all(math.isfinite(x) and abs(x) <= 3.4028234663852886e38 for x in values):
                    raise ValueError('Unbounded source player spawn transform')
            if key in {'teamnumber', 'TeamNum', 'teamnum'} and (
                not re.fullmatch(r'[+-]?\d+', value) or not -(2**31) <= int(value) < 2**31
            ):
                raise ValueError('Invalid source player spawn team')
            kept.append([key, value])
        if not {'classname', 'origin'} <= seen:
            raise ValueError('Player spawn has no class or original origin')
        values = dict(kept)
        explicit = [values[key] for key in ('TeamNum', 'teamnum') if key in values]
        # Preserve source case-sensitive KVs as authored; do not silently make
        # teamnumber overwrite an explicit TeamNum/teamnum field.
        team = explicit[0] if explicit else values.get('teamnumber', '0')
        teams[team] = teams.get(team, 0) + 1
        counts[name] = counts.get(name, 0) + 1
        target = dict(
            entity=row['entity'],
            classname=name,
            properties=kept,
            deferred_properties=omitted,
            source_entity=copy.deepcopy(row),
            spawn_restoration=dict(
                native_class='CHumanSpawnPoint',
                source_team=team,
                policy='Original source human spawn position, orientation, team and selection KVs; target point '
                       'definition has no editor model dependency. Existing playlist owns gameplay.',
            ),
        )
        result['entities'].append(target)
        added.append(row['entity'])
        selected.add(row['entity'])
    if not added:
        raise ValueError('No supported source human spawnpoints')

    def quoted(s):
        return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'

    text = ''.join(
        '{\n' + ''.join(quoted(key) + ' ' + quoted(value) + '\n' for key, value in row['properties']) + '}\n'
        for row in result['entities']
    )
    result.update(
        deferred_entities=pending,
        entity_text=text,
        entity_text_sha256=hashlib.sha256(text.encode()).hexdigest(),
        included_entity_count=len(result['entities']),
        deferred_entity_count=len(pending),
        human_spawns_restored=True,
        human_spawn_count=len(added),
        human_spawn_class_counts=counts,
        human_spawn_team_counts=teams,
        human_spawn_entities=added,
        human_spawn_base_bootstrap=dict(path=str(source), sha256=hashlib.sha256(raw).hexdigest()),
        gamemode_parity=False,
        engine_ready=False,
    )
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    (output / 'bootstrap.json').write_text(json.dumps(result, indent=2))
    (output / 'entities.ent').write_text(text, newline='\n')
    # A standalone script contribution for hosts without the gameplay receipt.
    # A composed mod uses the combined preloader from the gameplay stage once.
    for route, data in scripts(map_name, (), (), True).items():
        path = output / route
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    commands = []
    if playlist:
        commands.append('launchplaylist ' + playlist)
    commands.append('map ' + map_name)
    (output / 'start-map.cfg').write_text(
        '// Original map startup; uses the installed SDK playlist and game rules.\n' + '\n'.join(commands) + '\n'
    )
    (output / 'START MAP.txt').write_text(
        'Restored original human spawn locations and team starts.\n'
        'Use your existing supported SDK playlist; this package does not introduce game rules.\n'
        'SDK launcher arguments: +map '
        + map_name
        + ((' +launchplaylist ' + playlist) if playlist else ' +launchplaylist YOUR_EXISTING_PLAYLIST')
        + '\n'
        'For TDM, include the generated server callbacks and select a configured TDM playlist. Merge scripts.rson with '
        'the mod compile list.\n'
        'Source Titan, dropship, droppod and flag-objective spawns remain deferred; they are not Apex player respawn '
        'locations.\n'
    )
    return result
