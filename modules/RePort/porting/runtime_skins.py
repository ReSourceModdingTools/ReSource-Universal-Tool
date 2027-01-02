"""The skins that Titanfall 2 gives a model when it loads it, from the list scripts/skins.rson.

The studio file of such a model has only its default look. The list names, by file name of the model, the material of each
skin for the first slots: `skinMaterialSlots` of them, one after the other for each skin. The names are relative to the folder
that the model's own materials of these slots are in. Season 3 has no such list, so a converted model gets the skins itself,
with the same numbers. A skin only changes which material a slot names; the materials are Titanfall 2's own.

A model can also have decals in the list, such as the nose art of a Titan: any of them goes with any skin and any camo. Season 3
draws a material in the place of another one on an entity with a skin mod, so each decal becomes a skin mod with its own name from
the list. Its number is no name: 2 models with the same first decal can have different ones for the same number.

A file beside the source model (`<model>.skins`) holds its skins from the moment the model is read until it is converted.
"""

import json
import os
from pathlib import Path
import struct
import tempfile

import studio_skins
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_scratch  # noqa: E402

LIST = 'scripts/skins.rson'
SUFFIX = '.skins'
SCHEMA = 'resource-runtime-skins-v4'


def _canonical(name):
    return name.replace('\\', '/').casefold()


def decal_mods(entry):
    """The names of the skin mods for the decals of a listed model, in the order of their numbers."""
    return [_canonical(name) for name in entry.get('decals') or ()]


def newest(packages):
    """The package that the game reads the list from: the last patch wins."""
    from port_packages import package_revision

    return max(packages, key=lambda p: (package_revision(p)[1], str(p).casefold()))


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


def source_decals(studio, entry):
    """The materials of the decals of a model in the order of their numbers. The first one is its own. Empty for a model without them."""
    from port_models import _source_metadata

    listed = entry.get('decals') or []
    own = next((n for n in _source_metadata(studio)['materials'] if listed and _canonical(n).endswith(_canonical(listed[0]))), None)
    return [own[:len(own) - len(listed[0])] + name for name in listed] if own else []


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

    found, frames, owned, art, mods = {}, {}, {}, {}, {}
    models = [path for path in map(Path, models)]
    if not any(path.name.casefold() in entries for path in models):
        return {}
    for path in models:
        studio = path.read_bytes()
        if studio[:8] != b'IDST\x35\0\0\0':
            continue
        frames[path] = required_model_frame_profile(studio, path)
        owned[path] = {route(studio, name) for name in _source_metadata(studio)['materials']}
        if (entry := entries.get(path.name.casefold())) and (skins := source_skins(studio, entry)):
            found[path] = studio, *skins
            art[path], mods[path] = source_decals(studio, entry), decal_mods(entry)
    have = present(sorted({route(found[path][0], n) for path in found for row in (*found[path][2], art[path]) for n in row})) if found else ()
    shown = {path: {name: route(studio, name) for row in rows for name in row if route(studio, name) in have} for path, (studio, _, rows) in found.items()}

    def others(path):
        made = {}
        for model, names in owned.items():
            for name in names:
                made.setdefault(name, set()).add(frames[model])
        return sorted(name for name, target in shown[path].items() if frames[path] not in made.get(target, {frames[path]}))

    # A model that changes its vertices changes which kind its own materials are made for, so look again after each one.
    while changed := next((p for p in found if others(p) and frames[p] != required_model_frame_profile(found[p][0], p, normals_from_faces=True)), None):
        frames[changed] = required_model_frame_profile(found[changed][0], changed, normals_from_faces=True)
    out = {}
    for path, (studio, own, rows) in found.items():
        rows = [[name if name in shown[path] else None for name in row] for row in rows]
        decals = {name: target for name in art[path] if (target := route(studio, name)) in have}
        path.with_suffix(SUFFIX).write_text(
            json.dumps({'schema': SCHEMA, 'slots': own, 'skins': rows, 'decals': [name if name in decals else None for name in art[path]],
                        'decalMods': mods[path], 'others': others(path), 'frame': frames[path]}, indent=1) + '\n',
            encoding='utf-8')
        out[path] = sorted({*shown[path].values(), *decals.values()})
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
    return data['frame'] if data else required_model_frame_profile(studio, model)


def materials(model):
    """The materials that only the skins and the decals of a source model name."""
    if not (data := _placed(model)):
        return []
    known = {_canonical(name) for name in (*data['slots'], *data['decals'][:1]) if name}
    return list({_canonical(n): n for row in (*data['skins'], data['decals']) for n in row if n and _canonical(n) not in known}.values())


def shows_camo(material):
    """Whether the game puts the camo of the entity in this exported material. Its other skins are paints."""
    import port_camos

    path = Path(material)
    if path.suffix.casefold() != '.json':
        return False
    flags = json.loads(path.read_text(encoding='utf-8-sig')).get('glueFlags') or 0
    return bool(port_camos.number(flags) & port_camos.FLAG)


def with_skins(studio, own, rows, made):
    """The converted model with these skins. made(name, type) is what a material became for this kind of model."""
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
            if not name or not made(name, studio[types_at + like]):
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


def add(source, path, made):
    """Give the converted model at path the skins of its source model. Says whether it has any."""
    if not (found := read(source)):
        return False
    path = Path(path)
    data = with_skins(path.read_bytes(), *found, made)
    # The file can be a link into the work cache, so the changed one is a new file.
    handle, new = tempfile.mkstemp(dir=path.parent, prefix='.skins-')
    with os.fdopen(handle, 'wb') as stream:
        stream.write(data)
    rut_scratch.replace(new, path)
    return True


def decals(source, path, made):
    """The decals of a converted model that still has the material names of its source, as [{the material it replaces, material, skin mod}]."""
    placed = _placed(source) or {}
    listed = placed.get('decals')
    if not listed or not listed[0]:
        return []
    studio = Path(path).read_bytes()
    slot = next((i for i, (name, _) in enumerate(studio_skins.textures(studio)) if _canonical(name) == _canonical(listed[0])), None)
    if slot is None:
        return []
    kind = studio[struct.unpack_from('<I', studio, studio_skins.TYPES)[0] + slot]
    became = [name and made(name, kind) for name in listed]
    if not became[0]:
        return []
    return [{'base': became[0]['guid'], 'material': new['guid'], 'skinMod': mod}
            for mod, new in zip(placed['decalMods'], became, strict=True) if new and new['guid'] != became[0]['guid']]


def link_decals(data, rows):
    """Write into the materials of a finished port which material each of the decals replaces, and for which skin mod."""
    from port_camos import _graph, _read, _replace

    places, taken = {}, {}
    for row in rows:
        place = row['base'], row['skinMod']
        if places.setdefault(row['material'], place) != place:
            raise ValueError(f'The decal 0x{row["material"]:016x} has different names or places on 2 models')
        # The game hangs while it loads 2 materials for the same place.
        if (other := taken.setdefault(place, row['material'])) != row['material']:
            raise ValueError(f'The decals 0x{other:016x} and 0x{row["material"]:016x} both replace 0x{place[0]:016x} for the skin mod {place[1]}')
    files = _graph(data['files'], data['assetsDir'], ('matl',))['matl'] if places else {}

    def write(row):
        guid, (base, name) = row
        path = files[f'0x{guid:016x}'][1]
        _replace(path, json.dumps({**_read(path), 'skinModBase': f'0x{base:016x}', 'skinMod': name}, indent=2).encode())

    rut_scratch.by_folder(write, places.items(), lambda row: files[f'0x{row[0]:016x}'][1])
