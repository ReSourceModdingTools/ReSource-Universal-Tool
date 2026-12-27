# SPDX-License-Identifier: GPL-3.0-or-later
"""Run in Blender's Text Editor with the imported armature active.

Requires the original parent hierarchy and an unconstrained imported rig.
The currently displayed import/reference pose is the starting A-pose.
Converts bound meshes along with the armature, then unparents every bone
while preserving its armature-space rest matrix and length.
Use before adding ArmatureCustom constraints or motion. Ctrl-Z undoes it.
Static reference actions are baked and detached, retained with a fake user.
Shape keys, shared mesh data, bone-parented objects, and complex modifier
ordering are intentionally rejected before editing. Tested in Blender 5.0/5.3.
"""
import bpy
from math import radians
from mathutils import Matrix

STEPS = (
    ('def_l_shoulder', 'Y', -45),
    ('def_l_elbow', 'Z', 42),
    ('def_r_shoulder', 'Y', 45),
    ('def_r_elbow', 'Z', -42),
)
MARKER = 'respawn_a_to_t_rest_applied'


def check_animation(arm):
    """Permit constant reference transforms, including import-axis rotation."""
    animation = arm.animation_data
    if not animation:
        return
    if animation.drivers or any(t.strips for t in animation.nla_tracks):
        raise ValueError('Drivers or NLA strips need separate handling before conversion.')
    action = animation.action
    if not action:
        return
    allowed = set()
    for bone in arm.pose.bones:
        for channel, values in (
                ('location', (0, 0, 0)), ('rotation_euler', (0, 0, 0)),
                ('rotation_quaternion', (1, 0, 0, 0)),
                ('rotation_axis_angle', (0, 0, 1, 0)), ('scale', (1, 1, 1))):
            for index, value in enumerate(values):
                allowed.add((bone.path_from_id(channel), index))
    slot = animation.action_slot
    for layer in action.layers:
        for strip in layer.strips:
            if strip.type != 'KEYFRAME':
                raise ValueError('Unsupported action strip in ' + action.name)
            for bag in strip.channelbags:
                if slot is None or bag.slot_handle != slot.handle:
                    continue
                for curve in bag.fcurves:
                    values = [p.co.y for p in curve.keyframe_points]
                    values += [p.co.y for p in curve.sampled_points]
                    for point in curve.keyframe_points:
                        if point.interpolation == 'BEZIER':
                            # SMD imports can leave unused handles at zero.
                            # With one key and constant extrapolation they
                            # have no effect on the reference pose.
                            if len(curve.keyframe_points) > 1 or curve.extrapolation != 'CONSTANT':
                                values.extend((point.handle_left.y, point.handle_right.y))
                        elif point.interpolation not in {'CONSTANT', 'LINEAR'}:
                            raise ValueError('Unsupported key interpolation in ' + action.name)
                    if ((curve.data_path, curve.array_index) not in allowed or
                            curve.modifiers or
                            (values and max(values) - min(values) > 1e-6)):
                        raise ValueError(
                            f'Action "{action.name}" is not a static reference pose: '
                            f'{curve.data_path}[{curve.array_index}]. '
                            'Use a static reference import; the action was not changed.')


def check(arm):
    if not arm or arm.type != 'ARMATURE':
        raise ValueError('Select the imported armature, then run this script.')
    if arm.name == 'ArmatureCustom':
        raise ValueError('Select the imported skeleton, not ArmatureCustom.')
    if arm.mode not in {'OBJECT', 'POSE'}:
        raise ValueError('Exit Edit Mode before running this script.')
    if arm.get(MARKER):
        raise ValueError('Already converted. Undo the conversion to return to A-pose.')
    if arm.library or arm.data.library or arm.data.users != 1:
        raise ValueError('The armature must have local, single-user data.')
    if arm.data.pose_position != 'POSE':
        raise ValueError('Set the armature display to Pose Position first.')
    check_animation(arm)
    for name, _, _ in STEPS:
        if name not in arm.pose.bones:
            raise ValueError('Missing required bone: ' + name)
    for side in ('l', 'r'):
        shoulder = arm.pose.bones[f'def_{side}_shoulder']
        elbow = arm.pose.bones[f'def_{side}_elbow']
        if shoulder not in elbow.parent_recursive:
            raise ValueError('Original arm hierarchy required; elbow must descend from shoulder.')
    for bone in arm.pose.bones:
        if any(not c.mute and c.influence != 0 for c in bone.constraints):
            raise ValueError('Remove control constraints before conversion: ' + bone.name)
    # A world rotation cannot in general be represented by pose channels when
    # the armature object's world transform contains nonuniform scale/shear.
    axes = arm.matrix_world.to_3x3()
    lengths = [axes.col[i].length for i in range(3)]
    if min(lengths) < 1e-8 or max(lengths) - min(lengths) > max(lengths) * 1e-5:
        raise ValueError('Armature world scale must be uniform and nonzero.')
    if axes.determinant() <= 0 or any(abs(axes.col[i].normalized().dot(
            axes.col[j].normalized())) > 1e-5 for i in range(3) for j in range(i)):
        raise ValueError('Armature world transform must not contain shear or reflection.')
    meshes = []
    for obj in bpy.data.objects:
        if obj.parent == arm and obj.parent_type == 'BONE':
            raise ValueError('Bone-parented object needs separate handling: ' + obj.name)
        bound = [m for m in obj.modifiers if m.type == 'ARMATURE' and m.object == arm]
        if not bound:
            continue
        if obj.type != 'MESH' or len(bound) != 1:
            raise ValueError('Requires one target Armature modifier per mesh: ' + obj.name)
        mod = bound[0]
        if (obj.library or obj.data.library or obj.data.users != 1 or obj.data.shape_keys):
            raise ValueError('Mesh needs local, single-user data without shape keys: ' + obj.name)
        if mod != obj.modifiers[0] or not mod.show_viewport or not mod.show_render:
            raise ValueError('Target Armature modifier must be first and enabled: ' + obj.name)
        if mod.use_multi_modifier:
            raise ValueError('Multi Modifier is not supported: ' + obj.name)
        meshes.append((obj, mod.name))
    return meshes


def baked_coordinates(context, obj, modifier_name):
    """Bake only this skin deformation on a temporary copy, retaining topology."""
    temp = obj.copy()
    temp.data = obj.data.copy()
    context.scene.collection.objects.link(temp)
    mesh = temp.data
    try:
        temp.hide_viewport = False
        temp.hide_render = False
        temp.hide_set(False)
        for modifier in list(temp.modifiers):
            if modifier.name != modifier_name:
                temp.modifiers.remove(modifier)
        context.view_layer.update()
        evaluated = temp.evaluated_get(context.evaluated_depsgraph_get())
        if len(evaluated.data.vertices) != len(obj.data.vertices):
            raise ValueError('Unexpected vertex count change: ' + obj.name)
        return [v.co.copy() for v in evaluated.data.vertices]
    finally:
        bpy.data.objects.remove(temp, do_unlink=True)
        bpy.data.meshes.remove(mesh)


class OBJECT_OT_respawn_a_to_t_rest(bpy.types.Operator):
    bl_idname = 'object.respawn_a_to_t_rest'
    bl_label = 'Respawn A-Pose to T-Pose Rest Pose'
    bl_options = {'REGISTER', 'UNDO'}

    def execute(self, context):
        arm = context.view_layer.objects.active
        try:
            meshes = check(arm)
        except ValueError as error:
            self.report({'ERROR'}, str(error))
            return {'CANCELLED'}
        old_pose = {p.name: p.matrix_basis.copy() for p in arm.pose.bones}
        animation = arm.animation_data
        action = animation.action if animation else None
        slot = animation.action_slot if action else None
        # The current imported reference pose (including axis conversion)
        # must survive detaching the action and become part of the new rest pose.
        if action:
            animation.action = None
            for name, matrix in old_pose.items():
                arm.pose.bones[name].matrix_basis = matrix
            context.view_layer.update()
        # Prepare every mesh before committing changes to the original data.
        try:
            world = arm.matrix_world.copy()
            inverse = world.inverted()
            for name, axis, degrees in STEPS:
                context.view_layer.update()
                bone = arm.pose.bones[name]
                matrix = world @ bone.matrix
                pivot = matrix.translation.copy()
                rotation = (Matrix.Translation(pivot) @
                            Matrix.Rotation(radians(degrees), 4, axis) @
                            Matrix.Translation(-pivot))
                bone.matrix = inverse @ rotation @ matrix
                context.view_layer.update()
            baked = [(obj, baked_coordinates(context, obj, name)) for obj, name in meshes]
        except Exception as error:
            if action:
                animation.action = action
                animation.action_slot = slot
            for name, matrix in old_pose.items():
                arm.pose.bones[name].matrix_basis = matrix
            context.view_layer.update()
            self.report({'ERROR'}, 'Preparation failed; pose restored: ' + str(error))
            return {'CANCELLED'}

        # Isolate the operator to this armature, including from multi-object Pose Mode.
        selected = list(context.selected_objects)
        if context.object.mode != 'OBJECT':
            bpy.ops.object.mode_set(mode='OBJECT')
        for obj in context.selected_objects:
            obj.select_set(False)
        arm.select_set(True)
        context.view_layer.objects.active = arm
        bpy.ops.object.mode_set(mode='POSE')
        bpy.ops.pose.armature_apply(selected=False)
        for obj, coordinates in baked:
            for vertex, coordinate in zip(obj.data.vertices, coordinates):
                vertex.co = coordinate
            obj.data.update()
        # Edit bones store geometry in armature space. Cache the complete
        # rest transforms before disconnecting/unparenting, then restore them
        # explicitly so roll, orientation, position and length are preserved.
        bpy.ops.object.mode_set(mode='EDIT')
        rest = {b.name: (b.matrix.copy(), b.length) for b in arm.data.edit_bones}
        for bone in arm.data.edit_bones:
            bone.use_connect = False
            bone.parent = None
        for bone in arm.data.edit_bones:
            matrix, length = rest[bone.name]
            bone.matrix = matrix
            bone.length = length
        bpy.ops.object.mode_set(mode='OBJECT')
        arm[MARKER] = True
        if action:
            action.use_fake_user = True
            arm['respawn_original_reference_action'] = action.name
        context.view_layer.update()
        bpy.ops.object.mode_set(mode='OBJECT')
        for obj in selected:
            obj.select_set(True)
        context.view_layer.objects.active = arm
        self.report({'INFO'}, f'T-pose rest pose applied; all bones unparented; updated {len(baked)} mesh(es).')
        return {'FINISHED'}


CONNECTION_NAME = 'Respawn: ArmatureCustom'


class OBJECT_OT_respawn_connect_custom(bpy.types.Operator):
    bl_idname = 'object.respawn_connect_custom'
    bl_label = 'Connect to ArmatureCustom'
    bl_options = {'REGISTER', 'UNDO'}

    def execute(self, context):
        arm = context.view_layer.objects.active
        rig = context.scene.objects.get('ArmatureCustom')
        if not arm or arm.type != 'ARMATURE' or not rig or rig.type != 'ARMATURE' or arm == rig:
            self.report({'ERROR'}, 'Select the converted skeleton; ArmatureCustom must exist in this scene.')
            return {'CANCELLED'}
        if arm.mode not in {'OBJECT', 'POSE'} or any(b.parent for b in arm.data.bones):
            self.report({'ERROR'}, 'Use Object/Pose Mode on a converted, unparented skeleton.')
            return {'CANCELLED'}
        if arm.animation_data and (arm.animation_data.action or arm.animation_data.drivers or any(t.strips for t in arm.animation_data.nla_tracks)):
            self.report({'ERROR'}, 'Convert and detach the imported reference action first.')
            return {'CANCELLED'}
        if any(c.target == arm for b in rig.pose.bones for c in b.constraints if hasattr(c, 'target')):
            self.report({'ERROR'}, 'ArmatureCustom already depends on this skeleton; connection would create a cycle.')
            return {'CANCELLED'}
        reference = context.scene.objects.get('EngineSkeleton')
        mapping = {}
        if reference and reference != arm and reference.type == 'ARMATURE':
            for bone in reference.pose.bones:
                targets = {c.subtarget for c in bone.constraints if c.type == 'CHILD_OF' and c.target == rig and c.subtarget in rig.pose.bones}
                if len(targets) == 1:
                    mapping[bone.name] = targets.pop()
        plan, missing, existing, conflicts, ignored = [], [], [], [], []
        for bone in arm.pose.bones:
            if bone.name == 'jx_c_start':
                ignored.append(bone.name)
                continue
            target = mapping.get(bone.name)
            if not target:
                suffix = '_L' if '_l_' in bone.name else '_R' if '_r_' in bone.name else ''
                candidates = [bone.name + suffix, bone.name] if suffix else [bone.name]
                target = next((n for n in candidates if n in rig.pose.bones), None)
            if not target:
                missing.append(bone.name)
                continue
            matches = [c for c in bone.constraints if c.type == 'CHILD_OF' and c.target == rig and c.subtarget == target]
            if matches:
                existing.append(bone.name)
                continue
            if bone.constraints:
                conflicts.append(bone.name)
                continue
            plan.append((bone, target))
        if conflicts:
            self.report({'ERROR'}, 'Existing constraints need review: ' + ', '.join(conflicts))
            return {'CANCELLED'}
        before = {b.name: b.matrix.copy() for b in arm.pose.bones}
        selected = list(context.selected_objects)
        old_mode = arm.mode
        active_bone = arm.data.bones.active
        created = []
        try:
            if context.object.mode != 'OBJECT':
                bpy.ops.object.mode_set(mode='OBJECT')
            for obj in context.selected_objects:
                obj.select_set(False)
            arm.select_set(True)
            context.view_layer.objects.active = arm
            bpy.ops.object.mode_set(mode='POSE')
            for bone, target in plan:
                constraint = bone.constraints.new('CHILD_OF')
                created.append((bone, constraint))
                constraint.name = CONNECTION_NAME
                constraint.target = rig
                constraint.subtarget = target
                arm.data.bones.active = bone.bone
                with context.temp_override(constraint=constraint):
                    bpy.ops.constraint.childof_set_inverse(constraint=constraint.name, owner='BONE')
                context.view_layer.update()
            error = max((max(abs(b.matrix[i][j] - before[b.name][i][j]) for i in range(4) for j in range(4)) for b in arm.pose.bones), default=0)
            if error > 0.001:
                raise RuntimeError(f'Inverse verification failed (matrix difference {error:.6g}).')
        except Exception as error:
            for bone, constraint in reversed(created):
                bone.constraints.remove(constraint)
            context.view_layer.update()
            self.report({'ERROR'}, str(error) + ' New constraints removed.')
            return {'CANCELLED'}
        finally:
            if arm.mode != 'OBJECT':
                bpy.ops.object.mode_set(mode='OBJECT')
            for obj in selected:
                obj.select_set(True)
            arm.data.bones.active = active_bone
            if old_mode == 'POSE':
                bpy.ops.object.mode_set(mode='POSE')
        lines = ['Respawn connection report', 'Skeleton: ' + arm.name, 'Target: ' + rig.name]
        lines += [f'{bone.name} -> {target}' for bone, target in plan]
        lines += [f'{name} -> {next(c.subtarget for c in arm.pose.bones[name].constraints if c.type == "CHILD_OF" and c.target == rig)} (existing)' for name in existing]
        lines += ['Intentionally unconstrained: ' + ', '.join(ignored), 'Unmatched: ' + ', '.join(missing)]
        report = bpy.data.texts.get('Respawn Connection Report') or bpy.data.texts.new('Respawn Connection Report')
        report.clear(); report.write('\n'.join(lines))
        self.report({'WARNING'} if missing else {'INFO'}, f'Connected {len(plan)}; existing {len(existing)}; unmatched {len(missing)}. See Respawn Connection Report in Text Editor.')
        return {'FINISHED'}


CLASSES = (OBJECT_OT_respawn_a_to_t_rest, OBJECT_OT_respawn_connect_custom)


def register():
    for cls in CLASSES:
        previous = getattr(bpy.types, cls.__name__, None)
        if previous:
            bpy.utils.unregister_class(previous)
        bpy.utils.register_class(cls)


def unregister():
    for cls in reversed(CLASSES):
        previous = getattr(bpy.types, cls.__name__, None)
        if previous:
            bpy.utils.unregister_class(previous)
