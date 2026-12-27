# SPDX-License-Identifier: GPL-3.0-or-later

import bpy
import blf
import json
import math
import textwrap
from mathutils import Matrix
from bpy.props import PointerProperty, EnumProperty, BoolProperty, StringProperty

# Exact names transcribed from the user's screenshots, including spelling/suffix exceptions.
REMOVE_BONES = frozenset('''
jx_c_delta jx_c_pov jx_c_camera def_c_hip
def_l_thigh def_l_knee def_l_ankle def_l_ball
def_r_thigh def_r_knee def_r_ankle def_r_ball
ik_pole_leg ik_pole_elbow ik_foot
ik_hand SettingsBone
def_c_spineB def_c_spineC def_c_neckA jx_c_neckB def_c_neckB def_c_head
def_fc_c_jaw_1 def_fc_c_jaw_2 def_fc_c_nose_1 def_fc_c_nose_2
def_fc_c_tongue_1 def_fc_c_tongue_2 def_fc_c_tongue_3
def_fc_l_botlip_1 def_fc_l_botlip_2 def_fc_l_botlip_3 def_fc_l_botlip_4
def_fc_l_brow_1 def_fc_l_brow_2 def_fc_l_brow_3
def_l_shoulder def_l_shoulderTwist def_l_shoulderMid def_l_elbowB
def_l_elbow def_l_forearm def_l_wrist ja_l_propHand def_l_outterwrist
def_l_finThumbA def_l_finThumbB def_l_finThumbC def_l_finThumbC_helper
def_l_finThumbB_helper def_l_finThumbmiddle_helper
def_l_finIndexA def_l_finIndexB def_l_finIndexC def_l_finIndexA_helper
def_l_finMidA def_l_finMidB def_l_finMidC def_l_finMidA_helper
def_l_finRingCarpal def_l_finRingA def_l_finRingB def_l_finRingC
def_l_finRingA_helper def_l_finPinkyA def_l_finPinkyB def_l_finPinkyC
def_r_clav def_r_shoulder def_r_shoulderMid def_r_elbow def_r_forearm
def_r_wrist ja_r_propHand def_r_finThumbA def_r_finThumbB
def_r_finThumbC def_r_finThumbC_helper def_r_finThumbB_helper def_r_finThumbmiddle_helper
def_r_finIndexA def_r_finIndexB def_r_finIndexC def_r_finIndexA_helper
def_r_finMidA def_r_finMidB def_r_finMidC def_r_finMidA_helper
def_r_finRingCarpal def_r_finRingA def_r_finRingB def_r_finRingC
def_r_finRingA_helper def_r_finPinkyA def_r_finPinkyB def_r_finPinkyC
def_r_outterwrist def_r_elbowB def_r_shoulderTwist
'''.split())
PREPARED = 'resource_weapon_upright_rest_v1'
BOUND = 'resource_weapon_binding_v1'
CONSTRAINT = 'ReSource Weapon Link'
# Merges made by 1.1.0 and earlier used this name; they are still recognised.
LEGACY_CONSTRAINTS = ('ReSource Weapon Child Of',)


def armature_poll(self, obj):
    return obj.type == 'ARMATURE'


def matrix_error(a, b):
    return max(abs(a[i][j] - b[i][j]) for i in range(4) for j in range(4))


def activate(context, obj, mode='OBJECT'):
    active = context.view_layer.objects.active
    if active and active.mode != 'OBJECT':
        bpy.ops.object.mode_set(mode='OBJECT')
    for selected in list(context.selected_objects):
        selected.select_set(False)
    obj.hide_set(False)
    obj.select_set(True)
    context.view_layer.objects.active = obj
    if mode != 'OBJECT':
        bpy.ops.object.mode_set(mode=mode)


def check_local(context, obj, label):
    if not obj or obj.type != 'ARMATURE' or obj.name not in context.view_layer.objects:
        raise ValueError(f'Choose a visible {label} armature in the current view layer.')
    if obj.library or obj.data.library or obj.data.users > 1:
        raise ValueError(f'{label}: use local, single-user armature data first.')
    if obj.hide_viewport or obj.hide_get():
        raise ValueError(f'{label} is hidden; unhide it before continuing.')
    # Uniform positive scale is supported; nonuniform scale/shear can change bone axes.
    loc, rot, scale = obj.matrix_world.decompose()
    if min(scale) <= 0 or max(scale) - min(scale) > 1e-5:
        raise ValueError(f'{label}: apply nonuniform or negative scale first.')
    rebuilt = Matrix.LocRotScale(loc, rot, scale)
    if matrix_error(rebuilt, obj.matrix_world) > 1e-5:
        raise ValueError(f'{label}: remove object shear first.')


def backup(context, obj):
    collection = bpy.data.collections.get('ReSource Weapon Backups')
    if collection is None:
        collection = bpy.data.collections.new('ReSource Weapon Backups')
        context.scene.collection.children.link(collection)
    clone = obj.copy()
    clone.data = obj.data.copy()
    clone.name = obj.name + '_before_weapon_tools'
    collection.objects.link(clone)
    clone.hide_render = True
    clone.hide_set(True)
    clone['resource_weapon_backup'] = True
    return clone


def backup_group(context, objects):
    copies = {obj: backup(context, obj) for obj in dict.fromkeys(objects)}
    for original, clone in copies.items():
        world = clone.matrix_world.copy()
        if clone.parent in copies:
            clone.parent = copies[clone.parent]
            clone.matrix_world = world
        for mod in clone.modifiers:
            if mod.type == 'ARMATURE' and mod.object in copies:
                mod.object = copies[mod.object]
        if clone.type == 'ARMATURE':
            for pb in clone.pose.bones:
                for constraint in pb.constraints:
                    if hasattr(constraint, 'target') and constraint.target in copies:
                        constraint.target = copies[constraint.target]
        if clone.animation_data:
            for fc in clone.animation_data.drivers:
                for variable in fc.driver.variables:
                    for target in variable.targets:
                        if target.id in copies:
                            target.id = copies[target.id]
    return copies


def prepare_rest(context, source, method='AUTO', keep_backups=True):
    # Perform destructive baking on disposable copies first. Validation failures
    # remove only those copies and leave the user's original data untouched.
    check_local(context, source, 'weapon')
    if source.get(PREPARED) or source.get(BOUND):
        raise ValueError('Already prepared or connected; preparation was not repeated.')
    meshes = [obj for obj in context.scene.objects if obj.type == 'MESH'
              and not obj.get('resource_weapon_backup')
              and any(m.type == 'ARMATURE' and m.object == source for m in obj.modifiers)]
    for obj in meshes:
        if obj.library or obj.data.library or obj.hide_get() or obj.hide_viewport:
            raise ValueError(f'{obj.name}: require a visible local weapon mesh.')
    for child in context.scene.objects:
        if child.parent == source and child not in meshes and not child.get('resource_weapon_backup'):
            raise ValueError(f'{child.name}: detach attached non-mesh objects before preparation.')
    objects = [source] + meshes
    copies = {}
    try:
        for obj in objects:
            clone = obj.copy()
            clone.data = obj.data.copy()
            clone.name = '_ReSource_Work_' + obj.name
            context.scene.collection.objects.link(clone)
            copies[obj] = clone
        for obj, clone in copies.items():
            world = obj.matrix_world.copy()
            if obj.parent in copies:
                clone.parent = copies[obj.parent]
            clone.matrix_world = world
            for mod in clone.modifiers:
                if mod.type == 'ARMATURE' and mod.object in copies:
                    mod.object = copies[mod.object]
        context.view_layer.update()
        count = _prepare_rest_inplace(context, copies[source], method, False)
        desired_worlds = {obj: clone.matrix_world.copy() for obj, clone in copies.items()}
        if keep_backups:
            backup_group(context, objects)
        # Commit validated static rest/mesh data without rebuilding custom rigs.
        for obj in objects:
            obj.data = copies[obj].data.copy()
            detach_animation(obj)
            obj.matrix_world = desired_worlds[obj]
        for pb in source.pose.bones:
            for constraint in list(pb.constraints):
                pb.constraints.remove(constraint)
            pb.matrix_basis = Matrix.Identity(4)
        source[PREPARED] = True
        source['resource_weapon_upright_method'] = method
        context.view_layer.update()
        return count
    finally:
        active = context.view_layer.objects.active
        if active in copies.values() and active.mode != 'OBJECT':
            bpy.ops.object.mode_set(mode='OBJECT')
        for clone in copies.values():
            data = clone.data
            bpy.data.objects.remove(clone, do_unlink=True)
            if data.users == 0:
                (bpy.data.armatures if isinstance(data, bpy.types.Armature) else bpy.data.meshes).remove(data)
        activate(context, source)


def detach_animation(obj):
    # Unlink from this object/data only; never delete an action shared elsewhere.
    for block in (obj, obj.data):
        animation = block.animation_data
        if animation:
            if animation.action:
                animation.action.use_fake_user = True
            for track in animation.nla_tracks:
                for strip in track.strips:
                    if strip.action:
                        strip.action.use_fake_user = True
            block.animation_data_clear()


def reference_turn_present(source):
    # The established neutral reference action rotates a root +90X.
    # Detect its evaluated root rotation, rather than applying a second +90X.
    if not source.animation_data or not source.animation_data.action:
        return False
    for bone in source.data.bones:
        if bone.parent is None and bone.name == 'jx_c_delta':
            angles = source.pose.bones[bone.name].matrix_basis.to_euler('XYZ')
            if abs(abs(angles.x) - math.pi / 2) < 1e-3 and abs(angles.y) < 1e-3 and abs(angles.z) < 1e-3:
                return True
    return False


def _prepare_rest_inplace(context, source, method='AUTO', keep_backups=True):
    check_local(context, source, 'weapon')
    if source.get(PREPARED):
        raise ValueError('This weapon already has an upright rest pose; preparation was not repeated.')
    if source.get(BOUND):
        raise ValueError('This weapon is already connected.')
    meshes = [obj for obj in context.scene.objects if obj.type == 'MESH'
              and any(mod.type == 'ARMATURE' and mod.object == source for mod in obj.modifiers)]
    for obj in meshes:
        mods = [m for m in obj.modifiers if m.type == 'ARMATURE' and m.object == source]
        if obj.library or obj.data.library or obj.data.shape_keys or len(mods) != 1 or obj.modifiers[0] != mods[0]:
            raise ValueError(f'{obj.name}: require local mesh without shape keys, with the weapon Armature modifier first.')
        if not mods[0].show_viewport or obj.parent_type == 'BONE':
            raise ValueError(f'{obj.name}: enable the Armature modifier and remove bone parenting first.')
        if obj.hide_get() or obj.hide_viewport:
            raise ValueError(f'{obj.name}: unhide the weapon mesh before preparation.')
    for child in context.scene.objects:
        if child.parent == source and child not in meshes and not child.get('resource_weapon_backup'):
            raise ValueError(f'{child.name}: detach attached non-mesh objects before preparing the weapon.')
    for obj in meshes:
        if obj.constraints or (obj.parent is not None and obj.parent != source):
            raise ValueError(f'{obj.name}: remove object constraints or external parents with transforms preserved first.')
    if source.constraints or source.parent:
        raise ValueError('Detach the weapon armature from object parents/constraints with transforms preserved first.')
    context.view_layer.update()
    turn = method == 'ROTATE' or (method == 'AUTO' and not reference_turn_present(source))
    rotation = Matrix.Rotation(math.pi / 2, 4, 'X') if turn else Matrix.Identity(4)
    depsgraph = context.evaluated_depsgraph_get()
    evaluated = source.evaluated_get(depsgraph)
    pose = {b.name: b.matrix.copy() for b in evaluated.pose.bones}
    source_world = evaluated.matrix_world.copy()
    worlds = {obj: obj.matrix_world.copy() for obj in meshes}
    if keep_backups:
        for obj in [source] + meshes:
            backup(context, obj)
    # Bake the displayed deformation before clearing the reference pose.
    for obj in meshes:
        activate(context, obj)
        if obj.data.users > 1:
            obj.data = obj.data.copy()
        modifier = next(m for m in obj.modifiers if m.type == 'ARMATURE' and m.object == source)
        settings = {key: getattr(modifier, key) for key in
                    ('name', 'use_vertex_groups', 'use_bone_envelopes', 'use_deform_preserve_volume', 'vertex_group', 'invert_vertex_group', 'use_multi_modifier', 'show_render', 'show_in_editmode', 'show_on_cage')}
        bpy.ops.object.modifier_apply(modifier=modifier.name)
        obj['resource_weapon_modifier_settings'] = json.dumps(settings)
    activate(context, source)
    detach_animation(source)
    source.matrix_world = source_world
    for pb in source.pose.bones:
        for constraint in list(pb.constraints):
            pb.constraints.remove(constraint)
    # Parent-before-child ensures the captured evaluated pose is retained.
    def depth(b):
        n = 0
        while b.parent:
            n += 1
            b = b.parent
        return n
    for pb in sorted(source.pose.bones, key=depth):
        pb.matrix = pose[pb.name]
        context.view_layer.update()
    activate(context, source, 'POSE')
    bpy.ops.pose.armature_apply(selected=False)
    activate(context, source)
    source.matrix_world = rotation @ source_world
    for obj in meshes:
        detach_animation(obj)
        obj.matrix_world = rotation @ worlds[obj]
    context.view_layer.update()
    # Bake object location, rotation and scale into the armature and mesh data.
    activate(context, source)
    for obj in meshes:
        obj.select_set(True)
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)
    for obj in meshes:
        settings = json.loads(obj['resource_weapon_modifier_settings'])
        mod = obj.modifiers.new(settings.pop('name'), 'ARMATURE')
        mod.object = source
        for key, value in settings.items():
            setattr(mod, key, value)
        activate(context, obj)
        # Keep its original first position, regardless of other modifier count.
        while obj.modifiers.find(mod.name) > 0:
            bpy.ops.object.modifier_move_up(modifier=mod.name)
        del obj['resource_weapon_modifier_settings']
    activate(context, source)
    context.view_layer.update()
    if source.animation_data or source.data.animation_data:
        raise RuntimeError('Animation data was not fully detached.')
    if any(matrix_error(pb.matrix, pb.bone.matrix_local) > 1e-4 for pb in source.pose.bones):
        raise RuntimeError('Rest-pose verification failed; use Undo or the hidden backups.')
    source[PREPARED] = True
    source['resource_weapon_upright_method'] = method
    return len(meshes)


def copy_bones(context, source, destination, names, ancestors):
    """Copy bones at their world rest, each under its nearest kept or destination-present ancestor."""
    transform = destination.matrix_world.inverted() @ source.matrix_world
    present = set(destination.data.bones.keys())
    activate(context, destination, 'EDIT')
    for name in names:
        original = source.data.bones[name]
        eb = destination.data.edit_bones.new(name)
        if eb.name != name:
            raise ValueError(f'Bone name collision: {name}')
        eb.head = (0, 0, 0)
        eb.tail = (0, 1, 0)
        eb.matrix = transform @ original.matrix_local
        eb.length = ((transform @ original.tail_local) - (transform @ original.head_local)).length
        eb.use_connect = False
        eb.use_deform = original.use_deform
        for key in original.keys():
            if key != '_RNA_UI':
                eb[key] = original[key]
    edit_bones = destination.data.edit_bones
    for name in names:
        parent = next((a for a in ancestors[name] if a in names or a in present), None)
        edit_bones[name].parent = edit_bones[parent] if parent else None
    activate(context, destination)


def _bind_weapon_inplace(context, source, engine, custom, keep_backups=True):
    for obj, label in ((source, 'weapon'), (engine, 'engine'), (custom, 'custom')):
        check_local(context, obj, label)
    if source == custom or engine == custom:
        raise ValueError('The Custom Armature must be a separate armature.')
    if source.get(BOUND):
        raise ValueError('Already connected; no duplicate bones or constraints were created.')
    if not source.get(PREPARED):
        raise ValueError('Run Step 1 first: upright rest pose with animation removed.')
    for obj in (engine, custom):
        if any(abs(v - 1.0) > 1e-5 for v in obj.matrix_world.to_scale()):
            raise ValueError(f'{obj.name}: apply object scale before merging; destination rig scale must be 1.')
    stale = merged_weapon_bones(engine) & set(source.data.bones.keys()) if engine != source else set()
    if stale:
        raise ValueError(f'{engine.name} already holds a merged weapon with: {", ".join(sorted(stale)[:8])}. Remove it first.')
    # Everything the destination rigs already have is stripped from the weapon.
    shared = REMOVE_BONES | shared_bones(source, engine, custom)
    remove = shared | unskinned_branches(context, source, shared)
    names = [b.name for b in source.data.bones if b.name not in remove]
    removed_count = len(source.data.bones) - len(names)
    if not names:
        raise ValueError('No weapon bones remain after the removal list.')
    reverse = custom.parent == engine or any(getattr(c, 'target', None) == engine for c in custom.constraints)
    if custom.animation_data:
        reverse = reverse or any(t.id == engine for fc in custom.animation_data.drivers for v in fc.driver.variables for t in v.targets)
    if reverse or any(c.target == engine for pb in custom.pose.bones for c in pb.constraints if hasattr(c, 'target')):
        raise ValueError('Custom Armature depends on the engine armature; review this reverse link before binding.')
    ancestors = {name: [a.name for a in source.data.bones[name].parent_recursive] for name in names}
    if keep_backups:
        backup_group(context, (source, engine, custom))
    # Delete the stripped bones, preserving surviving rest matrices.
    activate(context, source, 'EDIT')
    kept = {name: (source.data.edit_bones[name].matrix.copy(), source.data.edit_bones[name].length) for name in names}
    for eb in list(source.data.edit_bones):
        if eb.name in remove:
            source.data.edit_bones.remove(eb)
    for name, (matrix, length) in kept.items():
        eb = source.data.edit_bones[name]
        eb.use_connect = False
        eb.parent = None
        eb.matrix = matrix
        eb.length = length
    activate(context, source)
    # Both rigs keep the weapon hierarchy, so the hand and prop controllers carry the weapon.
    copy_bones(context, source, custom, names, ancestors)
    if engine != source:
        copy_bones(context, source, engine, names, ancestors)
    activate(context, engine, 'POSE')
    for name in names:
        if name == 'jx_c_start':
            continue
        # The deformation bone follows its controller in world space, as the arms bones do.
        pb = engine.pose.bones[name]
        constraint = pb.constraints.new('COPY_TRANSFORMS')
        constraint.name = CONSTRAINT
        constraint.target = custom
        constraint.subtarget = name
        constraint.owner_space = constraint.target_space = 'WORLD'
    context.view_layer.update()
    for name in names:
        if name == 'jx_c_start':
            continue
        error = matrix_error(engine.matrix_world @ engine.pose.bones[name].matrix,
                             custom.matrix_world @ custom.pose.bones[name].matrix)
        if error > 1e-4:
            raise RuntimeError(f'{name}: deformation bone does not follow its controller ({error:.6g}); use Undo or the hidden backups.')
    activate(context, engine)
    # Move the weapon skin to the merged engine bones without altering weights.
    for obj in context.scene.objects:
        if obj.type == 'MESH' and not obj.get('resource_weapon_backup'):
            for mod in obj.modifiers:
                if mod.type == 'ARMATURE' and mod.object == source:
                    mod.object = engine
            if engine != source and obj.parent == source and obj.parent_type == 'OBJECT':
                world = obj.matrix_world.copy()
                obj.parent = engine
                obj.matrix_world = world
    state = json.dumps({'engine': engine.name, 'custom': custom.name, 'bones': names})
    source[BOUND] = state
    if engine != source:
        source.hide_set(True)
        source.hide_render = True
    context.view_layer.update()
    activate(context, custom, 'POSE')
    return len(names), removed_count


def shared_bones(source, engine, custom):
    return {name for rig in (engine, custom) if rig != source for name in rig.data.bones.keys()}


def unskinned_branches(context, source, shared):
    """Bones of branches hanging off the shared body that no weapon mesh vertex is weighted to.

    The weapon rig carries the full first-person body; branches the arms rig lacks (cuffs, shields,
    head, helpers of another arms set) deform nothing on the weapon, while weapon parts are skinned.
    """
    weighted = set()
    for obj in context.scene.objects:
        if obj.type != 'MESH' or obj.get('resource_weapon_backup'):
            continue
        if not any(m.type == 'ARMATURE' and m.object == source for m in obj.modifiers):
            continue
        groups = {group.index: group.name for group in obj.vertex_groups}
        used = {element.group for vertex in obj.data.vertices for element in vertex.groups if element.weight > 0}
        weighted |= {groups[index] for index in used if index in groups}
    strip = set()
    for bone in source.data.bones:
        if bone.name in shared:
            continue
        root = bone
        while root.parent is not None and root.parent.name not in shared:
            root = root.parent
        branch = (root, *root.children_recursive)
        if not any(b.name in weighted and b.name not in shared for b in branch):
            strip.add(bone.name)
    return strip


def merged_weapon_bones(engine):
    names = (CONSTRAINT, *LEGACY_CONSTRAINTS)
    return {pb.name for pb in engine.pose.bones if any(c.name.startswith(names) for c in pb.constraints)}


def find_destination(context, source):
    """Return (engine, custom) of the arms rig in this view layer, or None."""
    def usable(obj):
        return (obj is not None and obj != source and obj.type == 'ARMATURE'
                and obj.name in context.view_layer.objects and not obj.get('resource_weapon_backup'))

    settings = context.scene.resource_weapon_tools
    if usable(settings.engine) and usable(settings.custom) and settings.engine != settings.custom:
        return settings.engine, settings.custom
    pairs = []
    for engine in filter(usable, context.view_layer.objects):
        targets = [c.target for pb in engine.pose.bones for c in pb.constraints
                   if getattr(c, 'target', None) != engine and usable(getattr(c, 'target', None))]
        if targets:
            pairs.append((engine, max(set(targets), key=targets.count)))
    active = context.view_layer.objects.active
    chosen = [pair for pair in pairs if active in pair] or pairs
    if len(chosen) > 1:
        raise ValueError('Several arms rigs found; select the one to merge into, or set it in ReSource Animation Tools.')
    return chosen[0] if chosen else None


def auto_merge(context, source):
    """Prepare and merge a freshly imported weapon. Returns None when there is nothing to merge into."""
    pair = find_destination(context, source)
    if pair is None:
        return None
    engine, custom = pair
    bones = set(source.data.bones.keys())
    if not bones & set(engine.data.bones.keys()):
        return None
    shared = REMOVE_BONES | shared_bones(source, engine, custom)
    if not bones & merged_weapon_bones(engine) and bones <= shared | unskinned_branches(context, source, shared):
        return None
    settings = context.scene.resource_weapon_tools
    if not source.get(PREPARED):
        prepare_rest(context, source, 'AUTO', settings.backups)
    added, removed = bind_weapon(context, source, engine, custom, settings.backups)
    settings.weapon, settings.engine, settings.custom = source, engine, custom
    return f'Merged {added} weapon bones into {engine.name}; stripped {removed}'


def bind_weapon(context, source, engine, custom, keep_backups=True):
    for obj, label in ((source, 'weapon'), (engine, 'engine'), (custom, 'custom')):
        check_local(context, obj, label)
    before = {obj: set(obj.data.bones.keys()) for obj in (source, engine, custom)}
    saved = source.data.copy()
    old_hidden, old_render, old_binding = source.hide_get(), source.hide_render, source.get(BOUND)
    mesh_links = []
    for obj in context.scene.objects:
        if obj.type == 'MESH' and not obj.get('resource_weapon_backup'):
            modifiers = [(m, m.object) for m in obj.modifiers if m.type == 'ARMATURE' and m.object == source]
            if modifiers or obj.parent == source:
                mesh_links.append((obj, modifiers, obj.parent, obj.parent_type, obj.parent_bone, obj.matrix_world.copy()))
    try:
        return _bind_weapon_inplace(context, source, engine, custom, keep_backups)
    except Exception:
        for obj in dict.fromkeys((custom, engine)):
            if obj == source:
                continue
            added = set(obj.data.bones.keys()) - before[obj]
            if added:
                activate(context, obj, 'EDIT')
                for name in added:
                    obj.data.edit_bones.remove(obj.data.edit_bones[name])
                activate(context, obj)
        if set(source.data.bones.keys()) != before[source] or any(
                c.name == CONSTRAINT and c.target == custom
                for pb in source.pose.bones for c in pb.constraints):
            activate(context, source)
            source.data = saved
            for pb in source.pose.bones:
                for constraint in list(pb.constraints):
                    if constraint.name == CONSTRAINT and constraint.target == custom:
                        pb.constraints.remove(constraint)
        for obj, modifiers, parent, parent_type, parent_bone, world in mesh_links:
            for modifier, target in modifiers:
                modifier.object = target
            obj.parent, obj.parent_type, obj.parent_bone = parent, parent_type, parent_bone
            obj.matrix_world = world
        source.hide_set(old_hidden)
        source.hide_render = old_render
        if old_binding is None:
            if BOUND in source:
                del source[BOUND]
        else:
            source[BOUND] = old_binding
        activate(context, source)
        context.view_layer.update()
        raise
    finally:
        if saved.users == 0:
            bpy.data.armatures.remove(saved)


def remove_humanoid_bones(context, source, keep_backups=True):
    check_local(context, source, 'weapon')
    if source.get(BOUND):
        raise ValueError('This armature is already merged; select an unmerged source.')
    if not source.get(PREPARED):
        raise ValueError('Bake rest pose first, then remove humanoid bones.')
    names = {b.name for b in source.data.bones if b.name in REMOVE_BONES}
    if not names:
        return 0
    if len(names) == len(source.data.bones):
        raise ValueError('Removal would leave no bones.')
    if keep_backups:
        backup(context, source)
    saved = source.data.copy()
    try:
        activate(context, source, 'EDIT')
        bones = source.data.edit_bones
        kept = {}
        for bone in bones:
            if bone.name in names:
                continue
            parent = bone.parent
            while parent and parent.name in names:
                parent = parent.parent
            kept[bone.name] = (bone.matrix.copy(), bone.length,
                               parent.name if parent else None,
                               bone.use_connect and bone.parent == parent)
        for name in names:
            bones.remove(bones[name])
        for name, (matrix, length, parent, connected) in kept.items():
            bone = bones[name]
            bone.use_connect = False
            bone.parent = bones.get(parent) if parent else None
            bone.matrix = matrix
            bone.length = length
            bone.use_connect = connected
        activate(context, source)
        context.view_layer.update()
        return len(names)
    except Exception:
        activate(context, source)
        changed = source.data
        source.data = saved
        if changed.users == 0:
            bpy.data.armatures.remove(changed)
        raise
    finally:
        if saved.users == 0:
            bpy.data.armatures.remove(saved)


class ResourceWeaponSettings(bpy.types.PropertyGroup):
    weapon: PointerProperty(name='New weapon armature', type=bpy.types.Object, poll=armature_poll)
    engine: PointerProperty(name='In-engine skeleton', type=bpy.types.Object, poll=armature_poll)
    custom: PointerProperty(name='Custom Armature', type=bpy.types.Object, poll=armature_poll)
    upright: EnumProperty(name='Upright pose', items=[
        ('AUTO', 'Auto: reference or +90 X', 'Use the reference action root rotation if present; otherwise rotate +90 degrees X'),
        ('CURRENT', 'Already upright', 'Bake the current evaluated pose without adding rotation'),
        ('ROTATE', 'Rotate +90 X', 'Bake the current pose and add +90 degrees about world X')], default='AUTO')
    backups: BoolProperty(name='Keep backups', description='Keep hidden copies of the original armature and meshes for recovery', default=True)
    last_message: StringProperty(name='Last result', default='')
    last_error: BoolProperty(default=False)


def show_failure(context, operator, error):
    message = str(error)
    settings = context.scene.resource_weapon_tools
    settings.last_message = message
    settings.last_error = True
    operator.report({'ERROR'}, message)
    if not bpy.app.background and context.window is not None:
        def draw(self, _context):
            for line in textwrap.wrap(message, width=66):
                self.layout.label(text=line)
            self.layout.label(text='Details remain in the ReSource panel.')
        context.window_manager.popup_menu(draw, title='Weapon rig operation failed', icon='ERROR')


def show_success(context, operator, message):
    settings = context.scene.resource_weapon_tools
    settings.last_message = message
    settings.last_error = False
    operator.report({'INFO'}, message)


class RESOURCE_OT_weapon_prepare(bpy.types.Operator):
    bl_idname = 'resource_weapon.prepare'
    bl_label = 'Bake rest pose'
    bl_description = 'Bake the upright pose, apply transforms and remove reference animation links'
    bl_options = {'REGISTER', 'UNDO'}
    def execute(self, context):
        settings = context.scene.resource_weapon_tools
        try:
            meshes = prepare_rest(context, settings.weapon, settings.upright, settings.backups)
        except Exception as error:
            show_failure(context, self, error)
            return {'CANCELLED'}
        show_success(context, self, f'Upright rest pose ready; {meshes} mesh(es) baked. Reference animation removed.')
        return {'FINISHED'}


class RESOURCE_OT_weapon_remove_humanoid(bpy.types.Operator):
    bl_idname = 'resource_weapon.remove_humanoid'
    bl_label = 'Remove Humanoid Bones'
    bl_description = 'Remove exact listed humanoid bone names from the prepared source only'
    bl_options = {'REGISTER', 'UNDO'}

    def execute(self, context):
        settings = context.scene.resource_weapon_tools
        try:
            count = remove_humanoid_bones(context, settings.weapon, settings.backups)
        except Exception as error:
            show_failure(context, self, error)
            return {'CANCELLED'}
        show_success(context, self, f'Removed {count} humanoid bones. Inspect the rig before merging.')
        return {'FINISHED'}


class RESOURCE_OT_weapon_connect(bpy.types.Operator):
    bl_idname = 'resource_weapon.connect'
    bl_label = 'Merge and bind'
    bl_description = 'Remove the bones the arms rig has or no weapon mesh uses, copy the rest into both rigs and link each deformation bone to its controller'
    bl_options = {'REGISTER', 'UNDO'}
    def execute(self, context):
        settings = context.scene.resource_weapon_tools
        try:
            count, removed = bind_weapon(context, settings.weapon, settings.engine or settings.weapon,
                                   settings.custom, settings.backups)
        except Exception as error:
            show_failure(context, self, error)
            return {'CANCELLED'}
        show_success(context, self, f'Removed {removed} listed bones; linked {count} weapon bones to their controllers.')
        return {'FINISHED'}


def wrapped_label(layout, context, text, inset=0):
    # Blender labels do not wrap. Measure pixels against the actual sidebar width,
    # including UI scale, rather than assuming a fixed number of characters.
    scale = context.preferences.system.ui_scale
    width = max(35.0 * scale, context.region.width - (56.0 + inset) * scale)
    font = 0
    blf.size(font, 11 * scale)
    line = ''
    for word in text.split():
        candidate = (line + ' ' + word).strip()
        if line and blf.dimensions(font, candidate)[0] > width:
            layout.label(text=line)
            line = ''
        # Also split long bone names/paths so they cannot overflow the panel.
        for character in word:
            candidate = line + character
            if line and blf.dimensions(font, candidate)[0] > width:
                layout.label(text=line)
                line = ''
            line += character
        line += ' '
    if line.strip():
        layout.label(text=line.strip())


CLASSES = (ResourceWeaponSettings, RESOURCE_OT_weapon_prepare, RESOURCE_OT_weapon_remove_humanoid, RESOURCE_OT_weapon_connect)

def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.Scene.resource_weapon_tools = PointerProperty(type=ResourceWeaponSettings)


def unregister():
    del bpy.types.Scene.resource_weapon_tools
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
