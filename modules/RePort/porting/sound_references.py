"""The sounds a port plays through files that it does not ship.

A weapon names its impact table, the file it is based on, its functions and its models. When the port does not bring those,
the game reads its own, and they may say sounds that only the bank of the source game has.
"""

from pathlib import Path
import re
import rut_scratch

import sound_names

MODEL = re.compile(r'(?:mdl|models)[\\/].+\.r?mdl', re.I)
TABLES = 'impacts/'  # tables of this folder inherit the one with this name
INHERITED = 'default'


def _model(name):
    """1 spelling for the name of a model in both games."""
    name = name.replace('\\', '/').casefold()
    return re.sub(r'^(?:mdl|models)/|\.r?mdl$', '', name)


def followed(folders, source, target):
    """(names in the files of the target game that the texts of a port lead to, those files, models, tables only the source has)."""
    owned, queue, models = set(), [], set()

    def names(quoted, settings):
        for name in quoted:
            if MODEL.fullmatch(name):
                models.add(_model(name))
            else:
                queue.append((name, settings))

    for path in sound_names.text_files(folders):
        text = sound_names._text(path)
        owned.add(sound_names.script_path(path))
        names(sound_names.quoted(path, text), path.suffix.lower() not in sound_names.SCRIPTS)
    said, files, absent, seen = {}, set(), set(), set()
    while queue:
        item = queue.pop()
        name, settings = item
        if item in seen:
            continue
        seen.add(item)
        key = name.replace('\\', '/').casefold()
        table = f'{TABLES}{key}.txt'
        found = {table}
        if settings:  # a settings text also names files and script functions; in a script those are just words
            found |= target.stems.get(key.rsplit('/', 1)[-1], set()) if key.endswith('.txt') else set()
            found |= target.functions.get(name, set())
        if table in source.quoted or table in target.quoted:
            if table not in owned | target.quoted.keys():
                absent.add(name)
            elif key != INHERITED:
                queue.append((INHERITED, settings))
        for file in found & target.quoted.keys() - owned - files:
            files.add(file)
            said.update((sound_names.event_key(n), n) for n in target.quoted[file])
            if not file.endswith(tuple(sound_names.SCRIPTS)):
                names(target.quoted[file], True)
    return said, files, models, absent


def model_sequences(models, packages):
    """[(rseq bytes, GUID)] of the models that the packages of the game have, each sequence once."""
    from port_sounds import _inventory, _native

    if not models or not packages:
        return []
    owners = {}
    for row in _inventory(packages, '--type', 'mdl_'):
        if _model(row['asset_name']) in models:
            owners.setdefault(row['file_name'], set()).add(row['guid'])
    found = {}
    for package in packages:
        if guids := sorted(owners.get(Path(package).name, ())):
            with rut_scratch.TemporaryDirectory() as work:
                out = Path(work) / 'rig'
                _native(['export', package, *(part for guid in guids for part in ('--guid', guid)), '--rig-animations', '--out', out])
                known = {row['asset_name'].casefold(): row['guid'] for row in _inventory([package], '--type', 'aseq')}
                for path in sorted(out.rglob('*.rseq')):
                    name = path.relative_to(out).as_posix().casefold()
                    found.setdefault(name, (path.read_bytes(), known.get(name)))
    return list(found.values())
