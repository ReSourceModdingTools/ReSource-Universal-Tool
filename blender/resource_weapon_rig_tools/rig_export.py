# SPDX-License-Identifier: GPL-3.0-or-later
"""Export Rig: the selected deformation armature as a Season 3 .rrig.

Every bone of the armature is exported. When the skeleton is built on Respawn's, Respawn's bones
take their rest pose and hierarchy from the rigs in the installed game (see game_rigs.py), whatever
was done to them in Blender (stood up, T-pose, unparented). Any other bone is stored relative to the
bone it follows. A skeleton of its own keeps its Blender rest pose and hierarchy. The finished file
is read back and checked before it is saved.
"""
import hashlib
import itertools
import json
import math
import os
import shutil
import struct
import subprocess
import tempfile
from collections import namedtuple

import bpy
from bpy.props import StringProperty
from bpy_extras.io_utils import ExportHelper
from mathutils import Matrix, Quaternion

from . import game_rigs

SETUP = os.path.join(os.path.dirname(__file__), 'rut.json')
POSITION_TOLERANCE = 0.01           # game units (inches)
ANGLE_TOLERANCE = 0.1               # degrees
RIG_VERSION, BONE_SIZE = 54, 184
MOST_BONES = 256                    # the engine's own limit for 1 skeleton
# Animation files store Respawn's axes turned by -90 degrees about Z.
SOURCE_AXES = Matrix.Rotation(-math.pi / 2, 4, 'Z')

RigBone = namedtuple('RigBone', 'name parent local')
Rig = namedtuple('Rig', 'bones chains parameters')
# bones in file order, own bones as {name: followed bone}, moved joints, (path, rig) to append, rest pose in
# Blender, the axis turn from the game to Blender, whether the skeleton is built on Respawn's, bones left out, and
# for a prop where its origin is in the scene
Prepared = namedtuple('Prepared', 'bones own moved original rest turn built_on_game left_out space heirs',
                      defaults=((), None, {}))


class ExportError(Exception):
    pass


def read_rig(path):
    with open(path, 'rb') as stream:
        data = stream.read()

    def number(at):
        return struct.unpack_from('<i', data, at)[0]
    try:
        if data[:4] != b'IDST' or number(4) != RIG_VERSION or number(0x50) != len(data):
            raise ExportError(f'{os.path.basename(path)} is not a Season 3 .rrig')
        bones = []
        for index in range(number(0xa0)):
            at = number(0xa4) + index * BONE_SIZE
            name = data[at + number(at):data.index(b'\0', at + number(at))].decode('ascii')
            x, y, z, w = struct.unpack_from('<4f', data, at + 44)
            local = Quaternion((w, x, y, z)).to_matrix().to_4x4()
            local.translation = struct.unpack_from('<3f', data, at + 32)
            bones.append(RigBone(name, number(at + 4), local))
        return Rig(bones, number(0x124), number(0x134))
    except (struct.error, ValueError) as error:
        raise ExportError(f'{os.path.basename(path)} is damaged: {error}') from error


def axis_turns():
    """The 24 ways to line up 3 axes with 3 axes."""
    for order in itertools.permutations(range(3)):
        for signs in itertools.product((1, -1), repeat=3):
            turn = Matrix([[signs[row] if order[row] == column else 0 for column in range(3)] for row in range(3)])
            if turn.determinant() > 0:
                yield turn


def placed(arm, own):
    """Rest matrix of every Blender bone. An armature of its own also keeps the object's rotation and size.

    Where the armature stands in the scene is left out: its origin is the origin in the game."""
    if not own:
        return {bone.name.lower(): bone.matrix_local.copy() for bone in arm.data.bones}
    rest, turned = {}, arm.matrix_world.to_3x3().to_4x4()
    for bone in arm.data.bones:
        world = turned @ bone.matrix_local
        rest[bone.name.lower()] = Matrix.LocRotScale(world.translation, world.to_quaternion(), None)
    return rest


def shared_joints(rig, rest):
    """(name, transform in the game, transform in Blender) of every joint both skeletons have."""
    joints = []
    for bone in rig.bones:
        parent = rest.get(rig.bones[bone.parent].name.lower()) if bone.parent >= 0 else None
        own = rest.get(bone.name.lower())
        if own and parent:
            joints.append((bone.name, bone.local, parent.inverted() @ own))
    return joints


def turn_between(first, second):
    return first.to_3x3().to_quaternion().rotation_difference(second.to_3x3().to_quaternion()).angle


def match(rig, rest, turns):
    """(joints in place, axis turn, joints that moved) or None when the skeleton is not built on this rig."""
    joints = shared_joints(rig, rest)
    if not joints:
        return None
    ranked = []
    for turn in turns:
        moved = [name for name, game, own in joints
                 if (turn @ game.translation - own.translation).length > POSITION_TOLERANCE]
        if len(moved) * 2 <= len(joints):
            wide = turn.to_4x4()
            angles = sum(turn_between(wide @ game @ wide.inverted(), own) for _, game, own in joints)
            ranked.append((len(moved), angles, turn, moved))
    if not ranked:
        return None
    count, _, turn, moved = min(ranked, key=lambda entry: entry[:2])
    return len(joints) - count, turn, moved


def fitting(rigs, rest):
    """((joints in place, axis turn, joints that moved), path, rig) of every rig that fits, the closest first.

    A joint in another place counts against a rig as much as a joint in place counts for it. Otherwise a rig
    with more of the names, but other proportions, would win from the one the skeleton was really built on."""
    fits = [(found, path, rig) for path, rig in rigs if (found := match(rig, rest, axis_turns()))]
    return sorted(fits, key=lambda fit: (len(fit[0][2]) - fit[0][0], len(fit[2].bones), -fit[2].chains,
                                         -fit[2].parameters, fit[1]))


def respawn_bones(rigs, rest):
    """(name: (parent, transform), axis turn, moved joints, rig to append) from every rig that fits."""
    fits = fitting(rigs, rest)
    if not fits:
        return {}, None, [], None
    turn = fits[0][0][1]
    # The closest rig comes along whole, also the bones that are missing in Blender. IK chains and pose
    # parameters are its own when it has every Respawn bone of the skeleton, otherwise they come from the
    # richest rig that fits in the result. The bones of that rig go first, because the same bone can be
    # turned by a fraction of a degree in another rig.
    closest = fits[0]
    complete = rest.keys() | {bone.name.lower() for bone in closest[2].bones}
    named = {bone.name.lower() for _, rig in rigs for bone in rig.bones} & rest.keys()
    alone = named <= {bone.name.lower() for bone in closest[2].bones}
    source = closest if alone else min(
        (fit for fit in fits if (found := match(fit[2], rest, [turn])) and set(found[2]) <= set(closest[0][2])
         and all(bone.name.lower() in complete for bone in fit[2].bones)),
        key=lambda fit: (-fit[2].chains, -fit[2].parameters, -len(fit[2].bones), fit[1]))
    fits.sort(key=lambda fit: (fit is not source, fit is not closest))
    bones, moved = {}, []
    for _, path, rig in fits:
        found = match(rig, rest, [turn])
        if not found:
            continue
        table = {bone.name.lower(): bone for bone in rig.bones}
        # A joint that is somewhere else in this rig only shares its name with the one in Blender.
        other = set() if rig is closest[2] else {name.lower() for name in found[2]}
        for name in [name for name in table if name in complete and name not in bones]:
            if other & {name, *(above.lower() for above in parents(rig, table[name]))} - bones.keys():
                continue
            # A parent that is missing in Blender comes along, or the bone would have nothing to hang from.
            while name not in bones:
                bone = table[name]
                parent = rig.bones[bone.parent].name.lower() if bone.parent >= 0 else ''
                bones[name] = (bone.name, parent, bone.local)
                if bone.name in found[2]:
                    moved.append(bone.name)
                if not parent:
                    break
                name = parent
    # Respawn's bone names alone do not make it Respawn's skeleton: most of those bones must be in place.
    if len(bones.keys() & rest.keys()) * 2 < len(named):
        return {}, None, [], None
    return bones, turn.to_4x4(), moved, source[1:]


def parents(rig, bone):
    """Names of every bone above this one."""
    while bone.parent >= 0:
        bone = rig.bones[bone.parent]
        yield bone.name


def controls(arm):
    """Bone name: (rig object, control bone name) from the bones' constraints."""
    result = {}
    for bone in arm.pose.bones:
        for constraint in bone.constraints:
            target, name = getattr(constraint, 'target', None), getattr(constraint, 'subtarget', '')
            if target and target != arm and target.type == 'ARMATURE' and name in target.data.bones:
                result[bone.name] = (target, name)
                break
    return result


def followed_bones(arm):
    """Bone name: the bone it follows. Its parent, or else the bone moved by the control above its own control."""
    driven, moves = controls(arm), {}
    for name, control in driven.items():
        moves.setdefault(control, name)
    result = {}
    for bone in arm.data.bones:
        result[bone.name] = bone.parent.name if bone.parent else ''
        if bone.parent or bone.name not in driven:
            continue
        target, name = driven[bone.name]
        for above in target.data.bones[name].parent_recursive:
            if (target, above.name) in moves:
                result[bone.name] = moves[target, above.name]
                break
    return result


def build(arm, rigs):
    """The rig of an armature as Prepared."""
    for bone in arm.data.bones:
        if not bone.name.isascii():
            raise ExportError(f'{bone.name}: the game only takes plain letters and numbers in bone names')
    names = [bone.name.lower() for bone in arm.data.bones]
    twice = next((name for name in names if names.count(name) > 1), None)
    if twice:
        raise ExportError(f'2 bones are called {twice}. The game does not see capital letters, rename 1 of them')
    game, turn, moved, original = respawn_bones(rigs, placed(arm, False))
    rest = placed(arm, not game)
    turn = turn or SOURCE_AXES
    follows = followed_bones(arm)
    root = next((name for name, _, _ in game.values() if not game[name.lower()][1]), '')
    waiting = dict(game)
    own = {}
    for bone in arm.data.bones:
        name = bone.name.lower()
        if name not in game:
            own[bone.name] = follows[bone.name] or root
    # Bones that follow each other in a circle have no first one: the circle opens at the root.
    for start in own:
        seen, name = set(), start
        while name in own and name not in seen:
            seen.add(name)
            name = own[name]
        if name in seen:
            own[name] = root
    for name, parent in own.items():
        matrix = rest[parent.lower()].inverted() @ rest[name.lower()] if parent.lower() in rest else rest[name.lower()]
        waiting[name.lower()] = (name, parent.lower(), turn.inverted() @ matrix @ turn)
    bones, index = [], {}
    while waiting:
        for name in [name for name, entry in waiting.items() if not entry[1] or entry[1] in index]:
            title, parent, local = waiting.pop(name)
            index[name] = len(bones)
            bones.append(RigBone(title, index[parent] if parent else -1, local))
    if len(bones) > MOST_BONES:
        raise ExportError(f'{len(bones)} bones. The game takes at most {MOST_BONES} in 1 rig')
    return Prepared(bones, own, moved, original or (None, None), rest, turn, bool(game))


def rig_titles(paths):
    """{title: path}: the rig's name and its pack, with the folder too when 2 rigs would look the same."""
    def title(path, whole):
        parts = os.path.splitext(path)[0].replace('\\', '/').split('/')
        pack = next((at for at, part in enumerate(parts) if part.lower().endswith('.rpak')), 0)
        return f"{'/'.join(parts[pack + 1:]) if whole else parts[-1]} ({parts[pack].rsplit('.', 1)[0]})"
    short = [title(path, False) for path in paths]
    return {title(path, True) if short.count(name) > 1 else name: path for name, path in zip(short, paths)}


FITTING = {}    # what the rig field offers for an armature, so that typing in it stays quick


def rigs_for(arm, tool):
    """Titles of the rigs an armature can be built on, the closest first."""
    rest = placed(arm, False)
    key = hash((tool, tuple((name, *(round(value, 3) for row in matrix for value in row)) for name, matrix in rest.items())))
    if key not in FITTING:
        rigs = [(path, rig) for path in game_rigs.find(tool) if (rig := read_known(path))]
        made = game_rigs.made_before()
        fits = fitting([(path, rig) for path, rig in rigs if signature(rig.bones) not in made], rest)
        FITTING.clear()
        FITTING[key] = list(rig_titles([path for _, path, _ in fits]))
    return FITTING[key]


def build_original(arm, rigs, wanted=''):
    """1 Respawn rig exactly as it is in the game: the wanted one or else the closest. An animation stores its bones
    by number, so its rig has to have the same bones in the same order, not 1 more and not 1 less."""
    rest = placed(arm, False)
    fits = fitting(rigs, rest)
    if wanted:
        path = rig_titles([path for _, path, _ in fits]).get(wanted)
        fits = [fit for fit in fits if fit[1] == path]
        if not fits:
            raise ExportError(f'{arm.name} does not fit on the rig {wanted}, or the game no longer has it. Choose another rig')
    if not fits or fits[0][0][0] * 2 < len(shared_joints(fits[0][2], rest)):
        raise ExportError(f"{arm.name} is not built on one of the rigs in the game, so it has no Respawn bones to keep")
    (_, turn, moved), path, rig = fits[0]
    named = {bone.name.lower() for bone in rig.bones}
    left_out = tuple(bone.name for bone in arm.data.bones if bone.name.lower() not in named)
    return Prepared(list(rig.bones), {}, moved, (path, rig), rest, turn.to_4x4(), True, left_out)


def write_source(path, bones):
    lines = ['version 1', 'nodes']
    lines += [f'{index} "{bone.name}" {bone.parent}' for index, bone in enumerate(bones)]
    lines += ['end', 'skeleton', 'time 0']
    for index, bone in enumerate(bones):
        local = SOURCE_AXES @ bone.local @ SOURCE_AXES.inverted()
        values = (*local.translation, *local.to_euler('XYZ'))
        lines.append(f'{index} ' + ' '.join(f'{value:.9g}' for value in values))
    with open(path, 'w', encoding='ascii', newline='\n') as stream:
        stream.write('\n'.join([*lines, 'end', '']))


def game_name(path):
    """animrig/... when the file is saved in a game folder layout, otherwise only the file name."""
    parts = os.path.splitext(path)[0].replace('\\', '/').split('/')
    folders = [part.lower() for part in parts]
    return '/'.join(parts[folders.index('animrig'):] if 'animrig' in folders else parts[-1:])


def compile_rig(tool, original, bones, name, folder):
    write_source(os.path.join(folder, 'skeleton.smd'), bones)
    if original:
        shutil.copyfile(original, os.path.join(folder, 'original.rrig'))
    source = os.path.join(folder, 'rig.qc')
    with open(source, 'w', encoding='utf-8', newline='\n') as stream:
        stream.write(f'$modelname "{name}.mdl"\n$rig "skeleton.smd"\n'
                     + ('$append "original.rrig"\n' if original else ''))
    output = os.path.join(folder, 'out')
    result = subprocess.run([tool, 'studio', 'compile-rig', '--out', output, source], capture_output=True,
                            text=True, errors='replace', creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    made = [os.path.join(root, file) for root, _, files in os.walk(output) for file in files if file.endswith('.rrig')]
    if result.returncode or len(made) != 1:
        lines = (result.stderr or result.stdout).strip().splitlines()
        raise ExportError('ReSource could not build the rig: ' + (lines[-1] if lines else 'no message'))
    return made[0]


def rest_heads(bones):
    world = []
    for bone in bones:
        world.append(world[bone.parent] @ bone.local if bone.parent >= 0 else bone.local)
    return world


def check(wanted, made, own, rest, chains, parameters):
    """Every problem in the finished file, in plain words."""
    problems = []
    if [bone.name for bone in made.bones] != [bone.name for bone in wanted]:
        return ['the bones are missing or in another order']
    for bone, result in zip(wanted, made.bones):
        if bone.parent != result.parent:
            problems.append(f'{bone.name} hangs from the wrong bone')
        distance = (bone.local.translation - result.local.translation).length
        if distance > POSITION_TOLERANCE:
            problems.append(f'{bone.name} is {distance:.2f} units off')
        angle = math.degrees(turn_between(bone.local, result.local))
        angle = min(angle, 360 - angle)
        if angle > ANGLE_TOLERANCE:
            problems.append(f'{bone.name} is turned by {angle:.1f} degrees')
    if made.chains != chains:
        problems.append(f'{chains} IK chains became {made.chains}, this ReSource version is too old')
    if made.parameters != parameters:
        problems.append(f'{parameters} pose parameters became {made.parameters}')
    # Straight from Blender's rest pose, independent of the conversion above.
    world = rest_heads(made.bones)
    index = {bone.name.lower(): position for position, bone in enumerate(made.bones)}
    for name, parent in own.items():
        if parent.lower() not in rest:
            continue
        shown = (rest[name.lower()].translation - rest[parent.lower()].translation).length
        stored = (world[index[name.lower()]].translation - world[index[parent.lower()]].translation).length
        if abs(shown - stored) > POSITION_TOLERANCE:
            problems.append(f'{name} is {stored:.2f} units from {parent}, Blender shows {shown:.2f}')
    return problems


def some(names):
    return ', '.join(names[:4]) + (f' and {len(names) - 4} more' if len(names) > 4 else '')


def moved_by(arm):
    """The deformation armatures that this control rig moves."""
    return [other for other in bpy.data.objects if other.type == 'ARMATURE' and other != arm
            and sum(control[0] == arm for control in controls(other).values()) * 2 > len(other.data.bones)]


def prepare(arm, tool, original_only=False, wanted=''):
    if arm.mode == 'EDIT':
        arm.update_from_editmode()
    if not os.path.isfile(tool):
        raise ExportError('Choose resource_universal.exe first')
    if not arm.data.bones:
        raise ExportError('This armature has no bones')
    moved = moved_by(arm)
    if moved:
        raise ExportError(f'{arm.name} is the control rig. Select {moved[0].name}, the armature it moves')
    try:
        rigs = [(path, rig) for path in game_rigs.find(tool) if (rig := read_known(path))]
        made = game_rigs.made_before()
    except game_rigs.GameError as error:
        raise ExportError(str(error)) from error
    rigs = [(path, rig) for path, rig in rigs if signature(rig.bones) not in made]
    return build_original(arm, rigs, wanted) if original_only else build(arm, rigs)


def verify(prepared, path):
    """The finished rig, or an error with everything that is wrong in it."""
    made, source = read_rig(path), prepared.original[1]
    problems = check(prepared.bones, made, prepared.own, prepared.rest,
                     source.chains if source else 0, source.parameters if source else 0)
    if problems:
        raise ExportError('The rig failed its check and was not saved: ' + '; '.join(problems[:4])
                          + (f' and {len(problems) - 4} more' if len(problems) > 4 else ''))
    if prepared.own or prepared.heirs:
        game_rigs.remember_made(signature(made.bones))
    return made


def summary(prepared):
    wanted, own = prepared.bones, prepared.own
    if not prepared.built_on_game:
        return f'{len(own)} bones, all yours'
    message = f"{len(wanted) - len(own)} of Respawn's bones, {len(own)} of yours"
    if own and len(own) <= 8:
        message += '. ' + ', '.join(f'{name} follows {parent}' for name, parent in own.items())
    missing = [bone.name for bone in wanted if bone.name.lower() not in prepared.rest]
    if missing:
        message += f". Added because Respawn's rig has them: {some(missing)}"
    if prepared.moved:
        message += f". Respawn's position was kept for {some(prepared.moved)}"
    if prepared.original[0]:
        message += f'. Built on {os.path.splitext(os.path.basename(prepared.original[0]))[0]}'
    if prepared.left_out:
        message += f'. Left out: {some(prepared.left_out)}'
    return message


def export_rig(arm, target, tool, remove=''):
    from . import bone_removal      # it uses this module
    prepared, removed = bone_removal.from_rig(prepare(arm, tool), remove)
    with tempfile.TemporaryDirectory(prefix='resource_rig_') as folder:
        made = compile_rig(tool, prepared.original[0], prepared.bones, game_name(target), folder)
        verify(prepared, made)
        shutil.copyfile(made, target)
    return '\n'.join(['Saved and checked: ' + summary(prepared), *removed])


def signature(bones):
    """The same for 2 rigs with the same bones in the same places."""
    text = '\n'.join(' '.join([bone.name.lower(), str(bone.parent), *(f'{value:.2f}' for value in bone.local.translation)])
                     for bone in bones)
    return hashlib.sha256(text.encode()).hexdigest()


def read_known(path):
    """None for a file in the game's packs that is not a readable Season 3 rig."""
    try:
        return read_rig(path)
    except ExportError:
        return None


def saved_tool():
    try:
        with open(SETUP, encoding='utf-8') as stream:
            chosen = json.load(stream)['resource_universal']
    except (OSError, ValueError, KeyError, TypeError):
        chosen = ''
    if os.path.isfile(chosen):
        return chosen
    # An add-on that is linked from ReSource's own folder finds the program there.
    home = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
    beside = [os.path.join(home, *place, 'resource_universal.exe') for place in ((), ('build',))]
    return next(filter(os.path.isfile, beside), chosen)


def get_tool(_settings):
    return saved_tool()


def set_tool(_settings, value):
    with open(SETUP, 'w', encoding='utf-8', newline='\n') as stream:
        json.dump({'resource_universal': bpy.path.abspath(value)}, stream)


class RESOURCE_OT_export_rig(ExportHelper, bpy.types.Operator):
    bl_idname = 'resource.export_rig'
    bl_label = 'Export Rig'
    bl_description = 'Save the selected armature as a rig for the game, after checking every bone'
    bl_options = {'REGISTER'}

    filename_ext = '.rrig'
    filter_glob: StringProperty(default='*.rrig', options={'HIDDEN'})

    @classmethod
    def poll(cls, context):
        return context.object is not None and context.object.type == 'ARMATURE'

    def execute(self, context):
        settings = context.scene.resource_game_export      # the result box of the Export section
        try:
            settings.message = export_rig(context.object, bpy.path.abspath(self.filepath), saved_tool(),
                                          settings.remove_bones)
            settings.state = 'OK'
        except (ExportError, OSError) as error:
            settings.message, settings.state = str(error), 'ERROR'
            self.report({'ERROR'}, settings.message)
            return {'CANCELLED'}
        self.report({'INFO'}, settings.message)
        return {'FINISHED'}


CLASSES = (RESOURCE_OT_export_rig,)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.WindowManager.resource_universal_path = StringProperty(
        name='ReSource Universal Tool', subtype='FILE_PATH', description='resource_universal.exe',
        get=get_tool, set=set_tool)


def unregister():
    del bpy.types.WindowManager.resource_universal_path
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
