# SPDX-License-Identifier: GPL-3.0-or-later
"""The panels of the ReSource tab, in working order. Parent Switch draws its own panel (bl_order 2)."""
import bpy

from . import diagrams
from .characters.pose_switch import MODE_PROPS
from .pose import MARKER
from .weapon import BOUND, PREPARED, wrapped_label

# The limb names of the generated rigs.
MODES = {'left_arm': 'arm_L', 'right_arm': 'arm_R', 'left_leg': 'leg_L', 'right_leg': 'leg_R'}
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
    bl_label = 'Control Rig Setup'
    bl_order = 0
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        layout = self.layout
        wrapped_label(layout.column(align=True), context, 'An imported character only has the bones of the game. '
                      'A control rig gives it handles that are easy to animate.')
        arm = context.view_layer.objects.active
        if arm is None or arm.type != 'ARMATURE':
            layout.label(text="Select the character's armature in the 3D view", icon='INFO')
            return
        layout.label(text=f'Selected: {arm.name}', icon='ARMATURE_DATA')
        if 'RS_limb_chains' in arm:
            wrapped_label(layout.column(align=True), context,
                          'This is a finished control rig. Animate it in Pose Mode. FK/IK Snapping switches its arms and legs.')
            return
        if arm.name == 'ArmatureCustom':
            wrapped_label(layout.column(align=True), context,
                          'This is your control rig. Select the imported character to connect it.')
            return
        manager = context.window_manager
        box = layout.box()
        box.label(text='I need a control rig', icon='ADD')
        wrapped_label(box.column(align=True), context, 'Makes one for Pilots and for Northstar, with FK and IK for arms and legs. '
                      'The imported character stays as it is.')
        box.prop(manager, 'resource_character_profile', text='')
        box.operator('resource.generate_character_rig', icon='ARMATURE_DATA').profile = manager.resource_character_profile
        converted, rig = bool(arm.get(MARKER)), context.scene.objects.get('ArmatureCustom')
        box = layout.box()
        box.label(text='I have my own control rig', icon='LINKED')
        wrapped_label(box.column(align=True), context, 'It stands in a T-pose, is in this scene and is called ArmatureCustom.', inset=16)
        if rig is None:
            box.label(text='No ArmatureCustom in this scene', icon='INFO')
        column = box.column()
        column.enabled = not converted
        column.operator('object.respawn_a_to_t_rest', text='1. Convert A-Pose to T-Pose',
                        icon='CHECKMARK' if converted else 'ARMATURE_DATA')
        wrapped_label(box.column(align=True), context, 'The character and its meshes get the T-pose as rest pose, without bone parents.',
                      inset=16)
        column = box.column()
        column.enabled = converted and rig is not None
        column.operator('object.respawn_connect_custom', text='2. Connect to ArmatureCustom', icon='CONSTRAINT_BONE')
        wrapped_label(box.column(align=True), context, 'Every bone of the character follows the bone of your rig.', inset=16)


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
        row = layout.row()
        for name, title, text in (('fk', 'FK', 'Turn each bone. For swings.'),
                                  ('ik', 'IK', 'Move the hand or foot, the limb follows. For holding and standing.')):
            column = row.column(align=True)
            column.template_icon(diagrams.icon(name), scale=5)
            column.label(text=title)
            part = column.column(align=True)
            part.active = False
            wrapped_label(part, context, text, inset=context.region.width / context.preferences.system.ui_scale / 2 - 20)
        arm = context.active_object
        if arm is None or arm.type != 'ARMATURE':
            layout.label(text='Select your control rig', icon='INFO')
            return
        layout.label(text=arm.name, icon='ARMATURE_DATA')
        if 'RS_limb_chains' in arm and 'SettingsBone' in arm.pose.bones:
            self.switches(layout, context, arm)
        elif context.mode != 'POSE':
            layout.label(text='Go to Pose Mode', icon='INFO')
        else:
            self.snaps(layout, context, arm)

    def switches(self, layout, context, arm):
        # These rigs match the pose themselves when the switch on SettingsBone changes.
        settings = arm.pose.bones['SettingsBone']
        wrapped_label(layout.column(align=True), context, 'Click to switch between FK and IK. The pose stays the same.')
        column = layout.column(align=True)
        for limb, label in LIMBS:
            mode = MODE_PROPS[MODES[limb]]
            if mode in settings:
                row = column.split(factor=0.5, align=True)
                row.label(text=label)
                row.prop(settings, f'["{mode}"]', text='IK' if settings[mode] else 'FK', toggle=True)

    def snaps(self, layout, context, arm):
        wrapped_label(layout.column(align=True), context, 'Before you switch a limb on your rig, put the other controls on '
                      'its pose here, so it does not jump. Key them afterwards.')
        for limb, label in LIMBS:
            settings, bones = getattr(arm.fkik_settings, limb), arm.pose.bones
            box = layout.box()
            box.label(text=label)
            if not all(getattr(settings, name) in bones for name in ('fk_bone_1', 'fk_bone_2', 'fk_bone_3', 'ik_target')):
                box.label(text='Choose its bones in Bone Settings', icon='INFO')
                continue
            column = box.column(align=True)
            column.operator(f'pose.fkik_snap_fk_to_ik_{limb}', text='Move FK controls to IK pose', icon='CON_ROTLIKE')
            column.operator(f'pose.fkik_snap_ik_to_fk_{limb}', text='Move IK controls to FK pose', icon='CON_KINEMATIC')


class RESOURCE_PT_fkik_bones(Tab, bpy.types.Panel):
    bl_label = 'Bone Settings'
    bl_parent_id = 'RESOURCE_PT_fkik_section'
    bl_options = {'DEFAULT_CLOSED'}

    @classmethod
    def poll(cls, context):
        return context.mode == 'POSE' and context.active_object is not None and 'RS_limb_chains' not in context.active_object

    def draw(self, context):
        wrapped_label(self.layout.column(align=True), context,
                      'Which bones of your rig belong to each limb. Deform bones are the ones that move the mesh.')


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
