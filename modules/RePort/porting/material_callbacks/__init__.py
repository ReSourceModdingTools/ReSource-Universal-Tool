"""The script functions that live materials name in their ScriptModify and EntityScript proxies.

Every .gnut file beside this one is a source of such functions; a new function or file needs no change here. A mod gets each file
that has a function its materials name, under names of its own: the game stops when 2 mods list the same script or define the same
global. The functions go into the root table, where the proxies find them, and the first mod that brings a file fills it for all.
"""

import json
import re
from pathlib import Path

import universal_mod_files as mod_files
from script_text import active_text

KEY = 'material_callbacks'  # of resource_requirements.json: what the materials of the mod name
FOLDER = Path(__file__).parent
NAMED = re.compile(r'"scriptfuncname"\s+"(\w+)"', re.I)
DEFINED = re.compile(r'^function (VMTCallback_\w+)\( \w+ \)', re.M)
SIDE = 'CLIENT'


def named(text):
    """The functions that a material text names."""
    return set(NAMED.findall(text))


def sources():
    """{file: (its text, the functions in it)}"""
    return {path: (text := path.read_text(encoding='utf-8'), DEFINED.findall(text)) for path in sorted(FOLDER.glob('*.gnut'))}


def note(folder, names):
    """Write into the requirements of a mod which functions its materials name. Names of an earlier package stay."""
    if not names:
        return
    path = Path(folder) / 'resource_requirements.json'
    data = json.loads(path.read_text(encoding='utf-8')) if path.is_file() else {'format': 'resource-mod-requirements-v1'}
    data[KEY] = sorted({*data.get(KEY, ()), *names})
    path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8', newline='\n')


def script(path, text, names, mod):
    """(file name, function that starts it, text) of a source for 1 mod."""
    start = f'ResourceMaterialCallbacks_{path.stem}_{mod}'
    rows = '\n'.join(f'\tgetroottable().{name} <- {name}' for name in names)
    for key, value in {'INIT': start, 'MOD': mod, 'COUNT': str(len(names)), 'REGISTER': rows}.items():
        text = text.replace(f'@{key}@', value)
    return f'client/cl_resource_material_callbacks_{path.stem}_{mod}.gnut'.casefold(), start, text


def _start(root, listing, mod_id, call):
    """Let the client start function of a mod make this call. Returns the script that has the function, or None without one."""
    begin = re.compile(r'\bfunction\s+' + mod_files.mod_init_callback(mod_id, SIDE) + r'\s*\(\s*\)')
    for name in mod_files.listed_scripts(listing, SIDE):
        path = root / name
        if not path.is_file():
            continue
        old = path.read_bytes().decode('latin-1')  # every other byte stays
        if not begin.search(active_text(old, {SIDE: True})):
            continue
        if call in old:
            return name
        newline = '\r\n' if '\r\n' in old else '\n'
        place = old.index('{', list(begin.finditer(old))[-1].end()) + 1
        path.write_bytes((old[:place] + f'{newline}\t#if {SIDE}{newline}\t\t{call}{newline}\t#endif' + old[place:]).encode('latin-1'))
        return name
    return None


def add(folder, report=lambda text: None):
    """Give a finished mod the functions that its materials name. Returns the scripts added."""
    folder = Path(folder)
    path = folder / 'resource_requirements.json'
    wanted = set(json.loads(path.read_text(encoding='utf-8')).get(KEY, ())) if path.is_file() else set()
    if not wanted:
        return []
    found = {path: row for path, row in sources().items() if wanted & set(row[1])}
    if lacking := sorted(wanted - {name for _, names in found.values() for name in names}):
        report(f'{folder.name}: materials name {len(lacking)} functions that no script has, so those values stay at rest: {", ".join(lacking)}')
    mod_id = mod_files.read_mod_id(folder / 'mod.vdf')
    if not found or not mod_id:
        if found:
            report(f'{folder.name} has no mod.vdf with an id, so its materials get no script functions')
        return []
    root, mod = folder / mod_files.SCRIPT_ROOT, mod_files.normalized_mod_id(mod_id)
    listing = root / 'scripts.rson'
    made = []
    for source, (text, names) in found.items():
        name, start, text = script(source, text, names, mod)
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text(text, encoding='utf-8', newline='\n')
        rson = listing.read_text(encoding='utf-8-sig') if listing.is_file() else ''
        if name not in mod_files.listed_scripts(rson, SIDE):
            rson = '\n'.join(filter(None, (rson.rstrip('\n'), mod_files.scripts_rson([(SIDE, [name])]))))
            listing.write_text(rson, encoding='utf-8', newline='\n')
        if not _start(root, rson, mod_id, start + '()'):
            callback = mod_files.mod_init_callback(mod_id, SIDE)
            declared = f'global function {start}\n'  # the compiler wants every global declaration above the first function
            text = text.replace(declared, declared + f'global function {callback}\n') + f'\nvoid function {callback}()\n{{\n\t{start}()\n}}\n'
            (root / name).write_text(text, encoding='utf-8', newline='\n')
        made.append(name)
    report(f'{folder.name}: {len(wanted) - len(lacking)} of {len(wanted)} script functions that its materials name are in {", ".join(made)}')
    return made
