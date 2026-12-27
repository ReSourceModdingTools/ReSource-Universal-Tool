# SPDX-License-Identifier: GPL-3.0-or-later
"""ReSource visual character rig generators for Blender."""
import bpy
import importlib
from . import pilot, northstar, pose_switch
for _module in (pilot, northstar, pose_switch):
    importlib.reload(_module)

PROFILES = [
    ('AUTO','Auto Detect','Detect common Pilot or Northstar skeletons'),
    ('PILOT','Pilot (Wraith / humanoid)','Generate the Pilot V25 character rig'),
    ('NORTHSTAR','Titan: Northstar','Generate the Northstar V10 character rig'),
]
BASE = {'jx_c_delta','def_c_hip','def_c_spineA','def_c_neckA'}
for side in ('l','r'):
    BASE.update('def_'+side+'_'+part for part in ('clav','shoulder','elbow','wrist','thigh','knee','ankle'))

def validate_source(source,requested):
    if not source or source.type!='ARMATURE':
        raise ValueError("Select the raw imported character armature.")
    if 'RS_limb_chains' in source or any(n.name.startswith('RS_FK_') for n in source.data.bones):
        raise ValueError("Select the original skeleton, not the generated control rig.")
    if source.data.pose_position!='POSE':
        raise ValueError("Set the source armature to Pose Position at its calibration frame.")
    if source.mode not in {'OBJECT','POSE'}:
        raise ValueError("Leave Edit Mode before generating the rig.")
    names=set(source.data.bones.keys())
    missing=BASE-names
    if missing:
        raise ValueError("Missing source joints: "+", ".join(sorted(missing)))
    is_titan=all('def_'+side+'_thighLow' in names for side in ('l','r'))
    source_name=(source.name+' '+source.data.name).lower()
    northstar_name='northstar' in source_name or 'raptor' in source_name
    if requested=='AUTO':
        if is_titan:
            if not northstar_name:
                raise ValueError("Titan skeleton detected. Select Northstar explicitly only if this is its source rig.")
            return 'NORTHSTAR'
        if 'titan' in source_name:
            raise ValueError("This Titan chassis is not supported yet.")
        return 'PILOT'
    if requested=='PILOT' and is_titan:
        raise ValueError("This skeleton has Titan-style lower thighs. Choose the Titan profile.")
    if requested=='NORTHSTAR' and not is_titan:
        raise ValueError("Northstar requires both lower-thigh source joints.")
    return requested

class RESOURCE_OT_generate_character_rig(bpy.types.Operator):
    bl_idname="resource.generate_character_rig"
    bl_label="Generate Control Rig"
    bl_description="Create a non-destructive character animation rig from the current source pose"
    bl_options={'REGISTER','UNDO'}
    profile:bpy.props.EnumProperty(name="Character Profile",items=PROFILES,default='AUTO')
    @classmethod
    def poll(cls,context):
        ob=context.object
        return bool(ob and ob.type=='ARMATURE' and ob.mode in {'OBJECT','POSE'} and 'RS_limb_chains' not in ob)
    def execute(self,context):
        source=context.object
        try:
            profile=validate_source(source,self.profile)
        except ValueError as e:
            self.report({'ERROR'},str(e));return {'CANCELLED'}
        before=set(bpy.data.objects);collections=set(bpy.data.collections)
        original_visible={ob:ob.hide_get() for ob in context.view_layer.objects}
        original_selection={ob for ob in context.selected_objects}
        original_mode=source.mode
        try:
            # Use the full imported skeleton, never the current bone selection.
            if source.mode=='POSE':bpy.ops.object.mode_set(mode='OBJECT')
            rig=(pilot if profile=='PILOT' else northstar).build(source,context)
            rig['RS_character_profile']=profile
            rig['RS_generator_version']='Pilot V25' if profile=='PILOT' else 'Northstar V10'
            pose_switch.reset()
        except Exception as e:
            if context.object and context.object.mode!='OBJECT':
                try:bpy.ops.object.mode_set(mode='OBJECT')
                except RuntimeError:pass
            for ob in list(bpy.data.objects):
                if ob not in before:bpy.data.objects.remove(ob,do_unlink=True)
            for col in list(bpy.data.collections):
                if col not in collections:bpy.data.collections.remove(col)
            for ob,hidden in original_visible.items():
                try:ob.hide_set(hidden);ob.select_set(ob in original_selection)
                except RuntimeError:pass
            context.view_layer.objects.active=source
            if original_mode=='POSE':
                try:bpy.ops.object.mode_set(mode='POSE')
                except RuntimeError:pass
            pose_switch.reset()
            self.report({'ERROR'},f"Generation stopped: {e}")
            return {'CANCELLED'}
        self.report({'INFO'},f"Created {rig['RS_generator_version']} control rig")
        return {'FINISHED'}

_CLASSES=(RESOURCE_OT_generate_character_rig,)
def register():
    for cls in _CLASSES:bpy.utils.register_class(cls)
    bpy.types.WindowManager.resource_character_profile=bpy.props.EnumProperty(
        name="Character Profile",items=PROFILES,default='AUTO')
    pose_switch.install()

def unregister():
    pose_switch.uninstall()
    del bpy.types.WindowManager.resource_character_profile
    for cls in reversed(_CLASSES):bpy.utils.unregister_class(cls)
