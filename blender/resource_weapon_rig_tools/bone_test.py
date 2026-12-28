# SPDX-License-Identifier: GPL-3.0-or-later
"""Test Bone Orientation: which way every bone of an armature points and rolls, against the real skeletons in the
installed game. Where the bones are doesn't count: a skeleton may have its joints anywhere.

The game's skeleton is turned onto the armature first, so it doesn't matter which way the armature faces, or
that Blender's bone axes are named differently from the game's: the export handles both. What is left are bones that
are really turned. Bones below a turned bone that are off by the same turn count as 1 fix with it.
"""
import math
import os
from collections import namedtuple

import bpy
import numpy as np
from bpy.props import BoolProperty, CollectionProperty, EnumProperty, FloatVectorProperty, IntProperty, PointerProperty, StringProperty
from mathutils import Matrix

from .pose import STEPS
from .rig_export import ExportError, axis_turns, moved_by, rest_heads, rig_titles, saved_tool, some
from .smd_fix import game_rig_list
from .weapon import wrapped_label

TOLERANCE = 0.5     # degrees. Blender keeps a direction and a roll, which alone can be 0.4 off for a bone along -Y

# top bone, all bones of the fix, degrees, and the turn in the armature's space that puts them right
Fix = namedtuple('Fix', 'name bones angle turn')
Result = namedtuple('Result', 'rigs compared fixes unknown')


def angles(cosines):
    return np.degrees(np.arccos(np.clip(cosines, -1, 1)))


def facing(places, heads):
    """The turn that brings 2 sets of joints closest together. Only tells which way a skeleton stands."""
    first, _, last = np.linalg.svd((heads - heads.mean(0)).T @ (places - places.mean(0)))
    return first @ np.diag([1, 1, np.sign(np.linalg.det(first @ last)) or 1]) @ last


def lay_over(game, own):
    """How every bone should be turned: the game's bones, turned as 1 piece onto the armature's.

    The candidates are every way to match 1 bone exactly. The smallest total error wins, and errors count by their
    square root: a way that is exactly right for part of the bones beats 1 that is a little wrong for all of them.
    When no 2 bones agree on a way, the bones say nothing about it and the way the skeleton stands decides."""
    best, stands = None, facing(game[:, :3, 3], own[:, :3, 3])
    for turn in axis_turns():
        axes = game[:, :3, :3] @ np.array(turn)
        ways = own[:, :3, :3] @ axes.transpose(0, 2, 1)         # per bone: the whole turn that puts it right
        off = angles((np.einsum('aij,bij->ab', ways, ways) - 1) / 2)
        errors = np.sqrt(off).sum(axis=1)
        at = errors.argmin()
        found = (off[at] <= TOLERANCE).sum() < 2, float(errors[at]), ways[at]
        if found[0]:
            found = True, float(np.sqrt(angles((np.einsum('ij,bij->b', stands, ways) - 1) / 2)).sum()), stands
        if best is None or found[0] < best[0] or found[0] == best[0] and found[1] < best[1] - 1e-3:
            best = *found, axes
    return best[2] @ best[3]


def between(first, second):
    """Degrees between 2 turns."""
    angle = math.degrees(first.to_quaternion().rotation_difference(second.to_quaternion()).angle)
    return min(angle, 360 - angle)


def before_t_pose(rig, rest, world):
    """{bone: what turns it back from this add-on's own T-pose}. world: how the armature is turned in the scene."""
    back = {name: Matrix.Identity(3) for name in rest}
    for top, axis, degrees in reversed(STEPS):
        numbers = {at for at, bone in enumerate(rig.bones) if bone.name.lower() == top}
        for at, bone in enumerate(rig.bones):
            if bone.parent in numbers:
                numbers.add(at)
        undo = world.inverted() @ Matrix.Rotation(math.radians(-degrees), 3, axis) @ world
        # The elbow goes first, the shoulder then takes the whole arm along.
        for name in {rig.bones[at].name.lower() for at in numbers} & back.keys():
            back[name] = undo @ back[name]
    return back


def compare(rig, world, rest, t_pose=None):
    """(fixes, {bone: degrees}) of an armature against 1 rig. t_pose: how the armature is turned in the scene, to
    compare it as it was before this add-on's T-pose."""
    back = before_t_pose(rig, rest, t_pose) if t_pose else None
    shared = [at for at, bone in enumerate(rig.bones) if bone.name.lower() in rest]
    own = {at: rest[rig.bones[at].name.lower()].copy() for at in shared}
    if back:
        for at, matrix in own.items():
            own[at] = Matrix.LocRotScale(matrix.translation, back[rig.bones[at].name.lower()] @ matrix.to_3x3(), None)
    right = lay_over(world[shared], np.array([own[at] for at in shared], dtype=float))
    turns, tops, fixes, off = {}, {}, {}, {}
    for at, matrix in zip(shared, right):
        turns[at] = turn = Matrix(matrix.tolist()) @ own[at].to_3x3().inverted()
        name = rig.bones[at].name.lower()
        off[name] = angle = between(turn, Matrix.Identity(3))
        if angle <= TOLERANCE:
            continue
        above = rig.bones[at].parent
        while above >= 0 and above not in turns:
            above = rig.bones[above].parent
        if above in tops and between(turn, turns[above]) <= TOLERANCE:
            tops[at] = tops[above]
            fixes[tops[at]].bones.append(name)
            continue
        tops[at] = at
        if back:            # the advice is for the armature as it is now, in its T-pose
            turn = back[name].inverted() @ turn @ back[name]
        fixes[at] = Fix(name, [name], angle, turn)
    return list(fixes.values()), off


def candidates(rest, rigs, titles, wanted):
    """[(title, rig, rest matrices)] of the rigs that share their names with the armature, each orientation once."""
    if wanted and wanted not in titles.values():
        raise ExportError(f'The game has no rig called {wanted}')
    found = {}
    for path, rig in rigs:
        names = [bone.name.lower() for bone in rig.bones]
        shared = [at for at, name in enumerate(names) if name in rest]
        # 1 bone alone can't be turned the wrong way: there is nothing to compare it with.
        if len(shared) < 2 or (titles[path] != wanted if wanted else len(shared) * 2 < len(names)):
            continue
        world = np.array(rest_heads(rig.bones), dtype=float)
        key = tuple(names[at] for at in shared), np.round(world[shared][:, :3, :3], 3).tobytes()
        if key not in found or len(names) < len(found[key][1].bones):
            found[key] = titles[path], rig, world
    if found:
        return list(found.values())
    if wanted:
        raise ExportError(f"This armature doesn't have the bones of {wanted}")
    raise ExportError('No rig in the game has bones with these names. A skeleton of your own can have any orientation. '
                      "If it is meant to be one of Respawn's, give the bones the names of the game")


def test(rest, rigs, wanted='', t_pose=None):
    """rest: {bone name in small letters: rest matrix}. rigs: [(path, rig)] of the game."""
    titles = {path: title for title, path in rig_titles([path for path, _ in rigs]).items()}
    # The rig that agrees with most of the armature is the one to match. Bones it doesn't have, such as those of a
    # weapon in the hands, are then compared with the rig that they agree with best.
    left, used, fixes = set(rest), [], []
    found = [(title, len(rig.bones), *compare(rig, world, rest, t_pose)) for title, rig, world in candidates(rest, rigs, titles, wanted)]
    # Tags such as muzzle_flash differ per weapon, with the same body around them. A bone is right when any rig that
    # agrees with most of the armature has it turned that way.
    alike = {name for _, _, _, off in found if sum(angle <= TOLERANCE for angle in off.values()) * 2 > len(rest)
             for name, angle in off.items() if angle <= TOLERANCE}

    def right(entry):
        names = left & entry[3].keys()
        good = sum(entry[3][name] <= TOLERANCE for name in names)
        if used:
            return good / len(names), good, -entry[1]
        # A bone that the rig doesn't have speaks against it like one that has to be fixed.
        return good - sum(fix.name in left for fix in entry[2]) - len(left - names), len(names), -entry[1]
    while found:
        entry = max(found, key=right)
        names = left & entry[3].keys()
        # The same names on another object. The first rig is the match by itself.
        if used and sum(entry[3][name] <= TOLERANCE for name in names) * 2 <= len(names):
            break
        for fix in entry[2]:
            bones = [name for name in fix.bones if name in left and name not in alike]
            if bones:
                fixes.append(fix._replace(name=bones[0], bones=bones))
        used.append(entry[0])
        left -= names
        found = [entry for entry in found if len(left & entry[3].keys()) > 1]
    fixes.sort(key=lambda fix: -fix.angle)
    return Result(used, len(rest) - len(left), fixes, sorted(left))


def number(value, digits=2):
    text = f'{value:.{digits}f}'.rstrip('0').rstrip('.')
    return '0' if text in ('-0', '') else text


def along(values, digits, sign=''):
    return ', then '.join(f'{axis} {number(value, digits)}{sign}' for axis, value in zip('XYZ', values)
                          if number(value, digits) != '0')


def point(place):
    return ', '.join(f'{axis} {number(value, 3)}' for axis, value in zip('XYZ', place))


def tail_and_roll(bone, turn):
    """The bone turned around its head."""
    right = turn @ bone.matrix_local.to_3x3()
    direction, roll = bpy.types.Bone.AxisRollFromMatrix(right, axis=right.col[1])
    return bone.head_local + direction.normalized() * bone.length, roll


def explain(fix, bone):
    """(what is wrong, [(step, what to do)]) in plain words."""
    own, more = bone.matrix_local.to_3x3(), len(fix.bones) - 1
    only_roll = math.degrees(own.col[1].angle((fix.turn @ own).col[1])) <= TOLERANCE
    todo, (tail, roll) = [], tail_and_roll(bone, fix.turn)
    if more or not only_roll:
        todo.append(('Rotate', along([math.degrees(value) for value in fix.turn.to_euler('XYZ')], 2, '°')))
    todo.append(('Roll', f'{number(math.degrees(roll))}°'))
    if not only_roll:
        todo.append(('Tail', point(tail)))
    text = f'{bone.name} is turned {number(fix.angle)}°' + (' around its own length' if only_roll else '')
    if more:
        text += f', and {more} bone{"s" if more > 1 else ""} below it the same way'
    return text, todo


def wrong_bones(result):
    return sum(len(fix.bones) for fix in result.fixes)


def run(context, settings):
    arm = context.view_layer.objects.active
    if arm.mode == 'EDIT':
        arm.update_from_editmode()
    moved = moved_by(arm)
    if moved:
        raise ExportError(f'{arm.name} is the control rig. Select {moved[0].name}, the armature it moves')
    rest = {bone.name.lower(): bone.matrix_local.copy() for bone in arm.data.bones}
    names = {bone.name.lower(): bone.name for bone in arm.data.bones}
    rigs, t_pose = game_rig_list(saved_tool()), False
    result = test(rest, rigs, settings.rig)
    if {name for fix in result.fixes for name in fix.bones} & {top for top, _, _ in STEPS}:
        # The arms are off. When undoing this add-on's T-pose puts them right, they were turned on purpose.
        before = test(rest, rigs, settings.rig, arm.matrix_world.to_quaternion().to_matrix())
        if wrong_bones(before) < wrong_bones(result):
            result, t_pose = before, True
    settings.fixes.clear()
    for fix in result.fixes:
        bone, item = arm.data.bones[names[fix.name]], settings.fixes.add()
        item.name, (item.wrong, todo) = bone.name, explain(fix, bone)
        item.off = f'{number(fix.angle, 1)}°'
        for name in fix.bones:
            item.bones.add().name = names[name]
        for step, text in todo:
            line = item.steps.add()
            line.name, line.text = step, text
        item.turn = [value for row in fix.turn for value in row]
    settings.selected = 0
    wrong = wrong_bones(result)
    lines = [f'{result.compared - wrong} of {result.compared} bones are turned like in the game' if wrong
             else f'All {result.compared} bones are turned like in the game', f'Compared with {some(result.rigs)}']
    if result.unknown:
        lines.append(f'Not in the game, so not compared: {some([names[name] for name in result.unknown])}')
    if t_pose:
        lines.append("The T-pose from Convert A-Pose to T-Pose doesn't count as wrong")
    return lines, bool(wrong)


class BoneName(bpy.types.PropertyGroup):
    pass


class FixStep(bpy.types.PropertyGroup):
    text: StringProperty()


class BoneFix(bpy.types.PropertyGroup):
    wrong: StringProperty()
    off: StringProperty()
    bones: CollectionProperty(type=BoneName)
    steps: CollectionProperty(type=FixStep)
    turn: FloatVectorProperty(size=9)


def rig_names(_settings, _context, typed):
    try:
        rigs = game_rig_list(saved_tool())
    except (ExportError, OSError):
        return []
    return [title for title in sorted(rig_titles([path for path, _ in rigs])) if typed.lower() in title.lower()]


class BoneTestSettings(bpy.types.PropertyGroup):
    rig: StringProperty(name='Rig', search=rig_names, search_options={'SUGGESTION'},
                        description='The game rig that the bones should be turned like. Empty uses the closest one')
    armature: PointerProperty(type=bpy.types.Object)
    fixes: CollectionProperty(type=BoneFix)
    selected: IntProperty(name='Bone')
    message: StringProperty()
    state: EnumProperty(items=(('NONE', '', ''), ('OK', '', ''), ('WRONG', '', ''), ('ERROR', '', '')))


class RESOURCE_OT_test_bones(bpy.types.Operator):
    bl_idname = 'resource.test_bones'
    bl_label = 'Test Bone Orientation'
    bl_description = "Compare how every bone of the selected armature is turned with the real skeleton in the game. Changes nothing"
    bl_options = {'REGISTER'}

    @classmethod
    def poll(cls, context):
        active = context.view_layer.objects.active
        return active is not None and active.type == 'ARMATURE'

    def execute(self, context):
        settings = context.scene.resource_bone_test
        settings.armature = context.view_layer.objects.active
        context.window.cursor_set('WAIT') if context.window else None
        try:
            lines, wrong = run(context, settings)
            settings.message, settings.state = '\n'.join(lines), 'WRONG' if wrong else 'OK'
        except (ExportError, OSError) as error:
            settings.fixes.clear()
            settings.message, settings.state = str(error), 'ERROR'
            self.report({'ERROR'}, settings.message)
            return {'CANCELLED'}
        finally:
            context.window.cursor_set('DEFAULT') if context.window else None
        self.report({'WARNING' if wrong else 'INFO'}, lines[0])
        return {'FINISHED'}


def tested(context):
    settings = context.scene.resource_bone_test
    active = context.view_layer.objects.active
    return active is not None and active == settings.armature and 0 <= settings.selected < len(settings.fixes)


class RESOURCE_OT_select_bones(bpy.types.Operator):
    bl_idname = 'resource.select_bones'
    bl_label = 'Select in Edit Mode'
    bl_description = 'Select what has to be turned, and set the pivot and axes that the steps are for'
    bl_options = {'REGISTER', 'UNDO'}

    poll = classmethod(lambda cls, context: tested(context))

    def execute(self, context):
        settings, arm = context.scene.resource_bone_test, context.view_layer.objects.active
        fix = settings.fixes[settings.selected]
        bpy.ops.object.mode_set(mode='EDIT')
        names = {bone.name for bone in fix.bones}
        for bone in arm.data.edit_bones:
            bone.select = bone.select_head = bone.select_tail = bone.name in names
        arm.data.edit_bones.active = arm.data.edit_bones.get(fix.name)
        # The steps are along the armature's own axes, every bone around its own head.
        context.scene.tool_settings.transform_pivot_point = 'INDIVIDUAL_ORIGINS'
        context.scene.transform_orientation_slots[0].type = 'LOCAL'
        return {'FINISHED'}


class RESOURCE_OT_fix_bones(bpy.types.Operator):
    bl_idname = 'resource.fix_bones'
    bl_label = 'Fix This Bone'
    bl_description = 'Turn the bones in this line like in the game. Every bone stays where it is'
    bl_options = {'REGISTER', 'UNDO'}

    everything: BoolProperty(options={'HIDDEN', 'SKIP_SAVE'})

    @classmethod
    def description(cls, _context, properties):
        return 'Turn every bone in the list like in the game. Every bone stays where it is' if properties.everything else cls.bl_description

    poll = classmethod(lambda cls, context: tested(context))

    def execute(self, context):
        settings, arm = context.scene.resource_bone_test, context.view_layer.objects.active
        numbers = range(len(settings.fixes)) if self.everything else [settings.selected]
        turns = {}
        for at in numbers:
            values = settings.fixes[at].turn
            turn = Matrix([values[row * 3:row * 3 + 3] for row in range(3)])
            turns.update((bone.name, turn) for bone in settings.fixes[at].bones)
        mode = arm.mode
        bpy.ops.object.mode_set(mode='OBJECT')
        # From the rest pose at this moment, which is the tested one unless the bones were changed since.
        places = {name: tail_and_roll(arm.data.bones[name], turn) for name, turn in turns.items() if name in arm.data.bones}
        bpy.ops.object.mode_set(mode='EDIT')
        bones = arm.data.edit_bones
        # A connected bone would be dragged along by its parent's tail.
        for bone in bones:
            if bone.use_connect and bone.parent.name in places and (places[bone.parent.name][0] - bone.parent.tail).length > 1e-4:
                bone.use_connect = False
        for name, (tail, roll) in places.items():
            bones[name].tail, bones[name].roll = tail, roll
        bpy.ops.object.mode_set(mode=mode)
        for at in reversed(numbers):
            settings.fixes.remove(at)
        settings.selected = max(0, min(settings.selected, len(settings.fixes) - 1))
        settings.message = f'{len(places)} bone{"s" if len(places) != 1 else ""} fixed. Test again to check'
        settings.state = 'WRONG' if settings.fixes else 'OK'
        return {'FINISHED'}


class RESOURCE_UL_bones(bpy.types.UIList):
    bl_idname = 'RESOURCE_UL_bones'

    def draw_item(self, _context, layout, _data, item, _icon, _active, _property):
        row = layout.split(factor=0.7)
        row.label(text=item.name + (f' + {len(item.bones) - 1}' if len(item.bones) > 1 else ''), icon='BONE_DATA')
        side = row.row()
        side.alignment = 'RIGHT'
        side.label(text=item.off)


class RESOURCE_PT_bone_test(bpy.types.Panel):
    bl_idname = 'RESOURCE_PT_bone_test_section'
    bl_label = 'Bone Orientation'
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = 'ReSource'
    bl_order = 4
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        layout, settings = self.layout, context.scene.resource_bone_test
        active = context.view_layer.objects.active
        if not os.path.isfile(saved_tool()):
            column = layout.column(align=True)
            column.label(text='ReSource Universal Tool')
            column.prop(context.window_manager, 'resource_universal_path', text='')
        if active is None or active.type != 'ARMATURE':
            layout.label(text='Select an armature', icon='INFO')
            return
        layout.label(text=active.name, icon='ARMATURE_DATA')
        layout.prop(settings, 'rig', text='', placeholder='Closest rig', icon='ARMATURE_DATA')
        layout.operator('resource.test_bones', icon='VIEWZOOM')
        if settings.state == 'NONE' or settings.armature != active:
            return
        box = layout.box().column(align=True)
        box.alert = settings.state == 'ERROR'
        title, icon = {'OK': ('Correct', 'CHECKMARK'), 'WRONG': ('Some bones are wrong', 'ERROR'),
                       'ERROR': ('Not tested', 'ERROR')}[settings.state]
        box.label(text=title, icon=icon)
        for line in settings.message.splitlines():
            wrapped_label(box, context, line, inset=16)
        if tested(context):
            self.fix_part(layout, context, settings)

    def fix_part(self, layout, context, settings):
        layout.template_list('RESOURCE_UL_bones', '', settings, 'fixes', settings, 'selected', rows=4)
        fix = settings.fixes[settings.selected]
        column = layout.column(align=True)
        wrapped_label(column, context, fix.wrong)
        if len(fix.bones) > 1:
            wrapped_label(column, context, 'If the mesh is in this pose too, such as a T-pose, leave it: the export handles it')
        layout.operator('resource.select_bones', icon='RESTRICT_SELECT_OFF')
        column = layout.column(align=True)
        for step in fix.steps:
            row = column.split(factor=0.22)
            row.label(text=step.name)
            wrapped_label(row.column(align=True), context, step.text, inset=70)
        if len(fix.bones) > 1:
            wrapped_label(column, context, f'Roll and Tail are for {fix.name}. The bones below it each need their own Roll, which Fix does for you')
        column = layout.column()
        column.operator('resource.fix_bones', text='Fix These Bones' if len(fix.bones) > 1 else 'Fix This Bone', icon='CHECKMARK')
        if len(settings.fixes) > 1:
            column.operator('resource.fix_bones', text='Fix All').everything = True
        wrapped_label(layout.column(align=True), context, 'Fix bones before you animate: a new rest pose changes animations already made on this armature')


CLASSES = (BoneName, FixStep, BoneFix, BoneTestSettings, RESOURCE_OT_test_bones, RESOURCE_OT_select_bones, RESOURCE_OT_fix_bones,
           RESOURCE_UL_bones, RESOURCE_PT_bone_test)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.Scene.resource_bone_test = PointerProperty(type=BoneTestSettings)


def unregister():
    del bpy.types.Scene.resource_bone_test
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
