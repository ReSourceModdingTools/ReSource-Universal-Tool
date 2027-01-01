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


def model_sounds(models, packages):
    """The names of the sounds in the sequences of the models that the packages of the game have, in the order of the packages."""
    from kept_sounds import digest, kept
    import package_listings
    import port_sounds
    from resource_model.concurrency import ProgramPool
    from resource_model.format_profiles import studio

    if not models or not packages:
        return []

    def listed():
        rows, unread = {}, {}
        for row in port_sounds._inventory(packages, '--type', 'mdl_', failed=unread):
            rows.setdefault(row['file_name'], []).append((_model(row['asset_name']), row['guid']))
        if unread:
            raise package_listings.Unread(rows, unread)  # so that it is not kept for the next time
        return rows

    stamps = port_sounds._stamps(packages)
    failed = {}
    try:
        owners = kept('sound-models', [(__file__, '_model')], stamps, listed)
    except package_listings.Unread as error:
        owners, failed = error.rows, dict(error.failed)
    form = [digest((port_sounds.HERE / 'sound_events.json').read_bytes()),
            *(studio(field, 7) for field in ('seqdesc_event_stride', 'seqdesc_event_name_size'))]

    def names(item):
        """{sequence: its sounds} of the wanted models in 1 package."""
        package, stamp, guids = item

        def read():
            with rut_scratch.TemporaryDirectory() as work:
                out = Path(work) / 'rig'
                port_sounds._native(
                    ['export', package, *(part for guid in guids for part in ('--guid', guid)), '--rig-animations', '--out', out])
                return {path.relative_to(out).as_posix().casefold(): [text for *_, text in port_sounds.sequence_rows(path.read_bytes()) if text]
                        for path in sorted(out.rglob('*.rseq'))}

        try:
            return kept('sound-sequences', [(port_sounds.__file__, 'sequence_rows')], [stamp, guids, *form], read)
        except (OSError, RuntimeError, ValueError) as error:
            failed[package] = str(error)
            return {}

    work = [(package, stamp, guids) for package, stamp in zip(packages, stamps)
            if (guids := sorted({guid for name, guid in owners.get(Path(package).name, ()) if name in models}))]
    found = {}
    with ProgramPool(name='model sounds') as pool:
        for sequences in pool.map(names, work):
            for name, texts in sequences.items():
                found.setdefault(name, texts)
    port_sounds.tell_unread(failed, 'the search for the sounds of the models of the game')
    return [text for texts in found.values() for text in texts]
