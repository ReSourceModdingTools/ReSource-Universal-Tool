# SPDX-License-Identifier: GPL-3.0-or-later
"""Fix SMD: finished animation SMDs get exactly the bones, order and hierarchy of 1 rig in the game.

Works on the text files alone. Lines of bones the rig does not have are removed. A line is relative to the
bone's parent, so where the parent is another one the line is calculated again and the pose stays the same.
"""
import os
from collections import namedtuple

import bpy
from bpy.props import CollectionProperty, StringProperty
from bpy_extras.io_utils import ImportHelper
from mathutils import Euler, Matrix, Vector

from . import game_rigs
from .rig_export import SOURCE_AXES, ExportError, read_known, rig_titles, saved_tool, signature, some

SAME_LENGTH = 0.05      # game units
ENDING = '_respawn'

Smd = namedtuple('Smd', 'bones frames')     # {number: (name, parent number)}, per frame {number: 6 values as text}


def read_smd(path):
    bones, frames, part, name = {}, [], '', os.path.basename(path)
    with open(path, encoding='utf-8', errors='replace') as stream:
        for count, line in enumerate(stream, 1):
            line = line.strip()
            if not line or line.startswith(('//', '#', ';')):
                continue
            if part == '':
                word = line.split()[0].lower()
                if word == 'triangles':
                    raise ExportError(f'{name} is a model, not an animation')
                part = '' if word == 'version' else word
            elif line.lower() == 'end':
                part = ''
            elif part in ('nodes', 'skeleton'):
                try:
                    if part == 'nodes':
                        number, rest = line.split(None, 1)
                        title, parent = rest.rsplit(None, 1)
                        bones[int(number)] = title.strip('"'), int(parent)
                    elif line.lower().startswith('time'):
                        # A bone without a line keeps its last pose.
                        frames.append(dict(frames[-1]) if frames else {})
                    else:
                        number, *values = line.split()
                        if len(values) != 6 or int(number) not in bones:
                            raise ValueError
                        frames[-1][int(number)] = tuple(values)
                except (ValueError, IndexError):
                    raise ExportError(f'{name} is damaged at line {count}') from None
    if not bones or not frames:
        raise ExportError(f'{name} has no animation')
    lost = [title for number, (title, _) in bones.items() if number not in frames[0]]
    if lost:
        raise ExportError(f'{name} has no pose for {some(lost)}')
    return Smd(bones, frames)


def order(bones, name):
    """Bone numbers with every parent before its children."""
    done, result = {-1}, []
    while len(result) < len(bones):
        ready = [number for number, (_, parent) in bones.items() if number not in done and parent in done]
        if not ready:
            raise ExportError(f'{name} has bones without an existing parent')
        result += ready
        done.update(ready)
    return result


def matrix(values):
    x, y, z, *turn = map(float, values)
    return Matrix.Translation((x, y, z)) @ Euler(turn, 'XYZ').to_matrix().to_4x4()


def world_of(smd, frame, sequence):
    world = {-1: Matrix()}
    for number in sequence:
        world[number] = world[smd.bones[number][1]] @ matrix(frame[number])
    return world


def closest(smd, rigs, name):
    """(path, rig) of the rigs with this file's bones, the best first.

    The distance between a bone and its parent in the rig tells rigs with the same names apart. The parents in
    the file itself don't matter: they are often cleared to bake an animation."""
    world, fits = world_of(smd, smd.frames[0], order(smd.bones, name)), []
    place = {title.lower(): world[number].translation for number, (title, _) in smd.bones.items()}
    for path, rig in rigs:
        found = [place.get(bone.name.lower()) for bone in rig.bones]
        shared = sum(position is not None for position in found)
        if shared * 2 < len(rig.bones):
            continue
        same = other = 0
        for bone, position in zip(rig.bones, found):
            above = found[bone.parent] if bone.parent >= 0 else None
            if position is None or above is None:
                continue
            if abs((position - above).length - bone.local.translation.length) < SAME_LENGTH:
                same += 1
            else:
                other += 1
        if same > other:
            # Bones that would be removed or added, then the joints in place.
            changed = len(place) + len(rig.bones) - 2 * shared
            fits.append(((changed, other - same, path), path, rig))
    return [(path, rig) for _, path, rig in sorted(fits, key=lambda fit: fit[0])]


def fix(smd, rig, name):
    """The text of the fixed file, the bones that were removed and the bones that were missing."""
    index = {title.lower(): number for number, (title, _) in smd.bones.items()}
    if len(index) != len(smd.bones):
        raise ExportError(f'{name} has 2 bones with the same name')
    numbers = [index.get(bone.name.lower()) for bone in rig.bones]
    kept = []       # whether the line can stay as it is
    for bone, number in zip(rig.bones, numbers):
        parent = numbers[bone.parent] if bone.parent >= 0 else -1
        kept.append(number is not None and parent == smd.bones[number][1])
    # A bone the file lacks stays where the game's rig has it.
    rest = [SOURCE_AXES @ bone.local @ SOURCE_AXES.inverted() for bone in rig.bones]
    sequence, whole = order(smd.bones, name), all(kept)
    lines = ['version 1', 'nodes', *(f'{at} "{bone.name}" {bone.parent}' for at, bone in enumerate(rig.bones)), 'end', 'skeleton']
    for time, frame in enumerate(smd.frames):
        lines.append(f'time {time}')
        world, made = {} if whole else world_of(smd, frame, sequence), []
        for at, (bone, number) in enumerate(zip(rig.bones, numbers)):
            if not whole:
                above = made[bone.parent] if bone.parent >= 0 else Matrix()
                made.append(world[number] if number is not None else above @ rest[at])
            if kept[at]:
                values = frame[number]
            else:
                local = above.inverted() @ made[at]
                values = [f'{value:.7g}' for value in (*local.translation, *local.to_euler('XYZ'))]
            lines.append(f'{at} ' + ' '.join(values))
    names = {bone.name.lower() for bone in rig.bones}
    return ('\n'.join([*lines, 'end', '']), [title for title, _ in smd.bones.values() if title.lower() not in names],
            [bone.name for bone, number in zip(rig.bones, numbers) if number is None])


def game_rig_list(tool):
    if not os.path.isfile(tool):
        raise ExportError('Choose resource_universal.exe first')
    try:
        made = game_rigs.made_before()
        return [(path, rig) for path in game_rigs.find(tool)
                if (rig := read_known(path)) and signature(rig.bones) not in made]
    except game_rigs.GameError as error:
        raise ExportError(str(error)) from error


def fix_file(path, rigs, wanted=''):
    """Writes <name>_respawn.smd beside the file, which itself is not changed. Returns lines for the result box."""
    name, smd = os.path.basename(path), read_smd(path)
    fits = closest(smd, rigs, name)
    if wanted:
        source = rig_titles([path for path, _ in rigs]).get(wanted)
        rig = next((rig for path, rig in rigs if path == source), None)
        if rig is None:
            raise ExportError(f'The game has no rig called {wanted}')
        if not {bone.name.lower() for bone in rig.bones} & {title.lower() for title, _ in smd.bones.values()}:
            raise ExportError(f'{name} has none of the bones of {wanted}')
    elif fits:
        source, rig = fits[0]
    else:
        raise ExportError(f'No rig in the game matches {name}. Choose the rig yourself')
    text, removed, missing = fix(smd, rig, name)
    target = os.path.splitext(path)[0] + ENDING + '.smd'
    with open(target, 'w', encoding='utf-8', newline='\n') as stream:
        stream.write(text)
    title = wanted or os.path.splitext(os.path.basename(source))[0]
    lines = [f'{os.path.basename(target)}: {len(rig.bones)} bones, the same as {title}']
    if removed:
        lines.append(f'Removed: {some(removed)}')
    if missing:
        lines.append(f"Were missing, now in the rig's rest pose: {some(missing)}")
    return lines


OFFERED = {}


def offered_rigs(operator, _context, typed):
    path = operator.paths()[0] if operator.paths() else ''
    try:
        key = path, os.path.getmtime(path)
        if key not in OFFERED:
            rigs = game_rig_list(saved_tool())
            titles = {source: title for title, source in rig_titles([path for path, _ in rigs]).items()}
            OFFERED.clear()
            OFFERED[key] = [titles[source] for source, _ in closest(read_smd(path), rigs, os.path.basename(path))]
        return [title for title in OFFERED[key] if typed.lower() in title.lower()]
    except (ExportError, OSError):
        return []


class RESOURCE_OT_fix_smd(ImportHelper, bpy.types.Operator):
    bl_idname = 'resource.fix_smd'
    bl_label = 'Fix SMD'
    bl_description = ("Give finished animation SMDs exactly the bones of the game's rig. Saved beside the original, "
                      'which is not changed')
    bl_options = {'REGISTER'}

    filename_ext = '.smd'
    filter_glob: StringProperty(default='*.smd', options={'HIDDEN'})
    files: CollectionProperty(type=bpy.types.OperatorFileListElement, options={'HIDDEN', 'SKIP_SAVE'})
    directory: StringProperty(subtype='DIR_PATH', options={'HIDDEN', 'SKIP_SAVE'})
    rig: StringProperty(name='Rig', search=offered_rigs, search_options={'SUGGESTION'},
                        description='The game rig that the animations are for. Empty uses the closest one')

    def paths(self):
        names = [file.name for file in self.files if file.name]
        return [os.path.join(self.directory, name) for name in names] or [path for path in [self.filepath] if path]

    def draw(self, _context):
        column = self.layout.column()
        column.label(text='Rig')
        column.prop(self, 'rig', text='', placeholder='Closest rig', icon='ARMATURE_DATA')

    def execute(self, context):
        settings, lines, failed = context.scene.resource_game_export, [], False
        try:
            rigs = game_rig_list(saved_tool())
        except (ExportError, OSError) as error:
            rigs, failed = None, True
            lines.append(str(error))
        for path in self.paths() if rigs is not None else ():
            try:
                lines += fix_file(path, rigs, self.rig)
            except (ExportError, OSError) as error:
                lines.append(str(error))
                failed = True
        settings.message, settings.state = '\n'.join(lines), 'ERROR' if failed else 'OK'
        self.report({'ERROR' if failed else 'INFO'}, lines[0] if lines else 'No file chosen')
        return {'CANCELLED' if failed else 'FINISHED'}


def register():
    bpy.utils.register_class(RESOURCE_OT_fix_smd)


def unregister():
    bpy.utils.unregister_class(RESOURCE_OT_fix_smd)
