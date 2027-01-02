"""Puts the menu scripts of an older Source game into a mod for Season 3: the translated scripts (vgui_scripts.py), the functions that they need
(source_ui.nut), the switch to Season 3's menus (source_ui_switch.nut), and the data: layouts, pictures, weapon texts, stored lists.

Everything is read from the source game. What its files do not say (values of its online services) comes from the "values" in the data of the mod."""

import json
import posixpath
import re
from pathlib import Path

import rut_job_log
import vgui_scripts
from vgui_scripts import ScriptError, Translator, units_of

HERE = Path(__file__).resolve().parent
MENUS = json.loads((HERE / 'menus.json').read_text(encoding='utf-8'))
RULES = json.loads((HERE / 'source_menus.json').read_text(encoding='utf-8'))
ENGINE = json.loads((HERE / 'engine_functions.json').read_text(encoding='utf-8'))
MADE = re.compile(r'^(?:[\w<> ]+ )?function SourceUI_(\w+)\(', re.M)
ROWS = 200  # rows of a list in 1 function; only so that no function gets too long to read
CONVERT = {'string': 'String', 'int': 'Int', 'float': 'Float', 'bool': 'Bool', 'asset': 'Picture'}


def literal(value):
    """A value of a JSON file in the script language."""
    if isinstance(value, dict):
        return '{ ' + ', '.join(f'[ {literal(k)} ] = {literal(v)}' for k, v in value.items()) + ' }' if value else '{}'
    if isinstance(value, list):
        return '[ ' + ', '.join(map(literal, value)) + ' ]' if value else '[]'
    return json.dumps(value, ensure_ascii=False)


def head(counts):
    """Parameters for every number of values that the scripts give: the ones that are not always there can be left out."""
    least, most = min(counts, default=0), max(counts, default=0)
    names = [f'p{i + 1}' + (' = null' if i >= least else '') for i in range(most)]
    return f'( {", ".join(names)} )' if names else '()'


def wrapper(name, returns, types, counts):
    """A function without types that calls the one of Season 3 with its types."""
    if name.startswith('Hud_') and types and types[0] not in ('var', 'index'):
        types = ['var', *types]  # the table of the engine leaves the element out of these
    given = {max(c, len(types)) for c in counts} or {len(types)}
    values = []
    for i, kind in enumerate(types):
        value = f'p{i + 1}'
        if kind.startswith('['):
            value = f'( {value} == null ? 0 : {value} )'
        elif kind in CONVERT:
            value = f'SourceUI_{"Text" if kind == "string" and name.startswith("Hud_Set") else CONVERT[kind]}( {value} )'
        elif kind in ('entity', 'vector'):
            value = f'expect {kind}( {value} )'
        values.append(value)
    call = f'{name}( {", ".join(values)} )' if values else f'{name}()'
    return f'function SourceUI_{name}{head({min(counts, default=len(types)), *given})}\n{{\n\t{"" if returns == "void" else "return "}{call}\n}}'


def constant(name, value, counts):
    return f'function SourceUI_{name}{head(counts)}\n{{\n\treturn {literal(value)}\n}}'


def missing(name, counts):
    return f'function SourceUI_{name}{head(counts)}\n{{\n\tSourceUI_Missing( "{name}" )\n\treturn null\n}}'


def engine_part(translator, used, made, values):
    """The functions of the engine that the used scripts call, and {kind: names} for the report."""
    out, kinds = [], {'own': [], 'value': [], 'season 3': [], 'missing': []}
    for name in used:
        counts = translator.counts.get(name, set())
        if name in made:
            kinds['own'].append(name)
        elif name in values:
            kinds['value'].append(name)
            out.append(constant(name, values[name], counts))
        elif name in translator.natives:
            kinds['season 3'].append(name)
            out.append(wrapper(name, *translator.natives[name], counts))
        else:
            kinds['missing'].append(name)
            out.append(missing(name, counts))
    return out, kinds


def include_part(units, used, prefix, table):
    """What IncludeScript() and IncludeFile() did: run a file once, then its main(). A file that fails is named, and the others go on."""
    rows = [f'function {prefix}_Include( name, again = null )', '{', '\tSourceUI_Prepare()', '\tname = name.tolower()', '\tif ( name in level.sourceUI.loaded )', '\t\treturn',
            '\tlevel.sourceUI.loaded[ name ] <- true', '\tswitch ( name )', '\t{']
    for unit in units:
        if (unit, '') not in used:
            continue
        rows += [f'\t\tcase "{unit.include}":', f'\t\t\tSourceUI_Try( "{unit.include}", {prefix}_File_{unit.key}, [] )']
        if (unit, 'main') in used:
            rows.append(f'\t\t\tSourceUI_Try( "{unit.include}: main", {function_of(unit, "main", prefix)}, [] )')
        rows.append('\t\t\tbreak')
    return '\n'.join([*rows, '\t}', '}'])


def function_of(unit, name, prefix):
    return f'{prefix}_{unit.key}_{name}' if name == 'main' or not (unit.root or name in unit.shared) else f'{prefix}_{name}'


def load_part(units, first, data, table):
    """SourceUI_Load(): the tables that the source's engine made before the first script, then the files."""
    rows = [f'{table} <- {{}}', f'{table}.level <- {{}}', *(f'{table}.{unit.key}_file <- {{}}' for unit in units)]
    rows += [f'{table}.{name} <- {value if isinstance(value, str) and value.startswith("SourceUI_") else literal(value)}' for name, value in data.get('constants', {}).items()]
    rows += [f'{first[0].prefix}_Include( "{unit.include}" )' for unit in first]
    return 'function SourceUI_Load()\n{\n\t' + '\n\t'.join(rows) + '\n\treturn level.sourceUI.failed.len() == 0 || "uiGlobal" in ' + table + '\n}'


def chunks(name, rows):
    """A function that runs the rows, split into several when there are many."""
    parts = [rows[i : i + ROWS] for i in range(0, len(rows), ROWS)] or [[]]
    out = [f'function {name}{i}()\n{{\n\tlocal own = level.sourceUI\n\t' + '\n\t'.join(part) + '\n}' for i, part in enumerate(parts)]
    return [*out, f'function {name}()\n{{\n' + ''.join(f'\t{name}{i}()\n' for i in range(len(parts))) + '}']


def pictures_of(code, names):
    """{text in the scripts: material below materials/vgui}: each text that names a material, and for a text that is only
    the start of a name ("map_button_" + map) every material that starts so."""
    found = {}
    materials = sorted(n[len('materials/') : -4] for n in names if n.startswith('materials/') and n.endswith('.vmt'))
    have = set(materials)
    for text in sorted(set(re.findall(r'"([^"\\\n]+)"', code))):
        name = posixpath.normpath('vgui/' + text.replace('\\', '/')).casefold()
        if name in have:
            found[text.casefold()] = text
        elif '/' in text and not text.endswith('/..'):
            start = name + '/' if text.endswith('/') else name
            ends = tuple(re.findall(re.escape(f'"{text}"') + r' \+ [\w.\[\] ]+ \+ "([^"\n]+)"(?! \+)', code))  # "../loadscreens/" + map + "_widescreen"
            for material in materials:
                if material.startswith(start) and (material.endswith(ends) if ends else start.count('/') > 1):
                    found[text.casefold() + material[len(start) :]] = text + material[len(start) :]
    return found


def weapon_rows(read, names, code):
    """The values of the weapon files that the scripts ask for, as {weapon: {key: value}}."""
    asked, out = set(re.findall(r'"([a-z_]+)"', code)), {}
    for route in sorted(n for n in names if n.startswith('scripts/weapons/') and n.endswith('.txt')):
        text = re.split(r'^\s*"?Mods"?\s*$', re.sub(r'//[^\n]*', '', read(route)), maxsplit=1, flags=re.M | re.I)[0]
        rows = {}
        for key, value in re.findall(r'"([^"\n]+)"\s+"([^"\n]*)"', text):
            if key in asked:
                rows.setdefault(key, float(value) if re.fullmatch(r'-?\d*\.\d+', value) else int(value) if re.fullmatch(r'-?\d+', value) else value)
        if rows:
            out[posixpath.basename(route)[:-4]] = rows
    return out


def translated(units, rules, known, natives, prefix, converter):
    """Every script, translated. A function that the source makes only for its server or its client is none for the menus: the scripts that name it are read again without it."""
    while True:
        translator, good, problems = Translator(units, rules, known, natives, prefix), [], []
        for unit in units:
            unit.code.clear()
            unit.uses.clear()
            try:
                translator.read(unit)
                good.append(unit)
            except (ScriptError, IndexError) as error:  # IndexError: the script ends in the middle of something
                unit.code.clear()
                problems.append((f'A script could not be translated: {error}', unit.route))
        elsewhere = {unit: unit.functions - set(unit.code) for unit in good}
        if not any(elsewhere.values()):
            for problem in problems:
                converter.result.problem(*problem)
            return translator, good
        for unit, names in elsewhere.items():
            unit.functions -= names


def add_ways_out(units, name):
    """The function of the source that shows the buttons at the bottom of a menu also gets those that lead back to Season 3. Gives if it is there."""
    for unit in units:
        if name in unit.code:
            unit.code[name], done = re.subn(r'^(function \w+\( *(\w+)[^\n]*\n\{\n)', r'\1\tSourceUI_AddWaysOut( \2 )\n', unit.code[name], count=1)
            if done:
                return True
    return False


def engine_of(game):
    """ENGINE without the values and functions that no program and no script of this game names: games of 1 engine differ in them."""
    if not game:
        return ENGINE
    game, words = Path(game), set()
    for path in [*game.glob('*.exe'), *game.glob('*.dll'), *(game / 'bin').rglob('*.dll')]:
        words.update(name.decode() for name in re.findall(rb'(?<!\w)([A-Za-z_]\w+)\0', path.read_bytes()))
    for path in (game / 'platform/scripts/vscripts').rglob('*.*nut'):
        words.update(re.findall(r'\w+', path.read_text(encoding='utf-8', errors='replace')))
    gone = {*ENGINE['values'], *ENGINE['functions']} - words
    if gone:
        rut_job_log.step(f'{len(gone)} names of the engine are not in this game: {", ".join(sorted(gone))}')
    return {**ENGINE, 'values': [v for v in ENGINE['values'] if v not in gone], 'functions': {n: row for n, row in ENGINE['functions'].items() if n not in gone}}


def port_scripts(files, data, converter, menus, mod, report=print, game=None):
    """Write the scripts of the menus into a mod. Gives what was found, for the report.

    data: what the "menus.json" of the mod says: scripts_first, also_scripts, code {prefix, runtime}, setting, title, entries, ways_out {function, buttons}, on_level, values,
    constants, settings, stored, lists, counts."""
    code_prefix, runtime = data['code']['prefix'], data['code']['runtime']
    table = f'level.{code_prefix.lower()}'
    engine = engine_of(game)
    natives = {name: (row[0], row[1:]) for name, row in engine['functions'].items()}
    rules = {**RULES, 'also_called': [*RULES['also_called'], *data['on_level'], *data.get('test_first', []), *re.findall(r'@(\w+)', json.dumps(data.get('test_state', {}))), *(e['call'] for e in data['entries'] if e['call']), data['show'], data['close_all']]}
    ways = data.get('ways_out', {})
    units, absent = units_of(files.text, data['scripts_first'], rules)
    try:
        rules |= vgui_scripts.element_additions(units, files.text, rules['element_class'], {*ENGINE['element_members'], *rules['methods']})
    except (ScriptError, ValueError, OSError, KeyError) as error:
        converter.result.problem(f'What the source adds to the elements of its menus could not be read: {error}', rules['element_class']['file'])
    translator, good = translated(units, rules, set(engine['values']), natives, code_prefix, converter)
    for route in absent:
        converter.result.problem('The source game has no such script. The ones that ask for it go on without it', route)
    first = [u for u in good if u.route in rules['before'] or u.route == data['scripts_first'] or u.route in rules['also_files']]
    first.sort(key=lambda u: (u.route not in rules['before'], u.route != data['scripts_first']))
    for unit in units:
        unit.prefix, unit.include = code_prefix, posixpath.splitext(posixpath.relpath(unit.route, posixpath.dirname(data['scripts_first'])))[0]
    main = next(u for u in first if u.route == data['scripts_first'])
    used = translator.reached([*first])
    if 'main' in main.code:
        main.uses[''] = main.uses[''] | {(main, 'main')}
        used = translator.reached([*first])
    if ways and not add_ways_out(good, ways['function']):
        converter.result.problem('The source has no such function for the buttons at the bottom of a menu: the way back to Season 3 is only in the Dev Menu and the console', ways['function'])
    bodies = {unit: '\n\n'.join(unit.code[name] for name in unit.code if (unit, name) in used) for unit in good}
    code = '\n'.join(bodies.values())

    template, switch = ((HERE / name).read_text(encoding='utf-8') for name in ('source_ui.nut', 'source_ui_switch.nut'))
    made = set(MADE.findall(template))
    called = sorted(set(re.findall(r'\bSourceUI_(\w+)', code + template)) - {'Data', 'Load', 'Call', 'AddWaysOut'})
    values = {**rules.get('values', {}), **data['values']}
    engine, kinds = engine_part(translator, called, made, values)

    layouts = {menu.route.casefold(): converter.made[name] for name, menu in menus.items() if name in converter.made}
    pictures = {key: converter.image(text) for key, text in pictures_of(code, files.names).items()}
    weapons = weapon_rows(files.text, files.names, code)
    host = converter.route('host.menu')
    page = converter.route('host_page.res')
    whole = '\n'.join(f'{key} {value}' for key, value in (('xpos', 0), ('ypos', 0), ('wide', 'f0'), ('tall', 'f0')))
    # Season 3 makes the panel for key bindings and the one for video settings only inside a panel of a menu.
    inside = f'Page\n{{\nControlName CNestedPanel\n{whole}\nvisible 1\ncontrolSettingsFile "{page}"\n}}'
    converter.result.layouts[host] = f'"{host}"\n{{\nmenu\n{{\nControlName Frame\n{whole}\nvisible 0\nPaintBackgroundType 0\n{inside}\n}}\n}}\n'
    converter.result.layouts[page] = f'"{page}"\n{{\nPaintBackgroundType 0\n}}\n'
    rows = [f'own.emptyLayout = $"{host}"']
    rows += [f'own.layouts[ {literal(k)} ] <- $"{v}"' for k, v in sorted(layouts.items())]
    rows += [f'own.pictures[ {literal(k)} ] <- $"{v}"' for k, v in sorted(pictures.items())]
    rows += [f'own.weapons[ {literal(k)} ] <- {literal(v)}' for k, v in weapons.items()]
    rows += [f'own.settings[ {literal(k)} ] <- {literal(v)}' for k, v in data['settings'].items()]
    rows += [f'own.counts[ {literal(k)} ] <- {v if isinstance(v, int) else f"function() {{ return {table}.{v} }}"}' for k, v in data['counts'].items()]
    for name, kind in data['lists'].items():
        taken = f'function() {{ return {table}.{kind["from"]} }}' if 'from' in kind else 'null'
        rows.append(f'own.lists[ {literal(name)} ] <- {{ names = {literal(kind.get("names", []))}, grows = {literal(kind.get("grows", False))}, numbered = {literal(kind.get("numbered", False))}, read = -1, [ "from" ] = {taken} }}')
    rows += [f'own.player.s[ {literal(k)} ] <- {literal(v)}' for k, v in data.get('player', {}).items()]
    rows.append(f'own.testFirst = {literal(data.get("test_first", []))}')
    rows.append(f'own.storedRules = {literal(data["stored"])}')
    callable_ = sorted((name, function_of(unit, name, code_prefix)) for unit, name in used
                       if name and (re.match(rules['called_by_engine'], name) or name in rules['also_called']))
    calls = ['function SourceUI_Call( name, values )', '{', '\tswitch ( name )', '\t{']
    for name, function in callable_:
        calls += [f'\t\tcase "{name}":', f'\t\t\treturn SourceUI_Try( name, {function}, values )']
    calls += ['\t}', '\tSourceUI_Failed( name, "the source has no such function" )', '\treturn false', '}']
    names = dict(callable_)
    test = ['function SourceUI_TestState( name )', '{', '\tswitch ( name )', '\t{']
    for menu, state in data.get('test_state', {}).items():
        test.append(f'\t\tcase "{menu}":')
        if 'if' in state:
            asked = re.sub(r'@(\w+)(?!\w|\()', r'@\1()', state['if'])  # a name alone is a question without values
            test += [f'\t\t\tif ( !( {re.sub(r"@(\w+)", lambda m: names[m[1]], asked)} ) )', '\t\t\t\treturn false']
        for place, value in state.get('set', {}).items():
            text = literal(value) if not isinstance(value, str) else value if value.startswith('"') else re.sub(r'@(\w+)', lambda m: names[m[1]], value) if '@' in value else f'{table}.{value}'
            test.append(f'\t\t\t{table}.{place} = {text}')
        test.append('\t\t\tbreak')
    test += ['\t}', '\treturn true', '}']
    entries = literal([{k: e[k] for k in ('stock', 'menu', 'call', 'close', 'fresh')} for e in data['entries']])
    ours = [
        *chunks('SourceUI_Data', rows), load_part(good, first, data, table), include_part(good, used, code_prefix, table), '\n'.join(calls), '\n'.join(test),
        f'function SourceUI_Entries()\n{{\n\treturn {entries}\n}}',
        f'function SourceUI_WaysOut()\n{{\n\treturn {literal(ways.get("buttons", []))}\n}}',
        f'function SourceUI_MenuNames()\n{{\n\treturn {literal(sorted(n for n in converter.made if re.search(chr(34) + re.escape(n) + chr(34), code)))}\n}}',
        f'function SourceUI_HasMenu( name )\n{{\n\treturn name in {table}.uiGlobal.menus\n}}',
        'function SourceUI_Show( name )\n{\n\t' + f'if ( !( name in {table}.uiGlobal.menus ) )\n\t{{\n\t\tprintt( "[Menus] There is no menu " + name )\n\t\treturn\n\t}}\n'
        + f'\tSourceUI_Call( "{data["show"]}", [ {table}.uiGlobal.menus[ name ] ] )\n}}',
        f'function SourceUI_Forget()\n{{\n\tif ( level.sourceUI.working )\n\t\tSourceUI_Call( "{data["close_all"]}", [] )\n}}',
        'function SourceUI_OnLevel( name )\n{\n' + ''.join(
            f'\tSourceUI_Call( "{name}", [ {", ".join({"level": "name", "player": "level.sourceUI.player"}.get(v, literal(v)) for v in given)} ] )\n'
            for name, given in data['on_level'].items()) + '}',
    ]  # fmt: skip

    marks = {'~KEYS': data['prefix'].upper(), '~SETTING': data['setting'], '~MOD': mod.name, '~TITLE': data['title'], '~HOST': host,
             '~BUTTON_TEXTS': ', '.join(literal(state['name']) for state in MENUS['button_texts'].values())}
    name = mod.name.casefold()
    texts = {f'{name}_runtime': template, f'{name}_engine': 'untyped\n\n' + '\n\n'.join(engine), f'{name}_data': 'untyped\n\n' + '\n\n'.join(ours)}
    texts |= {f'{name}_{unit.key}': f'untyped\n\n// Translated from {unit.route}\n\n{body}' for unit, body in bodies.items() if body}
    texts[f'{name}_switch'] = switch
    folder = mod / 'scripts/vscripts/ui'
    folder.mkdir(parents=True, exist_ok=True)
    for file, text in texts.items():
        for mark, value in marks.items():
            text = text.replace(mark, value)
        functions = re.findall(r'^(?:[\w<> ]+ )?function (\w+)\(', text, re.M)
        text = text.replace('untyped\n', 'untyped\n\n' + ''.join(f'global function {f}\n' for f in functions), 1)
        text = text.replace('SourceUI', runtime).replace('sourceUI', runtime.lower())
        (folder / f'{file}.nut').write_text(text.rstrip() + '\n', encoding='utf-8', newline='\n')
    listed = ''.join(f'\tui/{file}.nut\n' for file in texts)
    (folder.parent / 'scripts.rson').write_text(f'When: "UI"\nScripts:\n[\n{listed}]\n', encoding='utf-8', newline='\n')
    unknown = sorted({n for n in re.findall(rf'{re.escape(table)}\.(\w+)', code)} - set(data['constants']) - {'level'} - {f'{u.key}_file' for u in units}
                     - set(re.findall(rf'{re.escape(table)}\.(\w+) <-', code)))
    for name in unknown:
        converter.result.problem('The scripts use a value that nothing makes', name)
    for name in kinds['missing']:
        converter.result.problem('Season 3 has no such function: the menus go on with an empty value and say so in the console', name)
    commands = sorted(set(re.findall(r'SourceUI_ClientCommand\( "(\w+)', code)))
    handled = set(re.findall(r'SourceUI_AddClientCommandCallback\( "(\w+)"', code))
    leaves = {'commands': [c for c in commands if c not in handled], 'handled': sorted(handled), 'functions': sorted(
        n for n in kinds['season 3'] if re.search('Matchmaking|RunClient|Exec|Invite|Party|Video_|SavePlayer', n))}
    counted = {'scripts': len([b for b in bodies.values() if b]), 'functions': len(used), 'functions read': sum(len(u.code) for u in good),
               'pictures of the scripts': len(pictures), 'weapons': len(weapons), 'engine': kinds, 'leaves': leaves, 'unknown': unknown}
    rut_job_log.step(f'{counted["scripts"]} scripts with {len(used)} of {counted["functions read"]} functions, {len(pictures)} pictures, {len(weapons)} weapons, '
                     f'{len(kinds["missing"])} functions that Season 3 lacks')
    return counted


def write_engine_functions(table, bindings, scripts, there):
    """Make engine_functions.json new: from the tables of engine functions in The Book and the scripts of Season 3.

    there: the names that the menus can use. Ask the running game on its menu side with compilestring( "return " + name ): a name that
    only the server or the players' side has does not compile there."""
    element = RULES['element_class']
    members = vgui_scripts.class_members((Path(scripts) / posixpath.relpath(element['file'], 'scripts/vscripts')).read_text(encoding='utf-8', errors='replace'), element['name'])
    functions = {name: [returns, *types] for name, (returns, types) in sorted(vgui_scripts.natives_of(table, bindings, there).items())}
    rows = {'about': 'Functions of the engine of Season 3 with the type of the result and of each value, and the names of its values. Made by vgui_script_port.py.'}
    text = json.dumps({**rows, 'values': sorted(vgui_scripts.engine_values(scripts) & set(there)), 'element_members': sorted({*members[0], *members[1]})}, indent=1)[:-2] + ',\n "functions": {\n'
    text += ',\n'.join(f'  {json.dumps(k)}: {json.dumps(v)}' for k, v in functions.items()) + '\n }\n}\n'
    (HERE / 'engine_functions.json').write_text(text, encoding='utf-8', newline='\n')
