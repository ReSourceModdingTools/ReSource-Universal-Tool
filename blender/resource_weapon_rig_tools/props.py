# SPDX-License-Identifier: GPL-3.0-or-later
"""Props: held objects, each exported as a model, a rig and an animation that belong together.

A prop has only the bones that were chosen for it, from any armature. Its movement is stored relative to the
attachment that holds it, so in the game it is parented to that attachment and needs nothing of the hand's rig.
The attachments are read from the model in the installed game. After the export the finished animation is read
back and every vertex of every frame is compared with the scene.
"""
import contextlib
import os
import re
import struct
import tempfile
from collections import namedtuple

import blf
import bpy
import gpu
import numpy as np
from bpy.props import CollectionProperty, EnumProperty, IntProperty, PointerProperty, StringProperty
from bpy_extras import view3d_utils
from gpu_extras.batch import batch_for_shader
from mathutils import Matrix, Vector
from mathutils.geometry import intersect_point_line

from . import game_rigs
from .rig_export import (BONE_SIZE, MOST_BONES, POSITION_TOLERANCE, SOURCE_AXES, ExportError, Prepared, RigBone, axis_turns,
                         fitting, followed_bones, placed, rest_heads, rig_titles, saved_tool, shared_joints, some,
                         turn_between)
from .smd_fix import game_rig_list, order, read_smd, world_of

MODELS = os.path.join(game_rigs.STORE, 'models.json')
ATTACHMENTS = os.path.join(game_rigs.STORE, 'attachments.json')
REACH = 14                  # pixels between the mouse and a bone, at a normal interface size
TURNED = 0.5                # degrees; Blender cannot store every orientation more exactly than that


def clean(name, empty):
    """A name the game accepts in paths."""
    return re.sub(r'[^A-Za-z0-9]+', '_', name).strip('_') or empty


def armature_of(mesh):
    arm = deformer(mesh)
    if arm:
        return arm
    above = mesh.parent
    while above and above.type != 'ARMATURE':
        above = above.parent
    return above


def deformer(mesh):
    return next((modifier.object for modifier in mesh.modifiers if modifier.type == 'ARMATURE' and modifier.object), None)


def weight_sums(mesh):
    """{bone name: how much of the mesh it moves}"""
    arm = deformer(mesh)
    names = {group.index: group.name for group in mesh.vertex_groups
             if arm and (bone := arm.data.bones.get(group.name)) and bone.use_deform}
    found = {}
    for vertex in mesh.data.vertices:
        for entry in vertex.groups:
            if entry.group in names and entry.weight > 0:
                found[names[entry.group]] = found.get(names[entry.group], 0) + entry.weight
    return found


# Attachments of the models in the game

def read_attachments(path):
    """{name: [bone, 12 values of its place on the bone]}"""
    with open(path, 'rb') as stream:
        data = stream.read()

    def number(at):
        return struct.unpack_from('<i', data, at)[0]

    def text(at):
        start = at + number(at)
        return data[start:data.index(b'\0', start)].decode('ascii')
    try:
        if data[:4] != b'IDST':
            raise ValueError('not a model')
        return {text(at): [text(number(0xa4) + number(at + 8) * BONE_SIZE), struct.unpack_from('<12f', data, at + 12)]
                for at in range(number(0xf8), number(0xf8) + number(0xf4) * 0x3c, 0x3c)}
    except (struct.error, ValueError) as error:
        raise ExportError(f'{os.path.basename(path)} could not be read: {error}') from error


def game_models(tool):
    """{path without mdl/ and .rmdl: (pack, GUID, stamp of the pack)}"""
    folder = game_rigs.game_folder(tool)
    found = {}
    for pack, (stamp, rows) in sorted(game_rigs.assets(tool, folder, 'mdl_', MODELS).items()):
        for name, guid in rows:
            short = name.replace('\\', '/').removeprefix('mdl/').removesuffix('.rmdl')
            found.setdefault(short, (pack, guid, stamp))
    return found


def model_for(arm, models):
    """The model that the armature is named after: the longest name that its own name starts with."""
    name = arm.name.lower()
    fits = [path for path in models if (short := path.rsplit('/', 1)[-1].lower()) and name.startswith(short)
            and not name[len(short):len(short) + 1].isalnum()]
    return max(fits, key=lambda path: len(path.rsplit('/', 1)[-1]), default='')


def attachments(tool, prop):
    """(model, {attachment: [bone, place]}) of the prop's holder, only those on a bone that Blender has too."""
    models = game_models(tool)
    model = prop.holder_model or model_for(prop.holder, models)
    if not model:
        raise ExportError(f'No model in the game is called {prop.holder.name}. Choose the model that holds {prop.name}')
    if model not in models:
        raise ExportError(f'The game has no model {model}')
    pack, guid, stamp = models[model]
    known = game_rigs.load(ATTACHMENTS, {})
    key = f'{pack} {guid}'
    if known.get(key, [None])[0] != stamp:
        with tempfile.TemporaryDirectory(prefix='resource_model_') as folder:
            result = game_rigs.run(tool, 'export', pack, '--guid', guid, '--no-auto-dependencies', '--model-format', 'native',
                                   '--out', os.path.join(folder, 'out'))
            files = [os.path.join(root, file) for root, _, names in os.walk(folder) for file in names if file.endswith('.rmdl')]
            if result.returncode or len(files) != 1:
                raise ExportError(f'{model} could not be read from {os.path.basename(pack)}')
            known[key] = [stamp, read_attachments(files[0])]
        game_rigs.save(ATTACHMENTS, known)
    bones = {bone.name.lower() for bone in prop.holder.data.bones}
    return model, {name: entry for name, entry in known[key][1].items() if entry[0].lower() in bones}


# What a prop is made of

Source = namedtuple('Source', 'object bone')        # bone is empty for a mesh that moves as a whole


class Plan:
    """1 prop, worked out: its rig, where every bone comes from and which bone moves which vertices."""

    def __init__(self, prop):
        self.name, self.lines = prop.name, []
        self.meshes = [entry.mesh for entry in prop.meshes if entry.mesh]
        self.sources, self.groups = [], {}
        self.grip, self.size = None, 1

    def links(self, ob):
        return self.groups[ob]


def is_there(ob):
    return ob is not None and ob.name in bpy.context.view_layer.objects


@contextlib.contextmanager
def at_rest(context, props):
    """Every armature of the props in its rest pose."""
    arms = {arm for prop in props for arm in [prop.holder, *(entry.mesh and deformer(entry.mesh) for entry in prop.meshes),
                                              *(bone.armature for bone in prop.bones)] if arm}
    before = {arm.data: arm.data.pose_position for arm in arms}
    try:
        for data in before:
            data.pose_position = 'REST'
        context.view_layer.update()
        yield
    finally:
        for data, position in before.items():
            data.pose_position = position
        context.view_layer.update()


def stands(source, graph):
    """Where a source is in the scene, without its scale."""
    shown = source.object.evaluated_get(graph)
    world = shown.matrix_world @ shown.pose.bones[source.bone].matrix if source.bone else shown.matrix_world
    return Matrix.LocRotScale(world.translation, world.to_quaternion(), None)


def plans(props, tool):
    """Call inside at_rest()."""
    for prop in props:
        if not prop.name.strip():
            raise ExportError('A prop has no name')
        missing = [entry for entry in prop.meshes if not is_there(entry.mesh)]
        if missing or not prop.meshes:
            raise ExportError(f'{prop.name}: its mesh is no longer in the scene. Add the prop again')
    rigs = game_rig_list(tool) if any(prop.holder or prop.rig == 'RESPAWN' for prop in props) else []
    return [plan(prop, tool, rigs) for prop in props]


def tree(prop, more=()):
    """more: other (armature, bone) that belong to it. (sources by bone name, parents by bone name, weights per mesh, climb(), root)"""
    sources, share, above = {}, {}, {}
    arms = {entry.armature for entry in prop.bones} | {deformer(entry.mesh) for entry in prop.meshes}
    follows = {arm: followed_bones(arm) for arm in arms if arm}
    chosen = {}
    for entry in prop.bones:
        if entry.armature is None or entry.name not in entry.armature.data.bones:
            raise ExportError(f'{prop.name}: the bone {entry.name} is gone. Take it out of the list')
        chosen[entry.armature, entry.name] = entry.name
    chosen.update({(arm, name): name for arm, name in more})
    weights = {entry.mesh: weight_sums(entry.mesh) for entry in prop.meshes}

    def climb(arm, name):
        """The prop's bone that a bone follows, itself included."""
        seen = set()
        while name and name not in seen:
            if (arm, name) in chosen:
                return name
            seen.add(name)
            name = follows[arm].get(name, '')
        return ''
    for (arm, name) in chosen:
        sources[name], share[name] = Source(arm, name), 0
        above[name] = climb(arm, follows[arm].get(name, ''))
    for mesh, sums in weights.items():
        if sums:
            for name, amount in sums.items():
                if owner := climb(deformer(mesh), name):
                    share[owner] += amount
        else:
            name = clean(mesh.name, 'mesh')
            sources[name], share[name], above[name] = Source(mesh, ''), len(mesh.data.vertices), ''
    if len({name.lower() for name in sources}) != len(chosen) + sum(not sums for sums in weights.values()):
        raise ExportError(f'{prop.name}: 2 of its bones or meshes have the same name')
    if not sources:
        raise ExportError(f'{prop.name} has no bones. Choose them with the eyedropper')

    def heavy(name):
        return share[name] + sum(heavy(child) for child, parent in above.items() if parent == name)
    root = max((name for name, parent in above.items() if not parent), key=heavy)
    for name, parent in above.items():
        if not parent and name != root:
            above[name] = root
    return sources, above, weights, climb, root


def plan(prop, tool, rigs):
    result = Plan(prop)
    if prop.holder:
        hold(result, prop, tool, rigs)
    sources, above, weights, climb, root = tree(prop)
    space, rest = resting(sources, root, result.size)
    if prop.rig == 'RESPAWN':
        game = game_rig(prop, rigs, rest, sources)
        # The rig's other bones move as they do in the scene too, where the armatures have them.
        more = {}
        for arm in dict.fromkeys(source.object for source in sources.values() if source.bone):
            for bone in arm.data.bones:
                if bone.name.lower() in lower(game[1]) and bone.name.lower() not in rest:
                    more.setdefault(bone.name.lower(), (arm, bone.name))
        sources, above, weights, climb, root = tree(prop, more.values())
        space, rest = resting(sources, root, result.size)
    for name in sources:
        if not name.isascii():
            raise ExportError(f'{name}: the game only takes plain letters and numbers in bone names')
    moving = [root] if prop.rig == 'ROOT' else list(sources)
    if prop.rig == 'RESPAWN':
        prepared = on_game_rig(result, prop, game, rest, space)
    else:
        prepared = on_own_rig(moving, above, {name: rest[name.lower()] for name in moving}, space)
    result.prepared = prepared
    index = {bone.name.lower(): at for at, bone in enumerate(prepared.bones)}
    by_name = {name.lower(): source for name, source in sources.items()}
    result.sources = [by_name.get(bone.name.lower()) if bone.name.lower() in prepared.rest else None for bone in prepared.bones]
    moved = {}
    for mesh, sums in weights.items():
        links, own = {}, root
        if sums:
            arm = deformer(mesh)
            for group in mesh.vertex_groups:
                if group.name in sums:
                    owner = climb(arm, group.name) or root
                    owner = owner if owner.lower() in index else root
                    if owner != group.name:
                        moved[group.name] = owner
                    links[group.index] = index[owner.lower()]
        else:
            own = clean(mesh.name, 'mesh')
            own = own if own.lower() in index else root
        result.groups[mesh] = links, index[own.lower()]
    result.lines.append(f'Bones: {some([bone.name for bone in prepared.bones])}')
    if moved and prop.rig != 'ROOT':
        result.lines.append(f'Not chosen, so their part of the mesh follows another bone: '
                            f'{some([f"{name} follows {owner}" for name, owner in moved.items()])}')
    return result


def on_own_rig(names, above, rest, space):
    turn = SOURCE_AXES
    bones, index, waiting = [], {}, list(names)
    if len(waiting) > MOST_BONES:
        raise ExportError(f'{len(waiting)} bones. The game takes at most {MOST_BONES} in 1 rig')
    while waiting:
        for name in [name for name in waiting if above[name] not in waiting]:
            parent = above[name]
            local = rest[parent].inverted() @ rest[name] if parent in index else rest[name]
            index[name] = len(bones)
            bones.append(RigBone(name, index.get(parent, -1), turn.inverted() @ local @ turn))
            waiting.remove(name)
    own = {name: above[name] if above[name] in index else '' for name in names}
    return Prepared(bones, own, [], (None, None), {name.lower(): matrix for name, matrix in rest.items()}, turn, True, (), space)


def resting(sources, root, size):
    """(where the prop's origin is in the scene, {bone name in small letters: its rest place from there})"""
    graph = bpy.context.evaluated_depsgraph_get()
    place = {name: stands(source, graph) for name, source in sources.items()}
    origin, rest = place[root].translation.copy(), {}
    for name, world in place.items():
        world.translation = (world.translation - origin) / size
        rest[name.lower()] = world
    return Matrix.Translation(origin) @ Matrix.Scale(size, 4), rest


def lower(rig):
    return {bone.name.lower() for bone in rig.bones}


def lacking(rig, names):
    known = lower(rig)
    return [name for name in names if name.lower() not in known]


def differences(rig, rest):
    """(axis turn that fits best, bones in another place, bones turned differently, bones compared)"""
    joints = shared_joints(rig, rest)
    if not joints:
        return SOURCE_AXES, [], [], 0

    def against(turn):
        wide, moved, turned, angles = turn.to_4x4(), [], [], 0
        for name, game, own in joints:
            angle = turn_between(wide @ game @ wide.inverted(), own)
            angle = min(angle, 2 * np.pi - angle)
            angles += angle
            if (turn @ game.translation - own.translation).length > POSITION_TOLERANCE:
                moved.append(name)
            if np.degrees(angle) > TURNED:
                turned.append(name)
        return (len(moved), angles), wide, moved, turned
    _, wide, moved, turned = min((against(turn) for turn in axis_turns()), key=lambda entry: entry[0])
    return wide, moved, turned, len(joints)


def game_rig(prop, rigs, rest, sources):
    """(path, rig): the chosen rig, or else the closest one that has all of the prop's bones."""
    holding = [(path, rig) for path, rig in rigs if rest.keys() <= lower(rig)]
    if prop.respawn_rig:
        path = rig_titles([path for path, _ in rigs]).get(prop.respawn_rig)
        rig = next((rig for other, rig in rigs if other == path), None)
        if rig is None:
            raise ExportError(f'The game has no rig called {prop.respawn_rig}')
        extra = lacking(rig, sources)
        if extra:
            raise ExportError(f'{prop.name}: {prop.respawn_rig} has no {some(extra)}. Take them out of the bones, '
                              'choose another rig or use My rig')
    elif holding:
        def distance(entry):
            _, moved, turned, count = differences(entry[1], rest)
            return 2 * len(moved) - count, len(turned), len(entry[1].bones), entry[0]
        path, rig = min(holding, key=distance)
    else:
        path, rig = min(rigs, key=lambda entry: (len(lacking(entry[1], sources)), len(entry[1].bones), entry[0]))
        extra = lacking(rig, sources)
        raise ExportError(f'{prop.name}: no rig in the game has all of its bones. The closest is {os.path.basename(path)}, '
                          f'without {some(extra)}. Take them out of the bones or use My rig')
    return path, rig


def on_game_rig(result, prop, game, rest, space):
    """Exactly the bones of 1 rig in the game. Says what is different in Blender."""
    path, rig = game
    turn, moved, turned, _ = differences(rig, rest)
    result.lines.append(f'Rig: the same as {os.path.splitext(os.path.basename(path))[0]}')
    if moved:
        result.lines.append(f"In another place than Respawn's: {some(moved)}")
    if turned:
        result.lines.append(f"Turned differently from Respawn's: {some(turned)}")
    return Prepared(list(rig.bones), {}, moved, (path, rig), rest, turn, True, (), space)


def hold(result, prop, tool, rigs):
    if not prop.attachment:
        raise ExportError(f'{prop.name}: choose the attachment of {prop.holder.name} that holds it')
    model, known = attachments(tool, prop)
    if prop.attachment not in known:
        raise ExportError(f'{model} has no attachment {prop.attachment} on a bone of {prop.holder.name}')
    name, values = known[prop.attachment]
    bone = next(bone.name for bone in prop.holder.data.bones if bone.name.lower() == name.lower())
    fits = fitting(rigs, placed(prop.holder, False))
    turn = fits[0][0][1].to_4x4() if fits else SOURCE_AXES
    if fits:        # a skeleton of the game keeps the game's size, whatever its size is in the scene
        result.size = sum(abs(value) for value in prop.holder.matrix_world.to_scale()) / 3
    result.grip = Source(prop.holder, bone), turn @ Matrix((values[:4], values[4:8], values[8:], (0, 0, 0, 1)))
    result.lines.append(f'Attach it to {prop.attachment} of {model}')


# Every frame

def mover(prop):
    """The armature whose animations a prop is in: its holder, or else the first one it has bones of."""
    return prop.holder or next((arm for arm in [*(bone.armature for bone in prop.bones),
                                                *(entry.mesh and deformer(entry.mesh) for entry in prop.meshes)] if arm), None)


def sample(context, made, span):
    """Per plan (poses, [{mesh: its vertices in the space of the attachment}]) of every frame of the span."""
    result = [([], []) for _ in made]
    for frame in range(span[0], span[1] + 1):
        context.scene.frame_set(frame)
        graph = context.evaluated_depsgraph_get()
        for plan, (poses, shapes) in zip(made, result):
            shrink = Matrix.Scale(1 / plan.size, 4)

            def seen(source):
                matrix = stands(source, graph)
                matrix.translation /= plan.size
                return matrix
            hand = seen(plan.grip[0]) @ plan.grip[1] if plan.grip else SOURCE_AXES
            back = hand.inverted()
            poses.append(pose(plan.prepared, [source and back @ seen(source) @ plan.prepared.turn for source in plan.sources]))
            shapes.append({ob: vertices(ob, graph, back @ shrink) for ob in plan.meshes})
    return result


def pose(prepared, world):
    """Local transforms. Bones of a game rig that the prop does not have stay at rest between the ones it has."""
    bones = prepared.bones
    for at in reversed(range(len(bones))):
        parent = bones[at].parent
        if world[at] is not None and parent >= 0 and world[parent] is None:
            world[parent] = world[at] @ bones[at].local.inverted()
    rest = rest_heads(bones)
    first = next(at for at, matrix in enumerate(world) if matrix is not None)
    for at, bone in enumerate(bones):
        if world[at] is None:
            world[at] = world[bone.parent] @ bone.local if bone.parent >= 0 else world[first] @ rest[first].inverted() @ rest[at]
    return [RigBone(bone.name, bone.parent, world[bone.parent].inverted() @ world[at] if bone.parent >= 0 else world[at])
            for at, bone in enumerate(bones)]


def vertices(ob, graph, place):
    shown = ob.evaluated_get(graph)
    mesh = shown.to_mesh()
    try:
        points = np.empty(len(mesh.vertices) * 3)
        mesh.vertices.foreach_get('co', points)
        matrix = np.array(place @ shown.matrix_world)
        return (points.reshape(-1, 3) @ matrix[:3, :3].T + matrix[:3, 3]).astype(np.float32)
    finally:
        shown.to_mesh_clear()


def compare(tool, plan, rig, sequence, shapes, folder, first_frame):
    """Plays the finished animation on the exported vertices and says how far they are from the scene at most."""
    result = game_rigs.run(tool, 'studio', 'decompile-animation', '--out', folder, '--rig', rig, sequence)
    files = [os.path.join(root, file) for root, _, names in os.walk(folder) for file in names if file.endswith('.smd')]
    smd = next((smd for file in files if len((smd := read_smd(file)).frames) == len(shapes)), None) if files else None
    if result.returncode or smd is None:
        raise ExportError(f'{plan.name}: the finished animation could not be read back, so it was not saved')
    index = {name.lower(): number for number, (name, _) in smd.bones.items()}
    if [bone.name.lower() for bone in plan.prepared.bones] != [smd.bones[number][0].lower() for number in sorted(smd.bones)]:
        raise ExportError(f'{plan.name}: the finished animation has other bones than its rig, so it was not saved')
    sequence_order, axes = order(smd.bones, plan.name), np.array(SOURCE_AXES)[:3, :3]
    unrest = [(SOURCE_AXES @ matrix @ SOURCE_AXES.inverted()).inverted() for matrix in rest_heads(plan.prepared.bones)]
    worst = 0, 0, ''
    for at, (frame, shape) in enumerate(zip(smd.frames, shapes)):
        world = world_of(smd, frame, sequence_order)
        moves = np.array([world[index[bone.name.lower()]] @ unrest[number] for number, bone in enumerate(plan.prepared.bones)])
        for ob, (points, vertex, bone, weight) in plan.frames.shapes.items():
            if len(shape[ob]) != len(points):
                raise ExportError(f'{ob.name} has another number of vertices on frame {first_frame + at}. '
                                  'Its modifiers must not change that')
            part = np.einsum('nij,nj->ni', moves[bone][:, :3, :3], points[vertex]) + moves[bone][:, :3, 3]
            shown = np.zeros((len(points), 3))
            np.add.at(shown, vertex, part * weight[:, None])
            distance = float(np.linalg.norm(shown - shape[ob] @ axes.T, axis=1).max())
            if distance > worst[0]:
                worst = distance, first_frame + at, ob.name
    return (f'Compared with the scene on all {len(shapes)} frames: at most {worst[0]:.3f} units off'
            + (f', {worst[2]} on frame {worst[1]}' if worst[0] >= 0.001 else ''))


# Settings

def fitting_search(work):
    """A search field that offers nothing while the game cannot be read."""
    def search(prop, _context, typed):
        try:
            return [name for name in work(prop) if typed.lower() in name.lower()]
        except (ExportError, OSError, game_rigs.GameError):
            return []
    return search


def rig_names(prop):
    names = {entry.name.lower() for entry in prop.bones}
    rigs = game_rig_list(saved_tool())
    titles = {path: title for title, path in rig_titles([path for path, _ in rigs]).items()}
    shared = {path: len(names & {bone.name.lower() for bone in rig.bones}) for path, rig in rigs}
    return [titles[path] for path, _ in sorted(rigs, key=lambda entry: (-shared[entry[0]], len(entry[1].bones), titles[entry[0]]))]


class PropBone(bpy.types.PropertyGroup):
    armature: PointerProperty(type=bpy.types.Object)


class PropMesh(bpy.types.PropertyGroup):
    mesh: PointerProperty(type=bpy.types.Object)


class Prop(bpy.types.PropertyGroup):
    meshes: CollectionProperty(type=PropMesh)
    bones: CollectionProperty(type=PropBone)
    selected_bone: IntProperty(name='Bone')
    holder: PointerProperty(name='Held by', type=bpy.types.Object, poll=lambda _prop, ob: ob.type == 'ARMATURE',
                            description='The armature that holds the prop, as it is in the game. Empty for a prop that nobody holds')
    holder_model: StringProperty(name='Model in the game', search=fitting_search(lambda prop: sorted(game_models(saved_tool()))),
                                 search_options={'SUGGESTION'},
                                 description='The model whose attachments are used. Empty uses the one that the armature is named after')
    attachment: StringProperty(name='Attach to', search=fitting_search(
        lambda prop: sorted(attachments(saved_tool(), prop)[1]) if prop.holder else []), search_options={'SUGGESTION'},
        description='The attachment that your script parents the prop to')
    rig: EnumProperty(name='Rig', items=(
        ('OWN', 'My rig', 'A rig with exactly the chosen bones, exported with the model'),
        ('RESPAWN', "Respawn's rig", 'Exactly the bones of a rig in the game. Bones that are different are listed'),
        ('ROOT', 'Root motion only', '1 bone that moves the whole prop')))
    respawn_rig: StringProperty(name="Respawn's rig", search=fitting_search(rig_names), search_options={'SUGGESTION'},
                                description='Empty uses the closest rig that has all of the bones')


class PropSettings(bpy.types.PropertyGroup):
    items: CollectionProperty(type=Prop)
    selected: IntProperty(name='Prop')


def current(context):
    settings = context.scene.resource_props
    return settings.items[settings.selected] if 0 <= settings.selected < len(settings.items) else None


def toggle(prop, arm, name):
    at = next((at for at, bone in enumerate(prop.bones) if bone.armature == arm and bone.name == name), None)
    if at is None:
        bone = prop.bones.add()
        bone.name, bone.armature = name, arm
        prop.selected_bone = len(prop.bones) - 1
    else:
        prop.bones.remove(at)
        prop.selected_bone = min(prop.selected_bone, len(prop.bones) - 1)


class RESOURCE_OT_add_prop(bpy.types.Operator):
    bl_idname = 'resource.add_prop'
    bl_label = 'Add Prop'
    bl_description = 'Make 1 prop of the selected meshes, with the bones that move them'
    bl_options = {'REGISTER', 'UNDO'}

    @staticmethod
    def meshes(context):
        chosen = [ob for ob in context.selected_objects if ob.type == 'MESH']
        arms = {ob for ob in context.selected_objects if ob.type == 'ARMATURE'}
        # A selected armature stands for its meshes, unless some of them are selected themselves.
        return chosen or [ob for ob in context.view_layer.objects if ob.type == 'MESH' and ob.visible_get() and armature_of(ob) in arms]

    @classmethod
    def poll(cls, context):
        return any(ob.type in ('MESH', 'ARMATURE') for ob in context.selected_objects)

    def execute(self, context):
        meshes = self.meshes(context)
        if not meshes:
            self.report({'ERROR'}, 'Select the mesh of the prop')
            return {'CANCELLED'}
        settings = context.scene.resource_props
        active = context.view_layer.objects.active
        name = clean((active if active in meshes else meshes[0]).name, 'prop')
        taken, number, title = {prop.name for prop in settings.items}, 2, name
        while title in taken:
            title, number = f'{name}_{number}', number + 1
        prop = settings.items.add()
        prop.name = title
        settings.selected = len(settings.items) - 1
        for mesh in meshes:
            if mesh.mode == 'EDIT':
                mesh.update_from_editmode()
            prop.meshes.add().mesh = mesh
            for bone in weight_sums(mesh):
                if not any(entry.armature == deformer(mesh) and entry.name == bone for entry in prop.bones):
                    toggle(prop, deformer(mesh), bone)
        # Bones that are merged into the rig that holds them: that rig is the holder.
        arm = deformer(meshes[0])
        if arm and len(arm.data.bones) > len(prop.bones):
            prop.holder = arm
        prop.selected_bone = 0
        return {'FINISHED'}


class RESOURCE_OT_remove_prop(bpy.types.Operator):
    bl_idname = 'resource.remove_prop'
    bl_label = 'Remove Prop'
    bl_description = 'Take the prop out of the list. Its mesh and bones stay in the scene'
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        return current(context) is not None

    def execute(self, context):
        settings = context.scene.resource_props
        settings.items.remove(settings.selected)
        settings.selected = max(0, min(settings.selected, len(settings.items) - 1))
        return {'FINISHED'}


class RESOURCE_OT_remove_prop_bone(bpy.types.Operator):
    bl_idname = 'resource.remove_prop_bone'
    bl_label = 'Remove Bone'
    bl_description = 'Take the bone out of the prop. It stays in the armature'
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        prop = current(context)
        return prop is not None and 0 <= prop.selected_bone < len(prop.bones)

    def execute(self, context):
        prop = current(context)
        bone = prop.bones[prop.selected_bone]
        toggle(prop, bone.armature, bone.name)
        return {'FINISHED'}


# Eyedropper

def bone_lines(context, region, view, only=None):
    """(armature, bone name, both ends on the screen, distance to the viewer) of every visible bone, or of 1 armature's."""
    graph = context.evaluated_depsgraph_get()
    eye = view.view_matrix
    for arm in context.visible_objects:
        if arm.type != 'ARMATURE' or only and arm != only:
            continue
        shown = arm.evaluated_get(graph)
        for bone in shown.pose.bones:
            if getattr(bone, 'hide', False) or bone.bone.hide:
                continue
            head, tail = shown.matrix_world @ bone.head, shown.matrix_world @ bone.tail
            ends = [view3d_utils.location_3d_to_region_2d(region, view, point) for point in (head, tail)]
            if all(ends):
                yield arm, bone.name, ends, -(eye @ ((head + tail) / 2)).z


def bone_at(context, region, view, mouse, only=None):
    """(armature, bone name) under the mouse: a bone close to it, or else the one that moves the mesh there most."""
    reach, found = REACH * context.preferences.system.ui_scale, []
    for arm, name, (head, tail), depth in bone_lines(context, region, view, only):
        point, along = intersect_point_line(mouse, head, tail) if (tail - head).length > 0.01 else (head, 0)
        point = Vector(point[:2]) if 0 <= along <= 1 else head if along < 0 else tail
        distance = (mouse - point).length
        if distance <= reach:
            found.append((round(distance / reach * 4), depth, arm.name, name, arm))
    if found:
        best = min(found, key=lambda entry: entry[:4])
        return best[4], best[3]
    graph = context.evaluated_depsgraph_get()
    hit, place, _, face, ob, matrix = context.scene.ray_cast(
        graph, view3d_utils.region_2d_to_origin_3d(region, view, mouse), view3d_utils.region_2d_to_vector_3d(region, view, mouse))
    arm = deformer(ob) if hit and ob.type == 'MESH' else None
    if arm is None or only and arm != only:
        return None
    mesh = ob.evaluated_get(graph).data
    local = matrix.inverted() @ place
    vertex = min((mesh.vertices[at] for at in mesh.polygons[face].vertices), key=lambda vertex: (vertex.co - local).length)
    groups = {group.index: group.name for group in ob.vertex_groups if group.name in arm.data.bones}
    weights = [(entry.weight, groups[entry.group]) for entry in vertex.groups if entry.group in groups and entry.weight > 0]
    return (arm, max(weights)[1]) if weights else None


class BonePicker:
    """An eyedropper for bones in the 3D View. The operators built on it say what is chosen and what a click changes."""
    bl_label = 'Pick Bones'
    bl_options = {'REGISTER', 'UNDO'}

    chosen_note = ''        # beside the name of a bone that is chosen
    only = None             # the armature to pick from, or every visible one

    @classmethod
    def ready(cls, context):
        """Whether there is something to pick bones for."""
        raise NotImplementedError

    def keep(self, context):
        """What restore() needs to undo every click."""
        raise NotImplementedError

    def restore(self, context, kept):
        raise NotImplementedError

    def is_chosen(self, context, arm, name):
        raise NotImplementedError

    def click(self, context, arm, name):
        raise NotImplementedError

    @classmethod
    def poll(cls, context):
        return context.area is not None and context.area.type == 'VIEW_3D' and cls.ready(context)

    def invoke(self, context, _event):
        self.area = context.area
        self.region = next(region for region in self.area.regions if region.type == 'WINDOW')
        self.before = self.keep(context)
        self.under, self.mouse = None, Vector((0, 0))
        self.handle = bpy.types.SpaceView3D.draw_handler_add(self.paint, (context,), 'WINDOW', 'POST_PIXEL')
        context.window.cursor_modal_set('EYEDROPPER')
        context.workspace.status_text_set('Click: add or remove a bone    Enter or right click: done    Esc: cancel')
        context.window_manager.modal_handler_add(self)
        self.area.tag_redraw()
        return {'RUNNING_MODAL'}

    def inside(self, event):
        def over(region):
            return region.x <= event.mouse_x < region.x + region.width and region.y <= event.mouse_y < region.y + region.height
        return over(self.region) and not any(over(region) for region in self.area.regions
                                             if region.type != 'WINDOW' and region.width > 1 and region.height > 1)

    def modal(self, context, event):
        if not self.ready(context):
            return self.finish(context, {'CANCELLED'})
        if event.type in ('RET', 'NUMPAD_ENTER', 'RIGHTMOUSE') and event.value == 'PRESS':
            return self.finish(context, {'FINISHED'})
        if event.type == 'ESC' and event.value == 'PRESS':
            self.restore(context, self.before)
            return self.finish(context, {'CANCELLED'})
        if not self.inside(event):
            self.under = None
            self.area.tag_redraw()
            return {'PASS_THROUGH'}
        if event.type in ('MOUSEMOVE', 'LEFTMOUSE'):
            self.mouse = Vector((event.mouse_x - self.region.x, event.mouse_y - self.region.y))
            self.under = bone_at(context, self.region, self.area.spaces.active.region_3d, self.mouse, self.only)
            if event.type == 'LEFTMOUSE' and event.value == 'PRESS' and self.under:
                self.click(context, *self.under)
            self.area.tag_redraw()
            return {'RUNNING_MODAL'}
        return {'PASS_THROUGH'}

    def finish(self, context, result):
        bpy.types.SpaceView3D.draw_handler_remove(self.handle, 'WINDOW')
        context.window.cursor_modal_restore()
        context.workspace.status_text_set(None)
        self.area.tag_redraw()
        return result

    def cancel(self, context):
        self.finish(context, {'CANCELLED'})

    def paint(self, context):
        if not self.ready(context) or context.area != self.area:
            return
        scale, theme = context.preferences.system.ui_scale, context.preferences.themes[0].view_3d
        lines = {False: [], True: []}
        for arm, name, ends, _ in bone_lines(context, self.region, self.area.spaces.active.region_3d, self.only):
            if self.is_chosen(context, arm, name) or (arm, name) == self.under:
                lines[(arm, name) == self.under] += ends
        shader = gpu.shader.from_builtin('POLYLINE_UNIFORM_COLOR')
        gpu.state.blend_set('ALPHA')
        shader.bind()
        shader.uniform_float('viewportSize', (self.region.width, self.region.height))
        for under, points in lines.items():
            if points:
                shader.uniform_float('lineWidth', (6 if under else 4) * scale)
                shader.uniform_float('color', (1, 1, 1, 1) if under else (*theme.bone_pose_active[:3], 1))
                batch_for_shader(shader, 'LINES', {'pos': [(*point, 0) for point in points]}).draw(shader)
        gpu.state.blend_set('NONE')
        if self.under:
            blf.size(0, 14 * scale)
            blf.enable(0, blf.SHADOW)
            blf.shadow(0, 5, 0, 0, 0, 1)
            blf.color(0, 1, 1, 1, 1)
            text = self.under[1] + (f'  ({self.chosen_note})' if self.is_chosen(context, *self.under) else '')
            # Beside the mouse, but not under the sidebar.
            right = min([region.x - self.region.x for region in self.area.regions if region.type == 'UI' and region.width > 1
                         and region.x > self.region.x + self.mouse.x] + [self.region.width])
            x = min(self.mouse.x + 18 * scale, right - blf.dimensions(0, text)[0] - 10 * scale)
            blf.position(0, x, self.mouse.y + 14 * scale, 0)
            blf.draw(0, text)
            blf.disable(0, blf.SHADOW)


class RESOURCE_OT_pick_prop_bones(BonePicker, bpy.types.Operator):
    bl_idname = 'resource.pick_prop_bones'
    bl_description = 'Click bones, or the parts of a mesh that they move, to add them to the prop or take them out'

    chosen_note = 'in the prop'

    @classmethod
    def ready(cls, context):
        return current(context) is not None

    def keep(self, context):
        return [(bone.armature, bone.name) for bone in current(context).bones]

    def restore(self, context, kept):
        current(context).bones.clear()
        for arm, name in kept:
            toggle(current(context), arm, name)

    def is_chosen(self, context, arm, name):
        return any(bone.armature == arm and bone.name == name for bone in current(context).bones)

    def click(self, context, arm, name):
        toggle(current(context), arm, name)


# Panel

class RESOURCE_UL_props(bpy.types.UIList):
    def draw_item(self, _context, layout, _data, item, _icon, _active, _property):
        layout.prop(item, 'name', text='', emboss=False, icon='MESH_DATA')


class RESOURCE_UL_prop_bones(bpy.types.UIList):
    def draw_item(self, _context, layout, _data, item, _icon, _active, _property):
        layout.label(text=item.name, icon='BONE_DATA')


def draw(layout, context):
    settings = context.scene.resource_props
    box = layout.box()
    row = box.row()
    row.template_list('RESOURCE_UL_props', '', settings, 'items', settings, 'selected', rows=2)
    column = row.column(align=True)
    column.operator('resource.add_prop', text='', icon='ADD')
    column.operator('resource.remove_prop', text='', icon='REMOVE')
    prop = current(context)
    if prop is None:
        box.label(text='Select a mesh, then press +', icon='INFO')
        return
    column = box.column()
    column.prop(prop, 'holder')
    if prop.holder:
        column.prop(prop, 'holder_model', text='Model', placeholder='Same name as the armature')
        column.prop(prop, 'attachment')
    column.prop(prop, 'rig')
    if prop.rig == 'RESPAWN':
        column.prop(prop, 'respawn_rig', text='', placeholder='Closest rig', icon='ARMATURE_DATA')
    row = box.row()
    row.template_list('RESOURCE_UL_prop_bones', '', prop, 'bones', prop, 'selected_bone', rows=3)
    column = row.column(align=True)
    column.operator('resource.pick_prop_bones', text='', icon='EYEDROPPER')
    column.operator('resource.remove_prop_bone', text='', icon='REMOVE')


CLASSES = (PropBone, PropMesh, Prop, PropSettings, RESOURCE_OT_add_prop, RESOURCE_OT_remove_prop, RESOURCE_OT_remove_prop_bone,
           RESOURCE_OT_pick_prop_bones, RESOURCE_UL_props, RESOURCE_UL_prop_bones)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.Scene.resource_props = PointerProperty(type=PropSettings)


def unregister():
    del bpy.types.Scene.resource_props
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
