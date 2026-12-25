"""What the menu changes in the user's own Season 3 scripts, as named operations.

An operation whose place is missing stops the build and names itself. The results are overrides, so ReDeploy can merge
them with the changes of other mods and removing the mod restores the game.
"""

from pathlib import Path
import re

from sound_names import QUOTED, event_key
import universal_mod_merge as texts

VSCRIPTS = 'scripts/vscripts/'
SOURCE_EVENTS = VSCRIPTS + 'melee/sh_melee_synced_human.gnut'
KIT = 'pas_enemy_death_icons'
EVENTS = {
    'headshot_death': 'AnimEvent_headshot_death',
    'back_shot_high': 'AnimEvent_back_shot_high',
    'back_shot_low': 'AnimEvent_back_shot_low',
    'mechanical_sparks_sound': 'AnimEvent_mechanical_sparks_sound_event',
}
EXECUTION = """\
		table tf2Loadout = TF2PilotLoadouts_ResolveExecution( attacker )
		if ( "execution" in tf2Loadout && "attackerAnimation3p" in tf2Loadout.execution && "targetAnimation3p" in tf2Loadout.execution )
		{
			// Both actors use the source pair. The stock synced melee still owns alignment, camera and damage.
			attackSequence.thirdPersonAnim = tf2Loadout.execution.attackerAnimation3p
			targetSequence.thirdPersonAnim = tf2Loadout.execution.targetAnimation3p
			tf2AttackerIsReference = tf2Loadout.execution.isAttackerRef || !target.IsPlayer()
			if ( !tf2AttackerIsReference )
			{
				attackSequence.noParent = false
				attackSequence.playerPushable = false
				attackSequence.useAnimatedRefAttachment = true
				attackSequence.attachment = "ref"
				targetSequence.noParent = true
				targetSequence.playerPushable = true
				targetSequence.enablePlanting = true
				targetSequence.useAnimatedRefAttachment = false
			}
		}
"""
KILL_REPORT = f"""

void function TF2PilotLoadouts_KillReportOnDeath( entity player )
{{
	entity localPlayer = GetLocalClientPlayer()
	if ( !IsValid( localPlayer ) || !IsValid( player ) )
		return
	if ( player.GetTeam() != localPlayer.GetTeam() && TF2PilotLoadouts_HasAppliedKit( "{KIT}" ) )
		DeathIcon_OnDeathCallback( player )
}}
"""


class Edit:
    """The text of 1 script while operations change it."""

    def __init__(self, route, text):
        self.route, self.text = route, text

    def sub(self, name, pattern, new):
        self.text, count = re.subn(pattern, new, self.text, flags=re.M)
        if count != 1:
            raise ValueError(f'{self.route} of this game has {count or "no"} places to {name}')

    def after(self, name, pattern, new):
        self.sub(name, f'^{pattern}[^\\n]*\\n', lambda m: m[0] + new)


def function_text(text, name):
    """The whole function `name` of a script, or None."""
    start = re.search(r'^[\w<>, ]*\bfunction ' + name + r'\s*\(', text, re.M)
    if not start:
        return None
    depth = 0
    for mark in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|[{}]', text[start.start() :], re.S):
        depth += {'{': 1, '}': -1}.get(mark[0], 0)
        if mark[0] == '}' and not depth:
            return text[start.start() : start.start() + mark.end()]
    raise ValueError(f'{name} has no end')


def animation_events(edit, source_text):
    """Register the events of the Titanfall 2 execution animations; their functions come from the user's Titanfall 2."""
    known = set(re.findall(r'^\s*AddGlobalAnimEvent\(\s*"(\w+)"', edit.text, re.M))
    rows = [f'\tAddGlobalAnimEvent( "{name}", {EVENTS[name]} )\n' for name in EVENTS if name not in known]
    if not rows:
        return
    edit.after('add animation events', r'\tAddGlobalAnimEvent\( "spawn_awall",', ''.join(rows))
    for name, function in EVENTS.items():
        if name in known or function_text(edit.text, function):
            continue
        body = function_text(source_text, function)
        if not body:
            raise ValueError(f'Titanfall 2 has no {function}, which the event {name} needs')
        edit.text = edit.text.rstrip('\n') + f'\n\n#if SERVER\n{body}\n#endif\n'


def execution_assets(edit, source_text, routes, sounds):
    """Give the execution script of the game the models and sounds of Titanfall 2.

    routes: {source model in small letters: its new route}. sounds: {source event: its new name}, from the report of the bank.

    Both games name a prop by the same constant, or make it in a function of the same name. The same functions play the sounds.
    """
    constant = re.compile(r'^((?:global )?const (\w+) = \$)"([^"\n]+)"', re.M)
    literal = re.compile(r'\bCreatePropDynamic\( ?\$"([^"\n]+)"')
    named = {m[2]: routes[m[3].casefold()] for m in constant.finditer(source_text) if m[3].casefold() in routes}
    edit.text = constant.sub(lambda m: f'{m[1]}"{named[m[2]]}"' if m[2] in named else m[0], edit.text)
    sounds = {event_key(old): new for old, new in sounds.items()}
    for name in re.findall(r'^\w[\w<>, ]* function (\w+)\(', source_text, re.M):
        body, source = function_text(edit.text, name) or '', function_text(source_text, name)
        said = sounds.keys() & set(map(event_key, QUOTED.findall(source)))
        new = QUOTED.sub(lambda m: f'"{sounds[event_key(m[1])]}"' if event_key(m[1]) in said else m[0], body)
        if new != body:
            edit.text = edit.text.replace(body, new)
        ours, theirs = literal.findall(new), literal.findall(source)
        if len(ours) == len(theirs) == 1 and theirs[0].casefold() in routes:
            edit.text = edit.text.replace(f'$"{ours[0]}"', f'$"{routes[theirs[0].casefold()]}"')


def executions(edit, source_text):
    edit.after('choose who leads', r'\tFirstPersonSequenceStruct targetSequence', '\tbool tf2AttackerIsReference = true\n')
    edit.after(
        'use the chosen execution',
        r'\t+targetSequence\.thirdPersonAnim = string\( ?CharacterExecution_GetVictimAnimSeq\(', EXECUTION,
    )
    edit.sub(
        'start the chosen execution',
        r'^\tthread FirstPersonSequence\( attackSequence, attacker \)[^\n]*\n'
        r'\tthread FirstPersonSequence\( targetSequence, target, attacker \)[^\n]*\n',
        lambda m: '\tif ( tf2AttackerIsReference )\n\t{\n' + re.sub('^', '\t', m[0], flags=re.M).rstrip('\t') + '\t}\n\telse\n\t{\n'
        '\t\tthread FirstPersonSequence( targetSequence, target )\n'
        '\t\tthread FirstPersonSequence( attackSequence, attacker, target )\n\t}\n',
    )


def kill_report(edit, source_text):
    edit.after(
        'watch deaths', r'\t//AddOnDeathCallback\( "player", DeathIcon_OnDeathCallback \)',
        '\tAddOnDeathCallback( "player", TF2PilotLoadouts_KillReportOnDeath )\n',
    )
    edit.sub(
        'show enemy deaths',
        r'^(\tif \( localPlayer\.GetTeam\(\) != otherPlayer\.GetTeam\(\)) \)',
        lambda m: f'{m[1]} && !TF2PilotLoadouts_HasAppliedKit( "{KIT}" ) )',
    )
    edit.text = edit.text.rstrip('\n') + KILL_REPORT


def health_regen(edit, source_text):
    """The regen kit replaces the game's own health regeneration while it is active."""
    edit.after(
        'pause the normal regeneration', r'bool function HealthRegen_IsPlayerAllowed\([^\n]*\n\{',
        '\tif ( TF2PilotLoadouts_IsHealthRegenActive( player ) )\n\t\treturn false\n\n',
    )


SCRIPTS = {
    '_health_regen.gnut': health_regen,
    '_anim.gnut': animation_events,
    'melee/sh_melee_synced.gnut': executions,
    'client/cl_indicators_hud.gnut': kill_report,
}


def write_override(game_folder, name, change, folder):
    """Write 1 changed script below folder/overrides, in the encoding and with the line ends of the user's file."""
    route = VSCRIPTS + name
    path = Path(game_folder) / 'platform' / route
    if not path.is_file():
        raise ValueError(f'This game has no {route}')
    raw, encoding = texts.decode(path.read_bytes())
    newline = '\r\n' if '\r\n' in raw else '\n'
    edit = Edit(route, raw.replace('\r\n', '\n'))
    change(edit)
    target = Path(folder) / 'overrides' / route
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(texts.encode(edit.text.replace('\n', newline), encoding))


def write_overrides(game_folder, source_script, folder):
    for name, change in SCRIPTS.items():
        source = source_script(SOURCE_EVENTS) if change is animation_events else ''
        write_override(game_folder, name, lambda edit: change(edit, source), folder)


def write_execution_assets(game_folder, source_text, routes, sounds, folder):
    """For the mod that ships the props and their bank. ReDeploy merges this with the changes that write_overrides makes to the same script."""
    write_override(game_folder, '_anim.gnut', lambda edit: execution_assets(edit, source_text, routes, sounds), folder)
