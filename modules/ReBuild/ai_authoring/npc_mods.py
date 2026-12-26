"""Steps the bundled NPC mods share: models from the user's own game, NPC types, and our changes to the game's scripts.

A text of the mod names a ported model as @models/...mdl@. Its place in Season 3 is known only after the port, so
fill_routes writes it then. Changes to the game's own scripts are kept as operations (script edits below), so no game
text is stored in RUT and they apply to the scripts the user has.
"""

import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[3]
for _entry in (str(ROOT / 'foundation/scripts'), str(Path(__file__).resolve().parent)):
    if _entry not in sys.path:
        sys.path.insert(0, _entry)

import ai_data  # noqa: E402
from ai_data import kv  # noqa: E402

MARK = re.compile(r'@(models/[^@\s"]+\.mdl)@')
TEXTS = {'.txt', '.nut', '.gnut', '.rson', '.res', '.vdf', '.json'}
SCRIPTS = 'scripts/vscripts'
SETTINGS = ai_data.SETTINGS


# ---------------------------------------------------------------- models
def texts(folder):
    return [p for p in sorted(Path(folder).rglob('*')) if p.is_file() and p.suffix in TEXTS]


def marked_models(folder):
    """Source models the texts of a mod name, each once."""
    return list(dict.fromkeys(name for p in texts(folder) for name in MARK.findall(p.read_bytes().decode('utf-8'))))


def fill_routes(folder, routes):
    for path in texts(folder):
        old = path.read_bytes().decode('utf-8')
        missing = {name for name in MARK.findall(old) if name not in routes}
        if missing:
            raise ValueError(f'{path.name} names models that were not ported: ' + ', '.join(sorted(missing)))
        new = MARK.sub(lambda m: routes[m[1]], old)
        if new != old:
            path.write_bytes(new.encode('utf-8'))


def port(job, folder, pack, models=(), change=None, looks=()):
    """Port the marked models of the mod folder and models into 1 pak, and write their places into the texts.

    looks: names of recolor rules. Their models are ported too, with each look as extra skins (model_looks).
    """
    import rut_paths

    rut_paths.bootstrap()
    import universal_tf2port as tf2port

    (source_id, root), = job.sources.items()
    rules = [json.loads((ROOT / f'modules/RePort/porting/recolor_rules/{name}.json').read_text(encoding='utf-8')) for name in looks]
    names = list(dict.fromkeys([*marked_models(folder), *models, *(m for r in rules for m in r['models'])]))
    if rules:
        sys.path.append(str(ROOT / 'modules/RePort/porting'))
        import model_looks

        first = change or (lambda manifests: manifests)
        change = lambda manifests: model_looks.add_looks(first(manifests), rules, report=job.report)  # noqa: E731
    routes = tf2port.port_models(names, folder, pack, game=job.game, source_root=root, work=Path(job.work) / 'port', source_id=source_id, change=change, report=job.report)
    fill_routes(folder, routes)
    return routes


def sounds(job, folder, name, needs=(), stock=()):
    """Bring the sounds the ported animations and the scripts of the mod ask for.

    needs: banks of mods it needs. stock: scripts of the game that run its NPCs; some name sounds Season 3 has lost.
    """
    import rut_paths

    rut_paths.bootstrap()
    sys.path.append(str(ROOT / 'modules/ReAudition/audio_authoring'))
    import mod_banks
    import port_sounds

    (root,) = job.sources.values()
    folder = Path(folder)
    report = mod_banks.add_bank(job.game, folder, job.output, Path(job.work) / 'sounds', name, sources=[root], needs=needs,
                                packages=sorted((folder / 'paks/Win64').glob('*.rpak')),
                                scripts=[folder, *(ai_data.required([job.game], 'scripts/vscripts', s) for s in stock)])
    for _, text in port_sounds.messages(report):
        job.report(text)
    return report


# ---------------------------------------------------------------- NPC types
def _settings_file(out, name):
    """The place of a class file in the mod that is being made. ai_data.write_target refuses every folder with a mod.vdf."""
    path = ai_data.find_file([out], SETTINGS['folder'], name) or Path(out) / SETTINGS['folder'] / name
    path.parent.mkdir(parents=True, exist_ok=True)
    return path


def add_types(game, folder):
    """Import every NPC type the mod folder brings in its own copy of the user's class list, in name order.

    The list is read when a level starts, on the server and on the client, after the overrides are mounted. Types the
    user's list already has keep their place, so both sides get the same order. Call it before route_settings, which
    adds copies of the game's own types.
    """
    out = Path(folder) / 'overrides'
    own = ai_data.find_file([out], SETTINGS['folder'], SETTINGS['index'])
    text, bom = kv.read_config(own or ai_data.required([game], SETTINGS['folder'], SETTINGS['index']))
    have = {name.casefold() for name in ai_data.index_names([out if own else game])}
    for found in ai_data.data_folders(out, SETTINGS['folder']):
        for path in sorted(found.glob('*' + SETTINGS['suffix'])):
            if path.name != SETTINGS['index'] and path.name.casefold() not in have:
                text = ai_data.add_import(text, path.name)
    kv.write_config(_settings_file(out, SETTINGS['index']), text, bom)


def set_values(game, folder, name, edits):
    """Set values of 1 of the game's own NPC types: [{"key", "value", "when": "[$mp]" for that row only}]."""
    out = Path(folder) / 'overrides'
    text, bom = kv.read_config(ai_data.required([out, game], SETTINGS['folder'], name))
    for edit in edits:
        rows = [n for n in ai_data.settings_block(text).children if n.key.value.casefold() == edit['key'].casefold()
                and (kv._node_end(text, n)[0] or '').strip('[]') == edit.get('when', '').strip('[]')]
        if len(rows) != 1:
            raise ValueError(f'{name} of this Season 3 has {len(rows)} rows {edit["key"]} {edit.get("when", "")}')
        text = kv._replace_token(text, rows[0].value, edit['value'])
    kv.write_config(_settings_file(out, name), text, bom)


def edit_types(game, folder, edits_file):
    """Set values of the game's own NPC types: {"npc_x.txt": edits for set_values}."""
    for name, edits in json.loads(Path(edits_file).read_text(encoding='utf-8')).items():
        set_values(game, folder, name, edits)


def route_settings(game, folder, routes):
    """Point the user's NPC types at the ported models. Season 3 names source models it does not have."""
    rows = {re.sub(r'\.mdl$', '.rmdl', name): route for name, route in routes.items()}
    find = re.compile('(?<![^"\\s])(' + '|'.join(map(re.escape, sorted(rows))) + ')(?![^"\\s])', re.I)
    done = []
    for source in ai_data.data_folders(game, SETTINGS['folder']):
        for path in sorted(source.glob('*' + SETTINGS['suffix'])):
            text, bom = kv.read_config(ai_data.find_file([Path(folder) / 'overrides'], SETTINGS['folder'], path.name) or path)
            new = find.sub(lambda m: rows[m[0].casefold()], text)
            if new != text and path.name not in done:
                kv.write_config(_settings_file(Path(folder) / 'overrides', path.name), new, bom)
                done.append(path.name)
    return done


# ---------------------------------------------------------------- script edits
def _function(lines, name):
    """(first, last) line of the body of a script function; the whole file when name is empty."""
    if not name:
        return 0, len(lines) - 1
    head = re.compile(rf'^(?:\S[^=;]*\s)?function\s+{re.escape(name)}\s*\(')
    start = next((i for i, line in enumerate(lines) if head.match(line)), None)
    end = None if start is None else next((i for i in range(start + 1, len(lines)) if lines[i].startswith('}')), None)
    if end is None:
        raise ValueError(f'has no function {name}')
    return start, end


_COMMENTED = re.compile(r'^([ \t]*)//[ ]?(.*)$')


def _commented(lines, first, last):
    """{line number: the line without its comment mark} of the lines that are commented out. A comment inside a block comment stays."""
    out, block = {}, False
    for i in range(first, last + 1):
        line = lines[i]
        if not block and (m := _COMMENTED.match(line)):
            out[i] = m[1] + m[2]
            continue
        if not block and line.lstrip().startswith('/*'):
            line, block = line.replace('/*', '', 1), True
        if block:
            if '*/' in line:
                line, block = line.replace('*/', '', 1), False
            out[i] = line
    return out


def _cut_block(lines, plain, first, at, end):
    """Close and reopen a block comment that the lines from at to end are only a part of. What is left of it stays a comment."""
    start = None
    for i in range(first, len(lines)):
        if start is None and lines[i].lstrip().startswith('/*') and i in plain:
            start = i
        if start is None or '*/' not in lines[i]:
            if start is None and i > end:
                break
            continue
        if start <= end < i:
            if any(plain[k].strip() for k in range(end + 1, i + 1)):
                lines[end + 1] = '/*' + lines[end + 1]
            else:
                del lines[end + 1:i + 1]
        if start < at <= i:
            lines[at - 1] += ' */'
        start = None
        if i >= end:
            break


def _uncomment(lines, edit):
    first, last = _function(lines, edit.get('in'))
    place, plain = edit.get('in') or 'the file', _commented(lines, first, last)
    hits = [i for i, line in plain.items() if re.search(edit['at'], line.strip())]
    if not hits:
        def before(line):  # the line without our own names
            for old, new in edit.get('words', {}).items():
                line = line.replace(new, old) if new else line
            return line.strip()

        if any(re.search(edit['at'], text) for i in range(first, last + 1) for text in (lines[i].strip(), before(lines[i]))):
            return  # This Season 3 has the code already.
    if len(hits) != 1:
        raise ValueError(f'{"does not have" if not hits else "has more than 1"} commented line "{edit["at"]}" in {place}')
    at = end = hits[0]
    if edit.get('to'):
        end = next((i for i in range(at, last + 1) if i in plain and re.search(edit['to'], plain[i])), None)
        if end is None:
            raise ValueError(f'does not have commented line "{edit["to"]}" in {place}')
    text = '\n'.join(plain.get(i, lines[i]) for i in range(at, end + 1))
    for old, new in edit.get('words', {}).items():
        if old not in text:
            raise ValueError(f'does not have "{old}" in the commented part "{edit["at"]}" of {place}')
        text = text.replace(old, new)
    _cut_block(lines, plain, first, at, end)
    lines[at:end + 1] = text.split('\n')


def statements(text, call):
    """{first quoted name: lines} of the calls in a script to the functions that call, a regex, stands for."""
    found = {}
    for m in re.finditer(rf'(?m)^[ \t]*(?:{call})(\()\s*"(\w+)"', text):
        depth = 0
        for end in range(m.start(1), len(text)):
            depth += (text[end] == '(') - (text[end] == ')')
            if not depth:
                break
        found[m[2]] = [line.rstrip() for line in text[m.start() : end + 1].splitlines()]
    return found


def edit_script(text, edits, folder=None, source=None):
    """Apply edits to a script and keep everything else byte for byte.

    {"in": function or "" for the whole file, "at": regex of 1 line, "to": regex of the last line (replace only),
     "do": "before", "after" or "replace", "text": our lines, a file beside the edits or what to take from the source game, "done": regex of a line that
     shows the script already has the change (default: our first line)}
    "do": "uncomment" takes the comment marks off the lines from "at" to "to", which name the lines without their marks. Season 3 keeps
    much of the code of Titanfall 2 that way. "words" {old: new} replaces names in the restored lines.
    What to take is {"script": its path, "call": regex of functions, "names": the first text of each call}, and source(path)
    gives that script. So the text of the source game stays in the user's own copy.
    """
    newline = '\r\n' if '\r\n' in text else '\n'
    lines = text.split(newline)
    for edit in edits:
        if edit['do'] == 'uncomment':
            _uncomment(lines, edit)
            continue
        body = edit['text']
        if isinstance(body, dict):
            there = statements(source(body['script']), body['call'])
            if missing := [n for n in body['names'] if n not in there]:
                raise ValueError(f'needs {", ".join(missing)}, which {body["script"]} of the source game does not have')
            body = [line for n in body['names'] for line in there[n]]
        elif isinstance(body, str):
            body = (Path(folder) / body).read_text(encoding='utf-8').removesuffix('\n').split('\n')
        done = edit.get('done') or ('^' + re.escape(next(s for s in map(str.strip, body) if s)) + '$')
        first, last = _function(lines, edit.get('in'))
        span = range(first, last + 1)
        if any(re.search(done, lines[i].strip()) for i in span):
            continue
        hits = [i for i in span if re.search(edit['at'], lines[i].strip())]
        if len(hits) != 1:
            raise ValueError(f'{"does not have" if not hits else "has more than 1"} line "{edit["at"]}" in {edit.get("in") or "the file"}')
        at = end = hits[0]
        if edit.get('to'):
            end = next((i for i in range(at, last + 1) if re.search(edit['to'], lines[i].strip())), None)
            if end is None:
                raise ValueError(f'does not have line "{edit["to"]}" in {edit.get("in") or "the file"}')
        start, stop = {'before': (at, at), 'after': (at + 1, at + 1), 'replace': (at, end + 1)}[edit['do']]
        lines[start:stop] = body
    return newline.join(lines)


def edit_scripts(game, folder, edits_file, source=None):
    """Write the user's own scripts with our edits into the overrides of the mod."""
    edits_file = Path(edits_file)
    for name, edits in json.loads(edits_file.read_text(encoding='utf-8')).items():
        directory, _, file = f'{SCRIPTS}/{name}'.rpartition('/')
        script = ai_data.required([game], directory, file)
        try:
            new = edit_script(script.read_bytes().decode('utf-8', 'surrogateescape'), edits, edits_file.parent, source)
        except ValueError as error:
            raise ValueError(f'{name} of this Season 3 {error}. The script was changed; the mod cannot be made from it.') from None
        target = Path(folder) / 'overrides' / directory / file
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(new.encode('utf-8', 'surrogateescape'))
