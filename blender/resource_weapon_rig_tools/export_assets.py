# SPDX-License-Identifier: GPL-3.0-or-later
"""What the export makes: the armatures and meshes in it, the group each one is in, and the animations of each armature."""
import contextlib
import re

import bpy
from bpy.props import BoolProperty, CollectionProperty, EnumProperty, IntProperty, PointerProperty, StringProperty

from . import bone_removal, game_rigs
from .props import armature_of, clean
from .rig_export import ExportError, controls, moved_by, rigs_for, saved_tool
from .unkeyed import read, write

BONE = re.compile(r'pose\.bones\["((?:[^"\\]|\\.)*)"\]')
REST = {'location': (0, 0, 0), 'scale': (1, 1, 1), 'rotation_euler': (0, 0, 0), 'rotation_quaternion': (1, 0, 0, 0),
        'rotation_axis_angle': (0, 0, 1, 0)}


# Armatures and meshes

def deformer(ob):
    """The armature that an object stands for: its own, or for a control rig the one it moves."""
    arm = ob if ob.type == 'ARMATURE' else armature_of(ob) if ob.type == 'MESH' else None
    driven = moved_by(arm) if arm else []
    return driven[0] if len(driven) == 1 else arm


def shown_meshes(context):
    return [ob for ob in context.view_layer.objects if ob.type == 'MESH' and ob.visible_get()]


def parts(context, ob):
    """(armature or None, its visible meshes) of 1 object."""
    arm = deformer(ob)
    if arm is None:
        return None, [ob] if ob.type == 'MESH' else []
    return arm, [mesh for mesh in shown_meshes(context) if armature_of(mesh) == arm]


def subject(context):
    """(armature or None, its meshes) for what is selected in the 3D view."""
    active = context.view_layer.objects.active
    if active is None:
        return None, []
    arm, meshes = parts(context, active)
    if arm is None:
        meshes = [ob for ob in shown_meshes(context) if (ob.select_get() or ob == active) and armature_of(ob) is None]
    return arm, meshes


def listed(context):
    """The chosen line of the asset list."""
    settings = context.scene.resource_export_list
    return settings.items[settings.selected] if 0 <= settings.selected < len(settings.items) else None


def focus(context):
    """(armature or None, its meshes, options) that the panel shows: the chosen line of the list or the selection."""
    settings = context.scene.resource_game_export
    if settings.scope != 'LIST':
        return *subject(context), settings
    item = listed(context)
    if item is None or item.object is None:
        return None, [], item
    return *parts(context, item.object), item


def is_ticked(mesh):
    return mesh.resource_export.use


def group_path(ob):
    """The group as folders in the game, with a / at the end."""
    names = [clean(part, 'group').lower() for part in re.split(r'[/\\]', ob.resource_export.group) if part.strip()]
    return ''.join(name + '/' for name in names)


def groups(scene):
    """{group: the lines of the list in it}, in alphabetical order."""
    found = {}
    for item in scene.resource_export_list.items:
        if item.object and item.object.resource_export.group.strip():
            found.setdefault(item.object.resource_export.group.strip(), []).append(item)
    return dict(sorted(found.items()))


# Animations

def bags(action):
    """(slot, its curves) of everything in an action."""
    return [(bag.slot, bag.fcurves) for layer in action.layers for strip in layer.strips
            for bag in getattr(strip, 'channelbags', ())]


def bones_of(curves):
    return {bpy.utils.unescape_identifier(found[1]) for curve in curves if (found := BONE.match(curve.data_path))}


def player(arm, action):
    """(object that plays the action, slot) for an armature: itself or its control rig. None if the action is for others."""
    best = None
    rigs = list(dict.fromkeys([arm, *(rig for rig, _ in controls(arm).values())]))
    for slot, curves in bags(action):
        users = slot.users()
        bones = bones_of(curves)
        for rig in rigs:
            known = sum(bone in rig.pose.bones for bone in bones)
            if known * 2 <= len(bones) or users and not any(rig in users for rig in rigs):
                continue
            if best is None or known > best[0]:
                best = known, rig, slot
    return best and best[1:]


def fitting_actions(arm):
    return [action for action in bpy.data.actions if player(arm, action)]


def ticked_clips(arm):
    clips = [clip for clip in arm.resource_export.clips if clip.use and clip.action]
    if not clips:
        raise ExportError(f'No animation of {arm.name} is ticked')
    return clips


@contextlib.contextmanager
def playing(arm, clip):
    """The armature plays this action alone. Everything is as before afterwards."""
    found = player(arm, clip.action)
    if not found:
        raise ExportError(f'{clip.action.name} does not move {arm.name}')
    rig, slot = found
    animation = rig.animation_data or rig.animation_data_create()
    if animation.use_tweak_mode:
        raise ExportError(f'Leave Tweak Mode in the Nonlinear Animation editor of {rig.name} first')
    before = animation.action, animation.action_slot, animation.use_nla
    blending = animation.action_influence, animation.action_blend_type
    own = {(curve.data_path, curve.array_index) for other, curves in bags(clip.action) if other == slot for curve in curves}
    touched = {(curve.data_path, curve.array_index) for action in {entry.action for entry in arm.resource_export.clips if entry.action}
               | {clip.action, before[0]} - {None} for _, curves in bags(action) for curve in curves}
    values = {place: value for place in touched if (value := read(rig, *place)) is not None}
    try:
        # What only another animation moves would stay where that one left it.
        for path, index in values.keys() - own:
            rest = REST.get(path.rpartition('.')[2])
            if rest and BONE.match(path):
                write(rig, path, index, rest[index])
        animation.use_nla = False
        animation.action, animation.action_slot = clip.action, slot
        animation.action_influence, animation.action_blend_type = 1, 'REPLACE'
        yield
    finally:
        animation.action = before[0]
        if before[0]:
            animation.action_slot = before[1]
        animation.use_nla = before[2]
        animation.action_influence, animation.action_blend_type = blending
        for place, value in values.items():
            write(rig, *place, value)


# Settings

class Clip(bpy.types.PropertyGroup):
    action: PointerProperty(type=bpy.types.Action)
    use: BoolProperty(name='Export', default=True, description='Export this animation')
    loop: BoolProperty(name='Loop', description='In the game it starts again when it ends, until something else plays. For idle '
                                                'and walk. Off for animations that play once or that a script plays in a sequence')


class ObjectExport(bpy.types.PropertyGroup):
    """Belongs to the object, so it is the same in the asset list and for the selection."""
    use: BoolProperty(name='Export', default=True, description='This mesh is part of the exported model')
    group: StringProperty(name='Group', search=lambda _self, context, typed: [
        name for name in groups(context.scene) if typed.lower() in name.lower()], search_options={'SUGGESTION'},
        description='Assets with the same group are in the same folder in the game and can be ticked together')
    clips: CollectionProperty(type=Clip)
    selected: IntProperty(name='Animation')


def fitting_rigs(options, context, typed):
    arm = deformer(options.object) if getattr(options, 'object', None) else subject(context)[0]
    try:
        return [title for title in rigs_for(arm, saved_tool()) if typed.lower() in title.lower()] if arm else []
    except (ExportError, OSError, game_rigs.GameError):
        return []


class Options:
    """What is chosen per asset: for the selection, and for every line of the list."""
    collision: BoolProperty(name='Collision', description='Players and bullets hit the model, and every part moves with its bone. '
                                                          'For vehicles, doors and machines, not for characters or weapons')
    respawn_only: BoolProperty(name="Only Respawn's bones", description='Your extra bones are left out and the animation is '
                                                                        "built on the game's original rig. For animations without a model")
    respawn_rig: StringProperty(name='Rig', search=fitting_rigs, search_options={'SUGGESTION'},
                                description='The game rig that the animation is for. Empty uses the closest one')
    remove_bones: StringProperty(name='Remove bone from animation', description=bone_removal.HELP)
    # The numbers stay the ones of older .blend files. 0 was a choice that is gone.
    view: EnumProperty(name='Camera perspective', default='FIRST', items=(
        ('FIRST', 'First person', "Seen through the player's eyes. Placed around the camera, like the game's own first person animations", 1),
        ('THIRD', 'Third person', 'Seen from outside. Placed around the origin of the armature', 2)))


class ExportItem(Options, bpy.types.PropertyGroup):
    object: PointerProperty(type=bpy.types.Object)
    use: BoolProperty(name='Export', default=True, description='Export this asset')


class ExportList(bpy.types.PropertyGroup):
    items: CollectionProperty(type=ExportItem)
    selected: IntProperty(name='Asset')


class RESOURCE_OT_add_assets(bpy.types.Operator):
    bl_idname = 'resource.add_assets'
    bl_label = 'Add Selected'
    bl_description = 'Add what is selected in the 3D view. A mesh stands for its armature, a control rig for the armature it moves'
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        return any(ob.type in ('ARMATURE', 'MESH') for ob in context.selected_objects)

    def execute(self, context):
        settings = context.scene.resource_export_list
        known = {item.object for item in settings.items}
        for ob in context.selected_objects:
            if ob.type in ('ARMATURE', 'MESH') and (asset := deformer(ob) or ob) not in known:
                known.add(asset)
                settings.items.add().object = asset
                settings.selected = len(settings.items) - 1
        return {'FINISHED'}


class RESOURCE_OT_remove_asset(bpy.types.Operator):
    bl_idname = 'resource.remove_asset'
    bl_label = 'Remove from List'
    bl_description = 'Take the chosen line out of the list. The object stays in the scene'
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        return listed(context) is not None

    def execute(self, context):
        settings = context.scene.resource_export_list
        settings.items.remove(settings.selected)
        settings.selected = max(0, min(settings.selected, len(settings.items) - 1))
        return {'FINISHED'}


class RESOURCE_OT_tick_group(bpy.types.Operator):
    bl_idname = 'resource.tick_group'
    bl_label = 'Tick Group'
    bl_description = 'Tick every asset of this group, or untick them if all are ticked'
    bl_options = {'REGISTER', 'UNDO'}

    group: StringProperty()

    def execute(self, context):
        items = groups(context.scene).get(self.group, [])
        wanted = not all(item.use for item in items)
        for item in items:
            item.use = wanted
        return {'FINISHED'}


class RESOURCE_OT_add_clips(bpy.types.Operator):
    bl_idname = 'resource.add_clips'
    bl_label = 'Add Actions'
    bl_description = 'Add every action that moves this armature or its control rig and is not in the list yet'
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        return focus(context)[0] is not None

    def execute(self, context):
        arm = focus(context)[0]
        settings = arm.resource_export
        known = {clip.action for clip in settings.clips}
        added = [action for action in fitting_actions(arm) if action not in known]
        for action in added:
            settings.clips.add().action = action
        self.report({'INFO'}, f'{len(added)} added' if added else f'No other action moves {arm.name}')
        return {'FINISHED'}


class RESOURCE_OT_remove_clip(bpy.types.Operator):
    bl_idname = 'resource.remove_clip'
    bl_label = 'Remove from List'
    bl_description = 'Take the chosen animation out of the list. The action stays in the .blend file'
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        arm = focus(context)[0]
        return arm is not None and 0 <= arm.resource_export.selected < len(arm.resource_export.clips)

    def execute(self, context):
        settings = focus(context)[0].resource_export
        settings.clips.remove(settings.selected)
        settings.selected = max(0, min(settings.selected, len(settings.clips) - 1))
        return {'FINISHED'}


class RESOURCE_UL_assets(bpy.types.UIList):
    def draw_item(self, _context, layout, _data, item, _icon, _active, _property):
        row = layout.row(align=True)
        row.prop(item, 'use', text='')
        if item.object is None:
            row.label(text='No longer in the scene', icon='ERROR')
            return
        row.label(text=item.object.name, icon='ARMATURE_DATA' if item.object.type == 'ARMATURE' else 'MESH_DATA')
        side = row.row()
        side.alignment = 'RIGHT'
        side.active = False
        side.label(text=item.object.resource_export.group)


class RESOURCE_UL_clips(bpy.types.UIList):
    def draw_item(self, _context, layout, _data, item, _icon, _active, _property):
        row = layout.row(align=True)
        row.prop(item, 'use', text='')
        if item.action is None:
            row.label(text='No longer in the file', icon='ERROR')
            return
        row.label(text=item.action.name, icon='ACTION')
        side = row.row()
        side.alignment = 'RIGHT'
        side.prop(item, 'loop')


# Panel

def draw_list(layout, context):
    """The assets, their groups and the options of the chosen one."""
    settings = context.scene.resource_export_list
    row = layout.row()
    row.template_list('RESOURCE_UL_assets', '', settings, 'items', settings, 'selected', rows=4)
    column = row.column(align=True)
    column.operator('resource.add_assets', text='', icon='ADD')
    column.operator('resource.remove_asset', text='', icon='REMOVE')
    if not settings.items:
        layout.label(text='Select objects in the 3D view, then press +', icon='INFO')
        return
    flow = layout.column(align=True)
    for name, items in groups(context.scene).items():
        ticked = sum(item.use for item in items)
        flow.operator('resource.tick_group', text=f'{name}: {ticked} of {len(items)}',
                      icon='CHECKBOX_HLT' if ticked == len(items) else 'CHECKBOX_DEHLT').group = name
    item = listed(context)
    if item and item.object:
        layout.prop(item.object.resource_export, 'group', placeholder='None')


def draw_meshes(layout, meshes):
    header, body = layout.panel('RESOURCE_export_meshes', default_closed=True)
    header.label(text=f'Meshes: {sum(map(is_ticked, meshes))} of {len(meshes)}')
    if body:
        column = body.column(align=True)
        for mesh in meshes:
            column.prop(mesh.resource_export, 'use', text=mesh.name)


def draw_clips(layout, arm):
    settings = arm.resource_export
    row = layout.row()
    row.template_list('RESOURCE_UL_clips', '', settings, 'clips', settings, 'selected', rows=3)
    column = row.column(align=True)
    column.operator('resource.add_clips', text='', icon='ADD')
    column.operator('resource.remove_clip', text='', icon='REMOVE')
    if not settings.clips:
        layout.label(text='Press + to add the actions of this armature', icon='INFO')


CLASSES = (Clip, ObjectExport, ExportItem, ExportList, RESOURCE_OT_add_assets, RESOURCE_OT_remove_asset, RESOURCE_OT_tick_group,
           RESOURCE_OT_add_clips, RESOURCE_OT_remove_clip, RESOURCE_UL_assets, RESOURCE_UL_clips)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.Object.resource_export = PointerProperty(type=ObjectExport)
    bpy.types.Scene.resource_export_list = PointerProperty(type=ExportList)


def unregister():
    del bpy.types.Scene.resource_export_list
    del bpy.types.Object.resource_export
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
