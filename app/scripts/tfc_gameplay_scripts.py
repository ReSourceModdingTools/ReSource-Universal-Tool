"""Standalone S3 mod entries. Merge the compile list when composing mods."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from map_naming import is_map_name
from hashlib import sha256
import re

# Native survival/winterexpress own live deployment, scoring and end conditions.
# Only the SDK's empty TDM mode gets a score loop. Avoid overriding other modes.
FLOW = """
struct
{
    array<entity> starts
    array<entity> spawns
    array<entity> fallback
} rut

"""
ENCOUNTER_FLOW = """
// A playlist may opt into a named encounter. Leave linked spawners to
// TriggerSpawnThink, which owns editor links and their one-shot semantics.
struct
{
    bool started
} rutCampaign

// CommonNPCOnSpawned already runs AssaultLinkedMoveTarget. Bridge legacy
// target chains before the first wave without duplicating that thread.
bool function RUT_IsMoveNode( entity node )
{
    string kind = GetEditorClass( node )
    return kind == "info_move_target" || kind == "info_move_animation"
}

void function RUT_LinkRoutes()
{
    foreach ( entity node in GetEntArrayByClass_Expensive( "info_target" ) )
    {
        if ( !IsValid( node ) || !RUT_IsMoveNode( node ) || node.GetLinkEntArray().len() != 0 )
            continue
        string destination = node.GetTarget_Deprecated()
        if ( destination == "" )
            continue
        entity nextNode = Entities_FindByName( null, destination )
        while ( IsValid( nextNode ) )
        {
            if ( nextNode != node && RUT_IsMoveNode( nextNode ) )
                node.LinkToEnt( nextNode )
            nextNode = Entities_FindByName( nextNode, destination )
        }
    }
}

// Optional squad and fallback route for the selected group. Authored
// squads and native movement links always take priority.
void function RUT_SetupGroupMember( entity npc )
{
    if ( !IsValid( npc ) || !npc.IsNPC() )
        return
    string squad = GetCurrentPlaylistVarString( "rut_encounter_squad", "" )
    if ( squad != "" && npc.kv.squadname == "" )
        SetSquad( npc, MakeSquadName( npc.GetTeam(), squad ) )
    string route = GetCurrentPlaylistVarString( "rut_encounter_route", "" )
    if ( route == "" || npc.GetTarget_Deprecated() != "" || npc.GetLinkEntArray().len() != 0 )
        return
    foreach ( entity node in GetEntArrayByScriptName( route ) )
    {
        if ( !IsValid( node ) )
            continue
        if ( RUT_IsMoveNode( node ) )
        {
            thread AssaultMoveTarget( npc, node )
            return
        }
        if ( node.GetClassName() == "assault_assaultpoint" )
        {
            npc.AssaultPoint( node.GetOrigin() )
            if ( node.HasKey( "arrivaltolerance" ) )
                npc.AssaultSetGoalRadius( float( node.GetValueForKey( "arrivaltolerance" ) ) )
            if ( node.HasKey( "faceAssaultPointAngles" ) && node.GetValueForKey( "faceAssaultPointAngles" ) == "1" )
                npc.AssaultSetAngles( node.GetAngles(), true )
            return
        }
    }
}

void function RUT_SpawnGroup( string group )
{
    array<string> classes = [
        "npc_anchor", "npc_bish", "npc_bullseye", "npc_drone",
        "npc_drone_cloak", "npc_drone_worker", "npc_dropship", "npc_dummie",
        "npc_flyer", "npc_frag_drone", "npc_goliath", "npc_gunship",
        "npc_gunship_scripted", "npc_marvin", "npc_operator", "npc_pilot",
        "npc_pilot_elite", "npc_prowler", "npc_saito", "npc_sarah",
        "npc_soldier", "npc_spectre", "npc_spider", "npc_stalker",
        "npc_super_spectre", "npc_support", "npc_titan", "npc_turret_mega",
        "npc_turret_sentry"
    ]
    table<entity, bool> started
    foreach ( string baseClass in classes )
    {
        foreach ( entity spawner in GetSpawnerArrayByClassName( baseClass ) )
        {
            if ( !IsValid( spawner ) || spawner in started )
                continue
            table kvs = spawner.GetSpawnEntityKeyValues()
            if ( !( "script_name" in kvs ) || string( kvs.script_name ) != group )
                continue
            bool linked = false
            foreach ( entity parentEnt in spawner.GetLinkParentArray() )
            {
                if ( IsValid( parentEnt ) && GetEditorClass( parentEnt ) == "trigger_spawn" )
                    linked = true
            }
            if ( linked )
                continue
            started[spawner] <- true
            thread TriggerSpawnSpawner( spawner )
        }
    }
}

void function RUT_StartEncounter()
{
    string group = GetCurrentPlaylistVarString( "rut_encounter", "" )
    if ( group == "" || rutCampaign.started )
        return
    rutCampaign.started = true
    RUT_SpawnGroup( group )
}

"""
FLOW += ENCOUNTER_FLOW + """
void function RUT_LoadPoints()
{
    rut.starts = GetEntArrayByClass_Expensive( "info_spawnpoint_human_start" )
    rut.spawns = GetEntArrayByClass_Expensive( "info_spawnpoint_human" )
    rut.fallback = GetEntArrayByClass_Expensive( "info_player_start" )
}

void function RUT_Place( entity player, bool starting )
{
    array<entity> choices
    array<entity> neutral
    array<entity> first = starting ? rut.starts : rut.spawns
    array<entity> second = starting ? rut.spawns : rut.starts
    foreach ( array<entity> points in [ first, second, rut.fallback ] )
    {
        foreach ( entity point in points )
        {
            if ( !IsValid( point ) )
                continue
            if ( point.GetTeam() == player.GetTeam() )
                choices.append( point )
            else if ( point.GetTeam() == 0 )
                neutral.append( point )
        }
        if ( choices.len() > 0 )
            break
    }
    if ( choices.len() == 0 )
        choices = neutral
    if ( choices.len() == 0 )
        return
    entity spot = choices[ RandomInt( choices.len() ) ]
    player.SetOrigin( spot.GetOrigin() )
    player.SetAngles( spot.GetAngles() )
}

void function RUT_SelectSpawn( entity player )
{
    if ( GetGameState() == eGameState.WaitingForPlayers )
        RUT_Place( player, true )
}

void function RUT_Join( entity player )
{
    if ( player.GetTeam() != TEAM_IMC && player.GetTeam() != TEAM_MILITIA )
    {
        bool imc = GetPlayerArrayOfTeam( TEAM_IMC ).len() <= GetPlayerArrayOfTeam( TEAM_MILITIA ).len()
        SetTeam( player, imc ? TEAM_IMC : TEAM_MILITIA )
    }
    if ( !IsAlive( player ) )
        DecideRespawnPlayer( player )
    RUT_Place( player, true )
}

void function RUT_Round()
{
    GameRules_SetTeamScore( TEAM_IMC, 0 )
    GameRules_SetTeamScore( TEAM_MILITIA, 0 )
    foreach ( entity player in GetPlayerArray() )
        RUT_Join( player )
}

void function RUT_Connected( entity player )
{
    if ( GetGameState() == eGameState.Playing )
        RUT_Join( player )
}

void function RUT_Respawn( entity player )
{
    wait GetCurrentPlaylistVarFloat( "respawn_delay", 5.0 )
    if ( IsValid( player ) && !IsAlive( player ) && GetGameState() == eGameState.Playing )
    {
        DecideRespawnPlayer( player )
        RUT_Place( player, false )
    }
}

void function RUT_Killed( entity victim, entity attacker, var damageInfo )
{
    if ( GetGameState() != eGameState.Playing )
        return
    if ( IsValid( attacker ) && attacker.IsPlayer() && attacker.GetTeam() != victim.GetTeam() )
    {
        int team = attacker.GetTeam()
        int score = GameRules_GetTeamScore( team ) + 1
        GameRules_SetTeamScore( team, score )
        if ( score >= GetCurrentPlaylistVarInt( "scorelimit", 50 ) )
        {
            SetGameState( eGameState.Postmatch )
            return
        }
    }
    thread RUT_Respawn( victim )
}
"""

ENCOUNTER_INIT = """
    AddCallback_EntitiesDidLoad( RUT_LinkRoutes )
    string encounterGroup = GetCurrentPlaylistVarString( "rut_encounter", "" )
    if ( encounterGroup != "" )
    {
        AddSpawnCallback_ScriptName( encounterGroup, RUT_SetupGroupMember )
        AddCallback_GameStateEnter( eGameState.Playing, RUT_StartEncounter )
    }
"""
INIT = ENCOUNTER_INIT + """
    string mode = GameRules_GetGameMode()
    if ( mode == "survival" || mode == "winterexpress" || mode == "tdm" )
    {
        AddCallback_EntitiesDidLoad( RUT_LoadPoints )
        AddCallback_OnPlayerRespawned( RUT_SelectSpawn )
    }
    if ( mode == "tdm" )
    {
        AddCallback_GameStateEnter( eGameState.Playing, RUT_Round )
        AddCallback_OnClientConnected( RUT_Connected )
        AddCallback_OnPlayerKilled( RUT_Killed )
    }
"""


def campaign_sequences(source, groups):
    """Extract opt-in straight-line spawn blocks, never execute source code.

    Campaign scripts commonly bind an array to a named spawner lookup then
    pass it to SpawnFromSpawnerArray. A statement we cannot translate ends
    the block, so conditionals and loops never become unconditional actions
    inside an earlier sequence. Labels identify source function and line.
    """
    ident = r'[A-Za-z_][A-Za-z0-9_]{0,95}'
    label = r'"([A-Za-z0-9_.-]{1,127})"'
    lookup = r'Get(?:Spawner|Ent)ArrayByScriptName\s*\(\s*' + label + r'\s*\)'
    assign = r'(?:array\s*<\s*entity\s*>\s+)?(' + ident + r')\s*=\s*'
    bind = re.compile(assign + lookup)
    spawn = re.compile('(?:' + assign + r')?SpawnFromSpawnerArray\s*\(\s*(?:' + lookup + '|(' + ident + r'))\s*\)')
    waitflag = re.compile(r'(FlagWait|FlagWaitClear)\s*\(\s*' + label + r'\s*\)')
    header = re.compile(r'(?:[a-zA-Z0-9_<>]+\s+)?function\s+(' + ident + r')\s*\(')
    comments = re.compile(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*[\s\S]*?(?:\*/|\Z)')
    source = comments.sub(lambda m: m[0] if m[0].startswith('"') else ' ' + '\n' * m[0].count('\n'), source)
    result, bindings, actions = {}, {}, []
    function = ''
    first = 0

    def finish():
        while actions and actions[-1][0] != 'spawn':
            actions.pop()
        if actions and function:
            result[f'{function}_{first}'] = actions.copy()
        bindings.clear()
        actions.clear()

    for i, raw in enumerate(source.splitlines(), 1):
        line = raw.strip().removesuffix(';').strip()
        if not line:
            continue
        if not actions:
            first = i
        if match := header.match(line):
            finish()
            function = match[1]
        elif match := bind.fullmatch(line):
            bindings[match[1]] = match[2]
        elif match := spawn.fullmatch(line):
            group = match[2] or bindings.get(match[3])
            if group not in groups:
                finish()
                continue
            actions.append(('spawn', group))
            bindings.pop(match[1], None)
        elif match := waitflag.fullmatch(line):
            actions.append((match[1], match[2]))
        elif match := re.fullmatch(r'wait\s+([0-9]{1,4}(?:\.[0-9]{1,6})?)', line):
            actions.append(('wait', match[1]))
        else:
            finish()
    finish()
    return result


def _sequence_code(sequences):
    # Only emit literal identifiers and fixed SDK calls. The generated code
    # never contains an expression copied from a campaign script.
    body = [
        'void function RUT_RunSequence()',
        '{',
        '    string key = GetCurrentPlaylistVarString( "rut_campaign_sequence", "" )',
    ]
    for label, steps in sequences.items():
        if not re.fullmatch(r'[A-Za-z0-9_]{1,120}', label):
            raise ValueError('Unsafe campaign sequence identifier')
        body.extend([f'    if ( key == "{label}" )', '    {'])
        for action, value in steps:
            if action == 'wait' and re.fullmatch(r'[0-9]{1,4}(?:\.[0-9]{1,6})?', value):
                body.append(f'        wait {float(value)}')
            elif re.fullmatch(r'[A-Za-z0-9_.-]{1,127}', value) and action == 'spawn':
                body.append(f'        RUT_SpawnGroup( "{value}" )')
            elif re.fullmatch(r'[A-Za-z0-9_.-]{1,127}', value) and action in ('FlagWait', 'FlagWaitClear'):
                body.extend(
                    [
                        f'        if ( !FlagExists( "{value}" ) )',
                        f'            FlagInit( "{value}" )',
                        f'        {action}( "{value}" )',
                    ]
                )
            else:
                raise ValueError('Invalid encounter action')
        body.extend(['        return', '    }'])
    body.extend(
        [
            '}',
            'void function RUT_StartSequence()',
            '{',
            '    if ( rutCampaign.started )',
            '        return',
            '    rutCampaign.started = true',
            '    thread RUT_RunSequence()',
            '}',
        ]
    )
    return '\n'.join(body)


def map_mod_id(name):
    prefix = 'ReSource.Map.'
    suffix = ''.join('.' + chr(ord('a') + int(c)) if '0' <= c <= '9' else c for c in name)
    if len(prefix + suffix) <= 64:
        return prefix + suffix
    value = 14695981039346656037
    for byte in name.encode('ascii'):
        value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return prefix + suffix[:32] + '..' + ''.join(chr(97 + int(c, 16)) for c in f'{value:016x}')


def scripts(name, models, effects, has_spawns, has_encounters=False, sequences=None):
    if not is_map_name(name):
        raise ValueError('Unsafe S3 map name')
    mod = map_mod_id(name)
    filename = 'resource_particles_' + sha256((mod + '\0' + name).encode()).hexdigest()[:24] + '.gnut'
    calls = [f'    if ( GetMapName() != "{name}" )\n        return']
    for kind, values in [('Model', models), ('ParticleSystem', effects)]:
        for value in sorted(set(values)):
            if not re.fullmatch(r'[A-Za-z0-9_/ .-]{1,512}', value) or '..' in value or value.startswith('/'):
                raise ValueError('Invalid precache asset name')
            calls.append(f'    Precache{kind}( $"{value}" )')
    lines = []
    for vm, prefix in [('SERVER', ''), ('CLIENT', 'Client'), ('UI', 'UI')]:
        fn = prefix + 'CodeCallback_' + mod.replace('.', '_') + '_ModInit'
        lines.extend([f'#if {vm}', 'global function ' + fn, f'void function {fn}()', '{'])
        if vm != 'UI':
            lines.extend(calls)
        flow = has_spawns and vm == 'SERVER'
        encounters_only = (has_encounters or sequences) and not flow and vm == 'SERVER'
        if flow:
            lines.append(INIT)
        elif encounters_only:
            lines.append(ENCOUNTER_INIT)
        if sequences and vm == 'SERVER':
            lines.extend(
                [
                    '    if ( encounterGroup == "" && GetCurrentPlaylistVarString( "rut_campaign_sequence", "" ) != "" )',
                    '        AddCallback_GameStateEnter( eGameState.Playing, RUT_StartSequence )',
                ]
            )
        lines.append('}')
        if flow:
            lines.append(FLOW)
        elif encounters_only:
            lines.append(ENCOUNTER_FLOW)
        if sequences and vm == 'SERVER':
            lines.append(_sequence_code(sequences))
        lines.append('#endif')
    return {
        'scripts/vscripts/' + filename: ('\n'.join(lines) + '\n').encode(),
        'scripts/vscripts/scripts.rson': f'When: "SERVER || CLIENT || UI"\nScripts:\n[\n    {filename}\n]\n'.encode(),
    }
