# SPDX-License-Identifier: GPL-3.0-or-later
"""The panels of the ReSource tab, in working order. Parent Switch draws its own panel (bl_order 2)."""
import bpy

from .pose import MARKER
from .weapon import BOUND, PREPARED, wrapped_label

LIMBS = (('left_arm', 'Left Arm'), ('right_arm', 'Right Arm'),
         ('left_leg', 'Left Leg'), ('right_leg', 'Right Leg'))
BONE_FIELDS = (
    ('FK bones', (('fk_bone_1', 'Upper'), ('fk_bone_2', 'Lower'), ('fk_bone_3', 'End'))),
    ('Deform bones', (('deform_bone_1', 'Upper'), ('deform_bone_2', 'Lower'), ('deform_bone_3', 'End'))),
    ('IK controls', (('ik_target', 'Target'), ('ik_pole', 'Pole'))),
)


# A .blend file remembers which panels were open by their id. New ids make every section start closed.
class Tab:
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = 'ReSource'


class RESOURCE_PT_character(Tab, bpy.types.Panel):
    bl_idname = 'RESOURCE_PT_character_section'
    bl_label = 'Character'
    bl_order = 0
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        layout = self.layout
        arm = context.view_layer.objects.active
        if arm is None or arm.type != 'ARMATURE':
            layout.label(text='Select an armature', icon='INFO')
            return
        layout.label(text=arm.name, icon='ARMATURE_DATA')
        if 'RS_limb_chains' in arm:
            wrapped_label(layout, context, 'Control rig ready. Switch IK/FK on SettingsBone.')
            return
        if arm.name == 'ArmatureCustom':
            wrapped_label(layout, context, 'This is your control rig. Select an imported skeleton to set it up.')
            return
        converted = bool(arm.get(MARKER))
        box = layout.box()
        box.label(text='Use my rig')
        column = box.column()
        column.enabled = not converted
        column.operator('object.respawn_a_to_t_rest', text='1. Convert A-Pose to T-Pose',
                        icon='CHECKMARK' if converted else 'ARMATURE_DATA')
        box.operator('object.respawn_connect_custom', text='2. Connect to ArmatureCustom', icon='CONSTRAINT_BONE')
        box = layout.box()
        box.label(text='Make a new rig')
        manager = context.window_manager
        box.prop(manager, 'resource_character_profile', text='')
        box.operator('resource.generate_character_rig', icon='ARMATURE_DATA').profile = manager.resource_character_profile


class RESOURCE_PT_weapon(Tab, bpy.types.Panel):
    bl_idname = 'RESOURCE_PT_weapon_section'
    bl_label = 'Weapon'
    bl_order = 1
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        layout = self.layout
        settings = context.scene.resource_weapon_tools
        source = settings.weapon
        prepared = bool(source and source.get(PREPARED))
        if settings.last_message:
            box = layout.box()
            box.alert = settings.last_error
            box.label(text='Operation failed' if settings.last_error else 'Last result',
                      icon='ERROR' if settings.last_error else 'CHECKMARK')
            wrapped_label(box, context, settings.last_message, inset=16)
        for name, label in (('weapon', 'Weapon'), ('engine', 'In-engine skeleton'), ('custom', 'Custom Armature')):
            column = layout.column(align=True)
            column.label(text=label)
            column.prop(settings, name, text='')
        column = layout.column()
        column.operator('resource_weapon.prepare', text='1. Bake rest pose',
                        icon='CHECKMARK' if prepared else 'ARMATURE_DATA')
        row = column.row()
        row.enabled = prepared and not source.get(BOUND)
        row.operator('resource_weapon.remove_humanoid', text='2. Remove Humanoid Bones (optional)', icon='X')
        column.operator('resource_weapon.connect', text='3. Merge and bind', icon='CONSTRAINT_BONE')


class RESOURCE_PT_weapon_options(Tab, bpy.types.Panel):
    bl_label = 'Options'
    bl_parent_id = 'RESOURCE_PT_weapon_section'
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        settings = context.scene.resource_weapon_tools
        self.layout.label(text='Upright method')
        self.layout.prop(settings, 'upright', text='')
        self.layout.prop(settings, 'backups')


class RESOURCE_PT_fkik(Tab, bpy.types.Panel):
    bl_idname = 'RESOURCE_PT_fkik_section'
    bl_label = 'FK/IK Snapping'
    bl_order = 3
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        layout = self.layout
        arm = context.active_object
        if arm is None or arm.type != 'ARMATURE' or context.mode != 'POSE':
            layout.label(text='Enter Pose Mode on a rig', icon='INFO')
            return
        for limb, label in LIMBS:
            row = layout.row(align=True)
            row.label(text=label)
            row.operator(f'pose.fkik_snap_fk_to_ik_{limb}', text='FK → IK')
            row.operator(f'pose.fkik_snap_ik_to_fk_{limb}', text='IK → FK')


class RESOURCE_PT_fkik_bones(Tab, bpy.types.Panel):
    bl_label = 'Bone Settings'
    bl_parent_id = 'RESOURCE_PT_fkik_section'
    bl_options = {'DEFAULT_CLOSED'}

    @classmethod
    def poll(cls, context):
        return context.mode == 'POSE' and context.active_object is not None

    def draw(self, context):
        pass


def limb_panel(limb, label, order):
    def draw(self, context):
        arm = context.active_object
        settings = getattr(arm.fkik_settings, limb)
        for heading, fields in BONE_FIELDS:
            column = self.layout.column(align=True)
            column.label(text=heading)
            for name, text in fields:
                column.prop_search(settings, name, arm.pose, 'bones', text=text)

    return type(f'RESOURCE_PT_fkik_{limb}', (Tab, bpy.types.Panel), {
        'bl_label': label, 'bl_parent_id': 'RESOURCE_PT_fkik_bones', 'bl_order': order,
        'bl_options': {'DEFAULT_CLOSED'}, 'draw': draw, '__module__': __name__})


CLASSES = (RESOURCE_PT_character, RESOURCE_PT_weapon, RESOURCE_PT_weapon_options, RESOURCE_PT_fkik, RESOURCE_PT_fkik_bones,
           *(limb_panel(limb, label, order) for order, (limb, label) in enumerate(LIMBS)))


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)


def unregister():
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
