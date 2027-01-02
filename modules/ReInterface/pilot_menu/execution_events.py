"""The events of the Titanfall 2 execution animations, for a game whose own scripts do not answer them.

An execution animation calls script functions by event names: it hands over the knife or the pistol, sets up the wall and
the decoys, and plays the sounds. Titanfall 2 binds these names for each execution. What the game at hand lacks is taken
from the user's Titanfall 2, and where executions bind a name to different functions, the animation that runs decides.
"""

from pathlib import Path
import re

from pilot_menu.stock import EVENTS, VSCRIPTS, Edit, function_text, needed, write_override
from sound_names import QUOTED, event_key
import universal_mod_merge as texts

SOURCE = 'scripts/vscripts/melee/sh_melee_synced_human.gnut'
MODELS = 'scripts/vscripts/sh_common_models.gnut'
HIGHLIGHTS = 'scripts/vscripts/sh_highlight.gnut'
INIT = 'ResourceTF2ExecutionEvents_Init'
CONSTANT = r'^[ \t]*(?:global[ \t]+)?const[ \t]+(?:[\w<>,]+[ \t]+)*?(\w+)[ \t]*='
STEP = re.compile(
    r'^[^/\n]*?\.(?:eventName[ \t]*=[ \t]*"(?P<event>\w+)"|callback[ \t]*=[ \t]*(?P<callback>\w+)'
    r'|(?:attacker|target)Animation3p[ \t]*=[ \t]*"(?P<animation>\w+)")', re.M)


def bindings(source_text):
    """{event: {function: [animations that call it]}}, in the order of the source."""
    found, events, animations, event = {}, [], [], None

    def close():
        for name, function in events:
            found.setdefault(name, {}).setdefault(function, []).extend(animations)

    for step in STEP.finditer(source_text):
        if step['event']:
            if animations:  # the first event after the animations begins the next execution
                close()
                events, animations = [], []
            event = step['event']
        elif step['callback'] and event:
            events.append((event, step['callback']))
            event = None
        elif step['animation']:
            animations.append(step['animation'])
    close()
    return found


def answered(scripts):
    """The events that the scripts of a game answer for every entity."""
    return {name for text in scripts for name in re.findall(r'^\s*AddGlobalAnimEvent\(\s*"(\w+)"', text, re.M)}


def used_functions(source_text, names):
    """These functions and all that they call in the same script."""
    there = re.findall(r'^\w[\w<>, ]* function (\w+)\s*\(', source_text, re.M)
    wanted, bodies = [], {}
    queue = list(dict.fromkeys(names))
    while queue:
        name = queue.pop(0)
        if name in bodies or name not in there:
            continue
        bodies[name] = function_text(source_text, name)
        wanted.append(name)
        queue += [other for other in there if other not in bodies and re.search(rf'\b{other}\b', bodies[name])]
    return {name: bodies[name] for name in there if name in bodies}


def game_scripts(game_folder):
    return [texts.decode(path.read_bytes())[0] for path in (Path(game_folder) / 'platform' / VSCRIPTS).rglob('*.*nut')]


def global_constants(scripts):
    return '\n'.join(line for text in scripts for line in text.splitlines() if re.match(r'\s*global[ \t]+const\b', line))


def shared_models(source_text, models_text, game_folder):
    """The models that the execution script names by a constant of another script, where the game does not have that constant."""
    constants, _ = needed(global_constants(game_scripts(game_folder)), models_text, source_text)
    return re.findall(r'\$"(models/[^"\n]+)"', ''.join(constants))


def script(source_text, models_text, scripts, routes, sounds):
    """The script that answers the missing events. routes: {source model: route}. sounds: {source event: its new name}."""
    known = answered(scripts) | set(EVENTS)  # the script of the menu brings the ones of EVENTS
    bound = {event: calls for event, calls in bindings(source_text).items() if event not in known}
    bodies = used_functions(source_text, [name for calls in bound.values() for name in calls])
    code = '\n'.join(bodies.values())
    constants, _ = needed(global_constants(scripts), models_text + '\n' + source_text, code)
    constants = [line.replace('global ', '', 1) if line.startswith('global ') else line for line in constants]
    named = [*re.findall(CONSTANT, ''.join(constants), re.M), *re.findall(r'\b[A-Z][A-Z0-9_]{3,}\b', code)]
    setup = [f'PrecacheModel( $"{model}" )' for model in dict.fromkeys(re.findall(r'CreatePropDynamic\( ?\$"([^"\n]+)"', code))]
    setup += [m[1] for m in re.finditer(r'^[ \t]*(Precache\w+\([ \t]*(\w+)[ \t]*\))', source_text, re.M) if m[2] in named]
    setup += [f'PrecacheModel( {name} )' for name in re.findall(CONSTANT + r'[ \t]*\$"models/', ''.join(constants), re.M)]
    registered = {name for text in scripts for name in re.findall(r'\bRegisterSignal\(\s*"(\w+)"', text)}
    setup += [f'RegisterSignal( "{name}" )' for name in dict.fromkeys(re.findall(r'\bRegisterSignal\(\s*"(\w+)"', source_text))
              if name not in registered and f'"{name}"' in code]
    chosen = []
    for event, calls in bound.items():
        first, *others = calls
        function = first
        if others:
            function = f'ResourceTF2ExecutionEvent_{event}'
            rows = []
            for other in others:
                test = ' || '.join(f'move.find( "{name}" ) != -1' for name in dict.fromkeys(calls[other]))
                rows.append(f'\tif ( {test} )\n\t{{\n\t\t{other}( ent )\n\t\treturn\n\t}}\n')
            chosen.append(f'void function {function}( entity ent )\n{{\n\tstring move = ent.GetCurrentSequenceName()\n{"".join(rows)}\t{first}( ent )\n}}\n')
        setup.append(f'AddGlobalAnimEvent( "{event}", {function} )')
    sounds = {event_key(old): new for old, new in sounds.items()}
    # A script of untyped values says so in its first line; its functions are refused in a script that does not.
    untyped = ['untyped'] if re.search(r'^\s*untyped\b', source_text, re.M) else []
    text = '\n'.join([
        *untyped, '// Made by RUT from your Titanfall 2: the events of its execution animations that the scripts of this game do not answer.',
        f'global function {INIT}\n', ''.join(constants), f'void function {INIT}()\n{{',
        *(f'\t{call}' for call in dict.fromkeys(setup)), f'\tprintt( "[execution events] {len(bound)} added" )\n}}\n', *chosen,
        *(body + '\n' for body in bodies.values())])
    text = re.sub(r'\$"(models/[^"\n]+)"', lambda m: f'$"{routes[m[1].casefold()]}"', text)
    return QUOTED.sub(lambda m: f'"{sounds[event_key(m[1])]}"' if event_key(m[1]) in sounds else m[0], text)


def highlights(edit, source_highlights, code):
    """Register the highlights that the copied functions show and the game does not know, as Titanfall 2 does."""
    place = r'^\thighlight = RegisterHighlight\( "(\w+)" \)\n'
    known = set(re.findall(place, edit.text, re.M))
    blocks = {m[1]: m[0] for m in re.finditer(place + r'(?:\t[^\n]+\n)+', source_highlights, re.M)}
    missing = {name: block for name, block in blocks.items() if name not in known and f'"{name}"' in code}
    if not missing:
        return False
    constants, _ = needed(edit.text, source_highlights, '\n'.join(missing.values()))
    last = list(re.finditer(place + r'(?:\t[^\n]+\n)+', edit.text, re.M))
    if not last:
        raise ValueError(f'{edit.route} of this game registers no highlight')
    at = last[-1].end()
    edit.text = f'{edit.text[:at]}\n{chr(10).join(missing.values())}{edit.text[at:]}'
    if constants:
        first = re.search(CONSTANT, edit.text, re.M)
        edit.text = edit.text[:first.start()] + ''.join(constants) + edit.text[first.start():]
    return True


def write(game_folder, source_script, routes, sounds, folder, name):
    """Write the script `name` into the mod folder and, if it shows a highlight that the game lacks, the changed script of the highlights."""
    text = script(source_script(SOURCE).replace('\r\n', '\n'), source_script(MODELS).replace('\r\n', '\n'), game_scripts(game_folder), routes, sounds)
    target = Path(folder) / VSCRIPTS / name
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(text, encoding='utf-8', newline='\n')
    shown = source_script(HIGHLIGHTS).replace('\r\n', '\n')
    route = HIGHLIGHTS.removeprefix(VSCRIPTS)
    if highlights(Edit(HIGHLIGHTS, texts.decode((Path(game_folder) / 'platform' / HIGHLIGHTS).read_bytes())[0].replace('\r\n', '\n')), shown, text):
        write_override(game_folder, route, lambda edit: highlights(edit, shown, text), folder)
