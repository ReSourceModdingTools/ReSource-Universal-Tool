# SPDX-License-Identifier: GPL-3.0-or-later
"""Embedded ReSource visual rig pose matching. Same-frame checkbox edits only. No external modules. """
import bpy, json, math
from mathutils import Vector, Quaternion

MODE_PROPS={'arm_L':'1. IK L Hand','arm_R':'2. IK R Hand',
            'leg_L':'4. IK L Leg','leg_R':'5. IK R Leg'}

def refresh(rig,context):
    rig.update_tag()
    context.view_layer.update()

def supported(rig):
    return rig and rig.type=='ARMATURE' and 'RS_limb_chains' in rig and 'SettingsBone' in rig.pose.bones

def basis_for(pb, pose, parent_pose=None):
    if pb.parent is None:
        return pb.bone.convert_local_to_pose(pose,pb.bone.matrix_local,invert=True)
    return pb.bone.convert_local_to_pose(pose,pb.bone.matrix_local,
        parent_matrix=parent_pose if parent_pose is not None else pb.parent.matrix,
        parent_matrix_local=pb.parent.bone.matrix_local,invert=True)

def write_chain(rig, names, pose):
    for i,(n,m) in enumerate(zip(names,pose)):
        pb=rig.pose.bones[n]
        pb.matrix_basis=basis_for(pb,m,pose[i-1] if i else None)

def score(rig,names,wants):
    position=max((rig.pose.bones[n].matrix.translation-m.translation).length for n,m in zip(names,wants))
    angles=[rig.pose.bones[n].matrix.to_quaternion().rotation_difference(m.to_quaternion()).angle for n,m in zip(names,wants)]
    angle=max(min(a,abs(2*math.pi-a)) for a in angles)
    return position,angle

def pose_match(context,rig,limb,to_ik, key=False):
    if not supported(rig):raise ValueError("Select a ReSource character control armature.")
    ch=json.loads(rig['RS_limb_chains'])[limb]
    if 'fk_inputs' not in ch:raise ValueError("This tool requires Pilot V24 / Northstar V9 or newer.")
    p=rig.pose.bones
    settings=p['SettingsBone'];prop=MODE_PROPS[limb];old_mode=bool(settings[prop])
    if old_mode==bool(to_ik):return (0.,0.)
    refresh(rig,context)
    result=ch['result'];wants=[p[n].matrix.copy() for n in result]
    change=list(dict.fromkeys(ch['fk']+ch['ik']+[ch['target'],ch['pole']]))
    saved={n:p[n].matrix_basis.copy() for n in change}
    size=max((wants[i+1].translation-wants[i].translation).length for i in range(len(wants)-1))
    pos_tol=max(.001,size*.0005);ang_tol=.003
    try:
        if not to_ik:
            # Store the evaluated IK pose into the independent FK animation channels.
            write_chain(rig,ch['fk'],wants)
            settings[prop]=False;refresh(rig,context)
        else:
            # The target currently follows FK. Capture this world-aligned pose
            # before activating IK and transfer it to the actual target channels.
            target=p[ch['target']];pole=p[ch['pole']]
            want_target=target.matrix.copy()
            # Match the raw IK chain's starting pose, without touching rest bones.
            write_chain(rig,ch['ik'],wants)
            target.matrix_basis=basis_for(target,want_target)
            A=wants[0].translation;B=wants[-2].translation;C=wants[-1].translation
            axis=C-A
            if axis.length<1e-6:raise ValueError("Cannot match a degenerate limb.")
            axis.normalize()
            projection=A+axis*(B-A).dot(axis)
            bend=B-projection
            if bend.length<1e-6:
                bend=pole.head-projection
                bend-=axis*bend.dot(axis)
            if bend.length<1e-6:
                bend=axis.cross(Vector((0,0,1)))
            if bend.length<1e-6:bend=axis.cross(Vector((1,0,0)))
            bend.normalize()
            distance=max((pole.head-B).length,size)
            pole_pose=pole.matrix.copy()
            settings[prop]=True
            # Choose the matching pole azimuth without changing the rig's
            # fixed pole angle or existing animation keyframes.
            best=(float('inf'),0.,None)
            for step,half in ((math.tau/24,math.pi),(math.tau/240,math.tau/24),(math.tau/2400,math.tau/240),(math.tau/24000,math.tau/2400)):
                center=best[1]
                for i in range(-round(half/step),round(half/step)+1):
                    theta=center+i*step
                    pole_pose.translation=B+(Quaternion(axis,theta)@bend)*distance
                    pole.matrix_basis=basis_for(pole,pole_pose)
                    refresh(rig,context)
                    pos,ang=score(rig,result,wants)
                    error=pos/size+ang
                    if error<best[0]:best=(error,theta,pole.matrix_basis.copy())
            pole.matrix_basis=best[2];refresh(rig,context)
        pos,ang=score(rig,result,wants)
        scale=max((p[n].matrix.to_scale()-m.to_scale()).length for n,m in zip(result,wants))
        if pos>pos_tol or ang>ang_tol or scale>.001:
            raise ValueError(f"Pose cannot be matched by this IK solver (position {pos:.5g}, rotation {math.degrees(ang):.3g}°, scale {scale:.5g}). Original pose kept.")
        if key:
            frame=context.scene.frame_current
            for n in (ch['fk'] if not to_ik else ch['ik']+[ch['target'],ch['pole']]):
                for channel in ('location','rotation_euler','scale'):p[n].keyframe_insert(channel,frame=frame,group=n)
            settings.keyframe_insert(data_path='["'+prop+'"]',frame=frame,group=settings.name)
        return pos,ang
    except Exception:
        settings[prop]=old_mode
        for n,m in saved.items():p[n].matrix_basis=m
        refresh(rig,context)
        raise


from bpy.app.handlers import persistent

_CACHE={}
_PENDING={}
_BUSY=False
_SKIP=0
_RUNTIME_MARKER="ReSource_AutoPoseSwitch"

def frame_key(scene):
    return (scene.as_pointer(),scene.frame_current,scene.frame_subframe)

def rig_key(rig):
    return rig.as_pointer()

def eligible(rig):
    return supported(rig) and bool(rig.get('RS_embedded_pose_switch'))

def states(rig):
    chain=json.loads(rig['RS_limb_chains'])
    settings=rig.pose.bones['SettingsBone']
    return {limb:bool(settings[prop]) for limb,prop in MODE_PROPS.items() if limb in chain and prop in settings}

def remember(scene):
    if not scene:return
    key=frame_key(scene)
    for rig in scene.objects:
        if eligible(rig):
            _CACHE[rig_key(rig)]=(key,states(rig))

def reset():
    _CACHE.clear()
    _PENDING.clear()
    scene=getattr(bpy.context,'scene',None)
    if scene:remember(scene)

def playing():
    screen=bpy.context.screen
    return bool(screen and screen.is_animation_playing)

def notify_failure(message):
    print("ReSource pose switch:",message)
    if bpy.context.window and not bpy.app.background:
        def draw(self,context):
            self.layout.label(text=message)
        try:bpy.context.window_manager.popup_menu(draw,title="Pose switch not applied",icon='ERROR')
        except RuntimeError:pass

def process_pending():
    global _BUSY
    if _BUSY or _SKIP:return None
    context=bpy.context;scene=context.scene
    if not scene or playing():
        reset();return None
    frame=frame_key(scene)
    pending=list(_PENDING.items())
    _PENDING.clear()
    _BUSY=True
    try:
        for pointer,(name,key,previous,wanted) in pending:
            rig=scene.objects.get(name)
            if key!=frame or not eligible(rig) or rig_key(rig)!=pointer:continue
            if not context.view_layer.objects.get(rig.name):continue
            # Do not overwrite a later edit or an evaluated animated pose.
            now=states(rig)
            if now!=wanted:continue
            changes=[limb for limb in previous if previous[limb]!=wanted[limb]]
            if not changes:continue
            gear=rig.pose.bones['SettingsBone']
            # Recover the last active pose, then perform the ordinary no-snap
            # matcher while the old mode is evaluated. This runs outside the
            # dependency graph callback, so synchronous updates are legal.
            for limb in changes:gear[MODE_PROPS[limb]]=previous[limb]
            refresh(rig,context)
            for limb in changes:
                try:
                    pose_match(context,rig,limb,wanted[limb],
                               key=context.scene.tool_settings.use_keyframe_insert_auto)
                except Exception as e:
                    notify_failure(f"{limb}: {e}")
    finally:
        _BUSY=False
        remember(scene)
    return None

@persistent
def observe_switches(scene,depsgraph):
    if _BUSY or _SKIP:return
    key=frame_key(scene)
    if playing():
        _PENDING.clear();remember(scene);return
    if bpy.context.scene!=scene:return
    for rig in scene.objects:
        if not eligible(rig):continue
        pointer=rig_key(rig);now=states(rig);old=_CACHE.get(pointer)
        if old is None or old[0]!=key:
            _PENDING.pop(pointer,None)
            _CACHE[pointer]=(key,now)
            continue
        if pointer in _PENDING:
            _,_,previous,_wanted=_PENDING[pointer]
            if now==previous:_PENDING.pop(pointer,None)
            else:_PENDING[pointer]=(rig.name,key,previous,now)
        elif old[1]!=now:
            _PENDING[pointer]=(rig.name,key,old[1],now)
    if _PENDING and not bpy.app.timers.is_registered(process_pending):
        bpy.app.timers.register(process_pending,first_interval=0.0)

@persistent
def begin_evaluation(*args):
    global _SKIP
    _SKIP+=1
    _PENDING.clear()

@persistent
def end_evaluation(*args):
    global _SKIP
    _SKIP=max(0,_SKIP-1)
    reset()

@persistent
def reload_runtime(*args):
    global _SKIP
    _SKIP=0
    reset()

def install():
    # Replace only earlier instances of this exact ReSource handler.
    pairs=[(bpy.app.handlers.depsgraph_update_post,observe_switches),
           (bpy.app.handlers.frame_change_pre,begin_evaluation),
           (bpy.app.handlers.frame_change_post,end_evaluation),
           (bpy.app.handlers.undo_pre,begin_evaluation),
           (bpy.app.handlers.undo_post,end_evaluation),
           (bpy.app.handlers.redo_pre,begin_evaluation),
           (bpy.app.handlers.redo_post,end_evaluation),
           (bpy.app.handlers.load_post,reload_runtime)]
    for handlers,fn in pairs:
        for old in list(handlers):
            if getattr(old,'_resource_runtime',None)==_RUNTIME_MARKER:
                old_timer=getattr(old,'_resource_timer',None)
                if old_timer and bpy.app.timers.is_registered(old_timer):
                    bpy.app.timers.unregister(old_timer)
                handlers.remove(old)
        fn._resource_runtime=_RUNTIME_MARKER
        fn._resource_timer=process_pending
        handlers.append(fn)
    reset()


def uninstall():
    global _SKIP,_BUSY
    if bpy.app.timers.is_registered(process_pending):
        bpy.app.timers.unregister(process_pending)
    for handlers in (bpy.app.handlers.depsgraph_update_post,bpy.app.handlers.frame_change_pre,
                     bpy.app.handlers.frame_change_post,bpy.app.handlers.undo_pre,
                     bpy.app.handlers.undo_post,bpy.app.handlers.redo_pre,
                     bpy.app.handlers.redo_post,bpy.app.handlers.load_post):
        for fn in list(handlers):
            if getattr(fn,'_resource_runtime',None)==_RUNTIME_MARKER and getattr(fn,'__module__',None)==__name__:
                handlers.remove(fn)
    _CACHE.clear();_PENDING.clear();_SKIP=0;_BUSY=False
