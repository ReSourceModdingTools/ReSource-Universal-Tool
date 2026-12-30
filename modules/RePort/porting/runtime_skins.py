"""The skins that Titanfall 2 gives a model when it loads it, from the list scripts/skins.rson.

The studio file of such a model has only its default look. The list names, by file name of the model, the material of each
skin for the first slots: `skinMaterialSlots` of them, one after the other for each skin. The names are relative to the folder
that the model's own materials of these slots are in. Season 3 has no such list, so a converted model gets the skins itself,
with the same numbers. A skin only changes which material a slot names; the materials are Titanfall 2's own.

A file beside the source model (`<model>.skins`) holds its skins from the moment the model is read until it is converted.
"""

import json
import os
from pathlib import Path
import re
import struct
import tempfile

import studio_skins

LIST = 'scripts/skins.rson'
SUFFIX = '.skins'
SCHEMA = 'resource-runtime-skins-v2'


def _canonical(name):
    return name.replace('\\', '/').casefold()


def newest(packages):
    """The package that the game reads the list from: the last patch wins."""
    patch = re.compile(r'\((\d+)\)$')
    return max(packages, key=lambda p: (int(m[1]) if (m := patch.search(Path(p).stem)) else 0, str(p).casefold()))


def registry(document):
    """{model file name: its entry} of an exported list. A model that is listed 2 times has its first entry."""
    found = {}
    for block in document['data']:
        for name, entry in block.items():
            if isinstance(entry, dict) and entry.get('skins') and entry.get('skinMaterialSlots'):
                found.setdefault(name.casefold(), entry)
    return found


def exported(folder):
    """The list in a folder that it was exported to."""
    paths = list(Path(folder).rglob('*.structured.json'))
    if len(paths) != 1:
        raise ValueError(f'{LIST} was not exported')
    return json.loads(paths[0].read_text(encoding='utf-8-sig'))


def source_skins(studio, entry):
    """(own materials of the slots, [materials of the slots for each skin]), or None when the entry is for another model."""
    from port_models import _source_metadata

    names = _source_metadata(studio)['materials']
    width, _, table = struct.unpack_from('<3i', studio, 224)
    slots, listed = entry['skinMaterialSlots'], entry['skins']
    if slots > width or len(listed) % slots:
        return None
    own = [names[i] for i in struct.unpack_from(f'<{slots}h', studio, table)]
    rows = [listed[at:at + slots] for at in range(0, len(listed), slots)]
    if not all(_canonical(name).endswith(_canonical(first)) for name, first in zip(own, rows[0])):
        return None
    folders = [name[:len(name) - len(first)] for name, first in zip(own, rows[0])]
    return own, [[folder + name for folder, name in zip(folders, row)] for row in rows]


def route(studio, name):
    """The package name of a material of this model."""
    family = 'fix' if struct.unpack_from('<i', studio, 156)[0] & 0x10 else 'skn'
    return f'material/{_canonical(name).removeprefix("material/")}_{family}.rpak'


def place(models, entries, present):
    """Write the skins of the models that the list has beside them. present(routes) says which of the materials the game has.

    A slot whose material the game does not have keeps the default look. models are all models of the port: which of them have
    a material themselves, for vertices of another kind, is written down too. A model that only has another kind of vertices
    because some have no normal gets those from its faces and the usual vertices, so it can show these materials.
    Returns {model: [package names of the materials]}.
    """
    from port_models import _source_metadata, required_model_frame_profile

    found, frames, owned = {}, {}, {}
    models = [path for path in map(Path, models)]
    if not any(path.name.casefold() in entries for path in models):
        return {}
    for path in models:
        studio = path.read_bytes()
        if studio[:8] != b'IDST\x35\0\0\0':
            continue
        frames[path] = required_model_frame_profile(studio)
        owned[path] = {route(studio, name) for name in _source_metadata(studio)['materials']}
        if (entry := entries.get(path.name.casefold())) and (skins := source_skins(studio, entry)):
            found[path] = studio, *skins
    have = present(sorted({route(studio, n) for studio, _, rows in found.values() for row in rows for n in row})) if found else ()
    shown = {path: {name: route(studio, name) for row in rows for name in row if route(studio, name) in have} for path, (studio, _, rows) in found.items()}

    def others(path):
        made = {}
        for model, names in owned.items():
            for name in names:
                made.setdefault(name, set()).add(frames[model])
        return sorted(name for name, target in shown[path].items() if frames[path] not in made.get(target, {frames[path]}))

    # A model that changes its vertices changes which kind its own materials are made for, so look again after each one.
    while changed := next((p for p in found if others(p) and frames[p] != required_model_frame_profile(found[p][0], normals_from_faces=True)), None):
        frames[changed] = required_model_frame_profile(found[changed][0], normals_from_faces=True)
    out = {}
    for path, (studio, own, rows) in found.items():
        rows = [[name if name in shown[path] else None for name in row] for row in rows]
        path.with_suffix(SUFFIX).write_text(
            json.dumps({'schema': SCHEMA, 'slots': own, 'skins': rows, 'others': others(path), 'frame': frames[path]}, indent=1) + '\n',
            encoding='utf-8')
        out[path] = sorted(set(shown[path].values()))
    return out


def _placed(model):
    path = Path(model).with_suffix(SUFFIX)
    if not path.is_file():
        return None
    data = json.loads(path.read_text(encoding='utf-8'))
    if data['schema'] != SCHEMA:
        raise ValueError(f'{path.name} is not a list of skins')
    return data


def read(model):
    """(own materials, skins) that were placed beside a source model, else None."""
    data = _placed(model)
    return data and (data['slots'], data['skins'])


def of_others(model):
    """The materials of the skins that only other models of the port have themselves, for vertices of another kind."""
    data = _placed(model)
    return set(data['others']) if data else set()


def frame_profile(model, studio):
    """The kind of vertices that a source model is converted with."""
    from port_models import required_model_frame_profile

    data = _placed(model)
    return data['frame'] if data else required_model_frame_profile(studio)


def materials(model):
    """The materials that only the skins of a source model name."""
    own, rows = read(model) or ((), ())
    known = {_canonical(name) for name in own}
    return list({_canonical(n): n for row in rows for n in row if n and _canonical(n) not in known}.values())


def shows_camo(material):
    """Whether the game puts the camo of the entity in this exported material. Its other skins are paints."""
    import port_camos

    path = Path(material)
    if path.suffix.casefold() != '.json':
        return False
    flags = json.loads(path.read_text(encoding='utf-8-sig')).get('glueFlags') or 0
    return bool(port_camos.number(flags) & port_camos.FLAG)


def with_skins(studio, own, rows, usable):
    """The converted model with these skins. usable(name, type) says whether a material was made for this kind of model."""
    have, base = studio_skins.textures(studio), studio_skins.skins(studio)
    if [_canonical(have[i][0]) for i in base[0][:len(own)]] != [_canonical(name) for name in own]:
        raise ValueError('The skins are for another model')
    types_at, = struct.unpack_from('<I', studio, studio_skins.TYPES)
    number, added = {_canonical(name): i for i, (name, _) in reversed(list(enumerate(have)))}, []
    out = []
    for at, row in enumerate(rows):
        start = list(base[at] if at < len(base) else base[0])
        for slot, name in enumerate(row):
            like = base[0][slot]
            if not name or not usable(name, studio[types_at + like]):
                continue
            if (key := _canonical(name)) not in number:
                number[key] = len(have) + len(added)
                added.append((name, 0, like))
            start[slot] = number[key]
        out.append(tuple(start))
    out += base[len(rows):]
    names = studio_skins.skin_names(studio)
    names += [f'skin{at}' for at in range(len(names), len(out))]
    return studio_skins.set_skins(studio, added, out, names[1:])


def add(source, path, usable):
    """Give the converted model at path the skins of its source model. Says whether it has any."""
    if not (found := read(source)):
        return False
    path = Path(path)
    data = with_skins(path.read_bytes(), *found, usable)
    # The file can be a link into the work cache, so the changed one is a new file.
    handle, new = tempfile.mkstemp(dir=path.parent, prefix='.skins-')
    with os.fdopen(handle, 'wb') as stream:
        stream.write(data)
    os.replace(new, path)
    return True
