"""What the physics data (PHY) of a model holds, and what in it the Season 3 engine refuses, ignores or cannot simulate.

The 1 check for every path that makes, packs or lists models. Names come from the files that are given: the surfaces of
the chosen game, the bones of the model, the models that exist. A problem is (short code, sentence).
"""

import math
import struct

from model_break_pieces import _blocks, property_text

# ragdoll_t holds 32 elements (The Book, O06-ragdoll-t); 0x14090ad80 makes no body from a model with more solids.
RAGDOLL_SOLIDS = 32
NUMBERS = ('mass', 'volume', 'damping', 'rotdamping', 'inertia', 'rollingdrag', 'massbias')
JOINT_NUMBERS = tuple(axis + what for axis in 'xyz' for what in ('min', 'max', 'friction'))
CODES = {
    'unreadable': 'the physics data cannot be read',
    'solid': 'a solid without a usable shape',
    'mass': 'a mass or volume that is not above 0',
    'number': 'a value that is not a number',
    'solids': 'solid descriptions that do not fit the shapes',
    'bone': 'a part whose bone the model lacks',
    'parent': 'a part whose parent the physics lacks',
    'joint': 'a joint between parts that do not exist',
    'limits': 'a joint whose lower limit is above the upper one',
    'loose': 'parts of a ragdoll that no joint holds',
    'many': 'more parts than a ragdoll can have',
    'surface': 'a surface the game does not know',
    'switched off': 'physics that the model header hides from the engine',
    'size': 'a stated size that differs from the data',
    'checksum': 'physics made for another model',
    'death': 'a ragdoll without the sequence that starts it',
    'piece': 'a break piece that does not exist',
    'lost': 'no physics although the source model has it',
}
# What keeps the physics from working; the rest runs, but not as made.
NOTES = ('surface', 'death', 'checksum')


def _reader():
    from modules.RePort.porting.resource_model import physics

    return physics


def _number(value):
    try:
        return float(value)
    except ValueError:
        return math.nan


def _solid(fields, hulls, volume):
    row = {key: _number(fields[key]) for key in NUMBERS if key in fields}
    return {
        'index': int(fields['index']) if fields.get('index', '').isdigit() else None,
        'name': fields.get('name', ''),
        'parent': fields.get('parent', ''),
        'surface': fields.get('surfaceprop', ''),
        'hulls': hulls,
        'hull_volume': volume,
        **row,
    }


def read(data):
    """The solids, joints, collision rules and break pieces of a PHY. ValueError when it cannot be read."""
    physics = _reader()
    try:
        parsed = physics.inspect_physics(data)
        text = property_text(data)
    except struct.error as error:
        raise ValueError(str(error)) from error
    native = 'groups' in parsed
    shapes = []
    for group in parsed['groups'] if native else parsed['surfaces']:
        if native:
            hulls = group['solids']
            centre = (group['unit_mass'], *group['mass_center'], *(v for row in group['origin_inertia_rows'] for v in row))
            turning = [group['origin_inertia_rows'][i][i] for i in range(3)]
        else:
            # Stored in metres; the volume is stated in cubic inches like the text's.
            hulls = [
                {'vertices': [tuple(v / 0.0254 for v in p) for p in ledge['vertices']], 'sides': ledge['triangles']}
                for ledge in group['ledges']
                if not ledge['flags'] & 3
            ]
            turning = group['rotation_inertia']
            centre = (*group['mass_center'], *turning)
        problem, volume = None, 0.0
        if not hulls:
            problem = 'has no hull'
        elif not all(map(math.isfinite, centre)):
            problem = 'has a mass centre or inertia that is not a number'
        elif min(turning) <= 0:
            problem = 'has an inertia that is not above 0'
        else:
            try:
                volume = sum(abs(physics._polyhedron_mass([hull])[0]) for hull in hulls)
            except ValueError as error:
                problem = f'has a flat hull ({error})'
        shapes.append({'hulls': len(hulls), 'volume': volume, 'problem': problem})
    solids, joints, pairs, pieces, settings, others = [], [], [], [], {}, {}
    for name, rows in _blocks(text):
        fields = {key: value for key, value, _, _ in rows}
        if name == 'solid':
            at = int(fields['index']) if fields.get('index', '').isdigit() else -1
            shape = shapes[at] if 0 <= at < len(shapes) else {'hulls': 0, 'volume': 0.0}
            solids.append(_solid(fields, shape['hulls'], shape['volume']))
        elif name == 'ragdollconstraint':
            joints.append(
                {
                    **{key: int(fields[key]) if fields.get(key, '').lstrip('-').isdigit() else -1 for key in ('parent', 'child')},
                    **{key: _number(fields.get(key, '0')) for key in JOINT_NUMBERS},
                }
            )
        elif name == 'collisionrules':
            pairs += [value for key, value, _, _ in rows if key == 'collisionpair']
            others.update({key: value for key, value in fields.items() if key != 'collisionpair'})
        elif name == 'break':
            pieces.append(fields.get('model') or fields.get('ragdoll') or '')
        elif name == 'editparams':
            settings = fields
        else:
            others[name] = others.get(name, 0) + 1
    return {
        'form': 'Season 3' if native else 'Valve',
        'checksum': parsed['checksum'],
        'size': len(data),
        'shapes': shapes,
        'solids': solids,
        'joints': joints,
        'collision_pairs': pairs,
        'pieces': [piece.replace('\\', '/') for piece in pieces if piece],
        'settings': settings,
        'other': others,
    }


# Where a studio header keeps what the check needs, by its version: bone count and table, size of a bone, the solid of a bone.
_STUDIO = {52: (156, 216, 172), 53: (160, 244, 196), 54: (160, 184, 160)}


def model_facts(data):
    """{checksum, bones: [(name, solid index)], and for a Season 3 model its physics switch and size} or None."""
    if len(data) < 480 or data[:4] != b'IDST':
        return None
    version = struct.unpack_from('<i', data, 4)[0]
    if version not in _STUDIO:
        return None
    field, stride, solid = _STUDIO[version]
    count, table = struct.unpack_from('<2i', data, field)
    if count < 0 or table < 0 or table + count * stride > len(data):
        raise ValueError('The bone table leaves the model')
    bones = []
    for at in range(table, table + count * stride, stride):
        start = at + struct.unpack_from('<i', data, at)[0]
        bones.append((data[start : data.index(b'\0', start)].decode('latin-1'), struct.unpack_from('<i', data, at + solid)[0]))
    found = {'version': version, 'checksum': struct.unpack_from('<I', data, 8)[0], 'bones': bones}
    if version == 54:
        found.update(switch=struct.unpack_from('<i', data, 460)[0], stated=struct.unpack_from('<i', data, 476)[0])
    return found


def problems(data, model=None, *, surfaces=None, has_model=None, death_sequence=None):
    """(what read() returns or None, [(code, sentence)]) of 1 PHY.

    model: bytes of its studio model. surfaces: names the game knows. has_model(path): does a break piece exist.
    death_sequence: whether the model has a sequence for ACT_DIERAGDOLL, None when that is not known.
    """
    found = []

    def add(code, text):
        found.append((code, text))

    try:
        facts = read(data)
    except ValueError as error:
        return None, [('unreadable', f'The physics data cannot be read: {error}')]
    solids, shapes = facts['solids'], facts['shapes']
    named = {row['index']: row['name'] or f"part {row['index']}" for row in solids}
    jointed = len(shapes) > 1 and bool(facts['joints'])
    for index, shape in enumerate(shapes):
        if shape['problem']:
            add('solid', f"{named.get(index, f'Part {index}')} {shape['problem']}")
    indexes = [row['index'] for row in solids]
    if sorted(indexes, key=lambda v: -1 if v is None else v) != list(range(len(shapes))):
        add('solids', f'{len(shapes)} shapes, but the text describes the parts {indexes}')
    for row in solids:
        label = row['name'] or f"part {row['index']}"
        for key in NUMBERS:
            value = row.get(key)
            if value is not None and not math.isfinite(value):
                add('number', f'{label}: {key} is not a number')
        if 'mass' in row and row['mass'] <= 0:
            add('mass', f"{label}: mass {row['mass']:g}")
        if 'volume' in row and row['volume'] <= 0:
            add('mass', f"{label}: volume {row['volume']:g}")
        if surfaces is not None and row['surface'] and row['surface'].casefold() not in surfaces:
            add('surface', f"{label}: the game has no surface \"{row['surface']}\" and uses its default one")
    names = {name.casefold() for name in named.values()}
    for row in solids:
        if row['parent'] and row['parent'].casefold() not in names:
            add('parent', f"{row['name']}: its parent {row['parent']} is no part of the physics")
    for joint in facts['joints']:
        ends = (joint['parent'], joint['child'])
        label = ' to '.join(named.get(end, str(end)) for end in ends)
        if ends[0] == ends[1] or not all(0 <= end < len(shapes) for end in ends):
            add('joint', f'The joint {label} names a part that does not exist or itself')
        for axis in 'xyz':
            low, high = joint[axis + 'min'], joint[axis + 'max']
            if not all(math.isfinite(joint[axis + what]) for what in ('min', 'max', 'friction')):
                add('number', f'The joint {label}: a limit of the {axis} axis is not a number')
            elif low > high:
                add('limits', f'The joint {label}: {axis} goes from {low:g} to {high:g} degrees')
    if jointed:
        if len(shapes) > RAGDOLL_SOLIDS:
            add('many', f'{len(shapes)} parts; the engine makes no ragdoll of more than {RAGDOLL_SOLIDS}')
        held = {joint['child'] for joint in facts['joints']}
        loose = [named.get(i, str(i)) for i in range(len(shapes)) if i not in held]
        if len(loose) > 1:
            add('loose', f"{len(loose)} parts hang on no joint: {', '.join(loose)}")
        if death_sequence is False:
            add('death', 'No sequence with the activity ACT_DIERAGDOLL, so the game makes no ragdoll of a character with this model')
    header = None
    if model is not None:
        try:
            header = model_facts(model)
        except (ValueError, struct.error) as error:
            add('unreadable', f'The bones of the model cannot be read: {error}')
    if header:
        bones = {name.casefold() for name, _ in header['bones']}
        if len(shapes) > 1:
            for row in solids:
                if row['name'].casefold() not in bones:
                    add('bone', f"{row['name'] or row['index']}: the model has no bone of this name")
        if 'switch' in header:
            if not header['switch']:
                add('switched off', 'The model header says it has no physics, so the engine never reads it')
            # A model may leave the size out (0); the text then ends the data.
            if header['stated'] and header['stated'] != len(data):
                add('size', f"The model states {header['stated']} bytes of physics, the data has {len(data)}")
        if facts['form'] == 'Season 3' and facts['checksum'] != header['checksum']:
            add('checksum', f"Physics for model {facts['checksum']:08X}, this one is {header['checksum']:08X}")
    if has_model is not None:
        for piece in dict.fromkeys(facts['pieces']):
            if not has_model(piece):
                add('piece', f'The break piece {piece} does not exist')
    return facts, found
