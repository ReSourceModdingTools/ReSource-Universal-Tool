# SPDX-License-Identifier: GPL-3.0-or-later
"""Export: the model, animation and rig in Blender as game files, or straight into a mod.

A model and its animations share 1 rig that is exported with them, so a mod needs nothing else. Everything
exported to a mod is kept in the user's local ReSource folder; the next export to that mod adds to it.
"""
import json
import os
import re
import shutil
import subprocess
import tempfile

import bpy
import numpy as np
from bpy.props import BoolProperty, EnumProperty, PointerProperty, StringProperty
from mathutils import Matrix

from . import bone_removal, game_materials, game_rigs, props
from .rig_export import (SOURCE_AXES, ExportError, Prepared, RigBone, controls, compile_rig, moved_by, prepare, read_rig,
                         rest_heads, rigs_for, saved_tool, signature, some, summary, verify)
from .props import armature_of, clean
from .weapon import wrapped_label

EXPORTS = os.path.join(os.path.dirname(game_rigs.STORE), 'blender-exports')
FACING = SOURCE_AXES.inverted()     # Blender's front (-Y) to the game's (+X)
CAMERA = 'jx_c_camera'
GAME = 'r5apex.exe'
DIGITS = ('Zero', 'One', 'Two', 'Three', 'Four', 'Five', 'Six', 'Seven', 'Eight', 'Nine')
SKINNED_TYPE = 4


# What to export

def subject(context):
    """(armature or None, its meshes) for the active object. A control rig stands for the armature it moves."""
    active = context.view_layer.objects.active
    if active is None:
        return None, []
    arm = active if active.type == 'ARMATURE' else armature_of(active) if active.type == 'MESH' else None
    shown = [ob for ob in context.view_layer.objects if ob.type == 'MESH' and ob.visible_get()]
    if arm is None:
        return None, [ob for ob in shown if (ob.select_get() or ob == active) and armature_of(ob) is None]
    driven = moved_by(arm)
    if len(driven) == 1:
        arm = driven[0]
    return arm, [ob for ob in shown if armature_of(ob) == arm]


# Model

class Frames:
    """Where the bones rest, in Blender and in the game."""

    def __init__(self, prepared, links=None):
        self.prepared, self.links = prepared, links     # links(mesh object): ({vertex group: bone}, bone for the rest)
        self.shapes = {}        # {mesh object: the exported vertices}, to compare a prop with the scene
        self.index = {bone.name.lower(): at for at, bone in enumerate(prepared.bones)}
        self.index.update({name: self.index[heir] for name, heir in prepared.heirs.items()})
        self.rest = rest_heads(prepared.bones)
        self.bind = [prepared.rest[bone.name.lower()] @ prepared.turn @ self.rest[at].inverted()
                     if bone.name.lower() in prepared.rest else None for at, bone in enumerate(prepared.bones)]
        # Bones that Blender does not have stand where their parent takes them.
        first = next(matrix for matrix in self.bind if matrix)
        for at, bone in enumerate(prepared.bones):
            if self.bind[at] is None:
                self.bind[at] = self.bind[bone.parent] if bone.parent >= 0 else first


def weights_of(mesh, ob, arm, frames, fallback):
    """(vertex, bone, weight) arrays, every vertex adding up to 1, and the number of vertices without a bone."""
    groups = {}
    if frames.links:
        groups, fallback = frames.links(ob)
    elif any(modifier.type == 'ARMATURE' for modifier in ob.modifiers):
        for group in ob.vertex_groups:
            bone = arm.data.bones.get(group.name)
            if bone and bone.use_deform:
                groups[group.index] = frames.index[group.name.lower()]
    vertices, bones, weights = [], [], []
    loose = 0
    for vertex in mesh.vertices:
        found = {}      # several groups can follow the same bone of a prop
        for entry in vertex.groups:
            if entry.group in groups and entry.weight > 0:
                found[groups[entry.group]] = found.get(groups[entry.group], 0) + entry.weight
        total = sum(found.values())
        if total <= 0:
            loose += bool(groups)
            found, total = {fallback: 1}, 1
        for bone, weight in found.items():
            vertices.append(vertex.index)
            bones.append(bone)
            weights.append(weight / total)
    return np.array(vertices), np.array(bones), np.array(weights), loose


def write_mesh(path, ob, arm, frames, names, graph):
    """1 mesh object in the game's rest pose. names: {material slot: name or None to leave its faces out}."""
    shown = ob.evaluated_get(graph)
    mesh = shown.to_mesh()
    try:
        mesh.calc_loop_triangles()
        triangles = [face for face in mesh.loop_triangles if names[min(face.material_index, len(names) - 1)]]
        if not triangles:
            return 0
        place = ob.matrix_world.copy() if arm is None else arm.matrix_world.inverted() @ shown.matrix_world
        if frames.prepared.space is not None:
            place = frames.prepared.space.inverted() @ shown.matrix_world
        elif arm is None:
            place.translation = (0, 0, 0)
        elif not frames.prepared.built_on_game:
            place = arm.matrix_world.to_3x3().to_4x4() @ place
        fallback = 0
        if arm is not None and shown.parent_type == 'BONE' and ob.parent == arm:
            fallback = frames.index[ob.parent_bone.lower()]
        vertex, bone, weight, loose = weights_of(mesh, ob, arm, frames, fallback)
        # The game moves the finished vertices from its own rest pose. This undoes that for Blender's rest
        # pose, so the model looks the same in both, also when 1 is an A-pose and the other a T-pose.
        bind = np.array([matrix @ Matrix() for matrix in frames.bind], np.float64)
        blend = np.zeros((len(mesh.vertices), 4, 4))
        np.add.at(blend, vertex, bind[bone] * weight[:, None, None])
        source = np.array(SOURCE_AXES)
        points = np.empty(len(mesh.vertices) * 3)
        mesh.vertices.foreach_get('co', points)
        points = np.c_[points.reshape(-1, 3), np.ones(len(mesh.vertices))]
        points = np.einsum('vij,vj->vi', np.linalg.inv(blend), points @ np.array(place).T) @ source.T
        frames.shapes[ob] = points[:, :3], vertex, bone, weight
        normals = np.empty(len(mesh.loops) * 3)
        mesh.corner_normals.foreach_get('vector', normals)
        normals = normals.reshape(-1, 3) @ np.linalg.inv(np.array(place)[:3, :3])
        corner = np.empty(len(mesh.loops), np.int32)
        mesh.loops.foreach_get('vertex_index', corner)
        normals = np.einsum('vji,vj->vi', blend[corner][:, :3, :3], normals) @ source[:3, :3].T
        normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-12)
        uv = np.zeros(len(mesh.loops) * 2)
        if mesh.uv_layers.active:
            mesh.uv_layers.active.uv.foreach_get('vector', uv)
        uv = uv.reshape(-1, 2)
        links = [[] for _ in mesh.vertices]
        for at, joint, amount in zip(vertex.tolist(), bone.tolist(), weight.tolist()):
            links[at].append((joint, amount))
        tails = [f'{len(entry)} ' + ' '.join(f'{joint} {amount:.6f}' for joint, amount in entry) for entry in links]
        heads = [f'{max(entry, key=lambda link: link[1])[0]} {x:.6f} {y:.6f} {z:.6f}'
                 for entry, (x, y, z, _) in zip(links, points.tolist())]
        normals, uv, corner = normals.tolist(), uv.tolist(), corner.tolist()
        mirrored = place.determinant() < 0
        with open(path, 'w', encoding='ascii', newline='\n') as stream:
            stream.write('\n'.join(skeleton_lines(frames.prepared.bones, [frames.prepared.bones])) + '\ntriangles\n')
            for face in triangles:
                stream.write(names[min(face.material_index, len(names) - 1)] + '\n')
                for loop in reversed(face.loops) if mirrored else face.loops:
                    at = corner[loop]
                    stream.write(f'{heads[at]} {normals[loop][0]:.6f} {normals[loop][1]:.6f} {normals[loop][2]:.6f} '
                                 f'{uv[loop][0]:.6f} {uv[loop][1]:.6f} {tails[at]}\n')
            stream.write('end\n')
        return loose
    finally:
        shown.to_mesh_clear()


def skeleton_lines(bones, frames):
    """Text of a skeleton and its poses. frames: per frame the bones with their local transforms."""
    lines = ['version 1', 'nodes', *(f'{at} "{bone.name}" {bone.parent}' for at, bone in enumerate(bones)), 'end', 'skeleton']
    back = SOURCE_AXES.inverted()
    for time, frame in enumerate(frames):
        lines.append(f'time {time}')
        for at, bone in enumerate(frame):
            local = SOURCE_AXES @ bone.local @ back
            lines.append(f'{at} ' + ' '.join(f'{value:.7g}' for value in (*local.translation, *local.to_euler('XYZ'))))
    return [*lines, 'end']


def export_model(context, tool, arm, meshes, frames, folder, stem, cd, choose, collision):
    """Compiles mdl/<stem>, with collision that moves with the bones if asked. choose(material, mesh) -> (name, GUID or '-') or None for faces to leave out."""
    # Edits made in Edit Mode only reach the mesh when it is left.
    for ob in meshes:
        if ob.mode == 'EDIT':
            ob.update_from_editmode()
    lines, materials, loose = [], {}, 0
    pose = arm.data.pose_position if arm else None
    if arm:
        arm.data.pose_position = 'REST'
    try:
        context.view_layer.update()
        graph = context.evaluated_depsgraph_get()
        for number, ob in enumerate(meshes):
            slots = [slot.material for slot in ob.material_slots] or [None]
            names = []
            for material in slots:
                chosen = choose(material, ob)
                names.append(chosen[0] if chosen else None)
                if chosen:
                    materials[chosen[0]] = chosen[1]
            path = os.path.join(folder, f'mesh{number}.smd')
            loose += write_mesh(path, ob, arm, frames, names, graph)
            if os.path.isfile(path):
                lines.append(f'$body "{clean(ob.name, "mesh")[:48]}_{number}" "mesh{number}.smd"')
    finally:
        if arm:
            arm.data.pose_position = pose
            context.view_layer.update()
    if not lines:
        raise ExportError('The meshes have no faces to export')
    source = os.path.join(folder, 'model.qc')
    with open(source, 'w', encoding='utf-8', newline='\n') as stream:
        stream.write('\n'.join([f'$modelname "{stem}.mdl"', f'$cdmaterials "{cd}"', *lines,
                                *(f'$material "{name}" {guid} {SKINNED_TYPE}' for name, guid in materials.items()), '']))
    files = compiled(tool, 'compile', source, os.path.join(folder, 'model'), 'model',
                     *(('--bvh', 'bones') if collision else ()))
    return [path for path in files if path.endswith(('.rmdl', '.vg', '.phy'))], loose


# Animation

def is_first_person(scene, arm):
    camera = scene.camera
    return bool(camera and camera.parent and camera.parent_type == 'BONE' and arm.data.bones.get(camera.parent_bone)
                and (camera.parent == arm or any(camera.parent == rig for rig, _ in controls(arm).values())))


def sample(scene, arm, frames, first_person):
    """Every frame of the scene as the bones' final pose, whatever moves them. Also the bones that are scaled."""
    prepared, scaled = frames.prepared, set()
    names = [(at, arm.data.bones.get(bone.name) or next(
        (own for own in arm.data.bones if own.name.lower() == bone.name.lower()), None)) for at, bone in enumerate(prepared.bones)]
    before = scene.frame_current, scene.frame_subframe
    result, start = [], None
    try:
        for frame in range(scene.frame_start, scene.frame_end + 1):
            scene.frame_set(frame)
            shown = arm.evaluated_get(bpy.context.evaluated_depsgraph_get())
            world = shown.matrix_world
            turned = world.to_3x3().to_4x4() if not prepared.built_on_game else world.to_quaternion().to_matrix().to_4x4()
            size = 1 if not prepared.built_on_game else sum(abs(value) for value in world.to_scale()) / 3
            if start is None:
                start = world.translation.copy()
                if first_person:
                    camera = arm.data.bones.get(CAMERA) or arm.data.bones[scene.camera.parent_bone]
                    start += turned.to_3x3() @ camera.head_local * size
            place = Matrix.Translation((world.translation - start) / size) @ turned
            posed = []
            for at, own in names:
                bone = prepared.bones[at]
                if own:
                    matrix = place @ shown.pose.bones[own.name].matrix
                    if any(abs(value - 1) > 0.01 for value in shown.pose.bones[own.name].matrix.to_scale()):
                        scaled.add(own.name)
                    matrix = Matrix.LocRotScale(matrix.translation, matrix.to_quaternion(), None)
                    posed.append(FACING @ matrix @ prepared.turn)
                elif bone.parent >= 0:
                    posed.append(posed[bone.parent] @ bone.local)
                else:
                    posed.append(FACING @ place @ frames.bind[at] @ frames.rest[at])
            result.append([RigBone(bone.name, bone.parent,
                                   posed[bone.parent].inverted() @ posed[at] if bone.parent >= 0 else posed[at])
                           for at, bone in enumerate(prepared.bones)])
    finally:
        scene.frame_set(before[0], subframe=before[1])
    return result, sorted(scaled)


def export_animation(tool, scene, prepared, poses, folder, stem, name, loop):
    """Compiles the rig animrig/<stem> with 1 animation. Returns (rig file, animation file)."""
    with open(os.path.join(folder, 'skeleton.smd'), 'w', encoding='ascii', newline='\n') as stream:
        stream.write('\n'.join([*skeleton_lines(prepared.bones, [prepared.bones]), '']))
    with open(os.path.join(folder, 'animation.smd'), 'w', encoding='ascii', newline='\n') as stream:
        stream.write('\n'.join([*skeleton_lines(prepared.bones, poses), '']))
    if prepared.original[0]:
        shutil.copyfile(prepared.original[0], os.path.join(folder, 'original.rrig'))
    source = os.path.join(folder, 'animation.qc')
    with open(source, 'w', encoding='utf-8', newline='\n') as stream:
        stream.write(f'$modelname "{stem}.mdl"\n$rig "skeleton.smd"\n'
                     + ('$append "original.rrig"\n' if prepared.original[0] else '')
                     + f'$sequence "{name}" "animation.smd" {{ fps {scene.render.fps / scene.render.fps_base:g}'
                     + (' loop' if loop else '') + ' }\n')
    files = compiled(tool, 'compile-animation', source, os.path.join(folder, 'animation'), 'animation')
    return (next(path for path in files if path.endswith('.rrig')),
            next(path for path in files if path.endswith('.rseq')))


def compiled(tool, command, source, output, what, *options):
    target = ('--target', 'apex-s3') if command == 'compile' else ()
    result = game_rigs.run(tool, 'studio', command, *target, *options, '--out', output, source)
    files = [os.path.join(root, file) for root, _, names in os.walk(output) for file in names]
    if result.returncode or not files:
        raise ExportError(f'ReSource could not build the {what}: ' + last_line(result))
    return files


def last_line(result):
    lines = (result.stderr or result.stdout).strip().splitlines()
    return lines[-1] if lines else 'no message'


# Mods

class Mod:
    """A mod made here: its folder, its id and what it holds."""

    def __init__(self, title):
        self.title = title.strip()
        self.name = clean(self.title, 'Animation')
        self.folder = 'Blender_' + self.name
        self.store = os.path.join(EXPORTS, self.folder)
        self.assets = os.path.join(self.store, 'assets')
        self.record = os.path.join(self.store, 'made.json')
        self.rigs = game_rigs.load(self.record, {}).get('rigs', {})
        # The game skips a mod with a number in its id.
        words = ''.join(part[:1].upper() + part[1:] for part in self.name.split('_'))
        self.id = 'Blender.' + ''.join(DIGITS[int(letter)] if letter.isdigit() else letter for letter in words)

    def save(self):
        with open(self.record, 'w', encoding='utf-8', newline='\n') as stream:
            json.dump({'title': self.title, 'rigs': self.rigs}, stream, indent=1)


def made_folders():
    return {entry.name.lower() for entry in os.scandir(EXPORTS)} if os.path.isdir(EXPORTS) else set()


def asset_files(assets):
    """Path in the game: (type, file) of everything in an assets folder."""
    kinds = {'.rmdl': 'mdl_', '.rrig': 'arig', '.rseq': 'aseq', '.json': 'matl', '.dds': 'txtr'}
    found = {}
    for root, folders, files in os.walk(assets):
        folders.sort()
        for file in sorted(files):
            stem, ending = os.path.splitext(os.path.relpath(os.path.join(root, file), assets).replace('\\', '/'))
            if ending in kinds:
                found[stem + (ending if ending in ('.rmdl', '.rrig', '.rseq') else '.rpak')] = kinds[ending]
    return found


def pack(tool, mod, output):
    """Builds the finished mod folder."""
    packer = os.path.join(os.path.dirname(os.path.dirname(tool)), 'modules', 'RePackage', 'repackage', 'bin', 'RePackage.exe')
    if not os.path.isfile(packer):
        raise ExportError(f'RePackage is missing: {packer}')
    pak = f'blender_{mod.name.lower()}'
    client, server = (os.path.join(output, 'paks', name) for name in ('Win64', 'Win64_server'))
    entries = []
    for path, kind in asset_files(mod.assets).items():
        entry = {'_type': kind, '_path': path}
        rig = mod.rigs.get(os.path.splitext(path.partition('/')[2])[0], {})
        if kind == 'arig':
            entry['$sequences'] = sorted(rig.get('animations', {}).values())
        if kind == 'mdl_':
            entry['$animrigs'] = ['animrig/' + os.path.splitext(path.partition('/')[2])[0] + '.rrig']
        entries.append(entry)
    order = ('txtr', 'matl', 'aseq', 'arig', 'mdl_')
    entries.sort(key=lambda entry: order.index(entry['_type']))
    os.makedirs(client)
    os.makedirs(server)
    build = os.path.join(os.path.dirname(output), 'build.json')
    with open(build, 'w', encoding='utf-8', newline='\n') as stream:
        json.dump({'version': 8, 'name': pak, 'assetsDir': mod.assets, 'outputDir': client, 'keepDevOnly': True,
                   'streamFileMandatory': f'paks/Win64/{pak}.starpak',
                   'streamFileOptional': f'paks/Win64/{pak}.opt.starpak', 'files': entries}, stream)
    result = game_rigs.run(packer, build)
    if result.returncode or not os.path.isfile(os.path.join(client, pak + '.rpak')):
        raise ExportError('The files could not be packed: ' + last_line(result))
    for file in os.listdir(client):
        if not file.endswith(('.rpak', '.starpak')):
            os.remove(os.path.join(client, file))
    shutil.copyfile(os.path.join(client, pak + '.rpak'), os.path.join(server, pak + '.rpak'))
    for folder in (client, server):
        with open(os.path.join(folder, 'preload.rson'), 'w', encoding='utf-8', newline='\n') as stream:
            stream.write(f'Paks:\n[\n    {pak}.rpak\n]\n')
    fields = {'id': mod.id, 'name': mod.title.replace('"', "'"), 'author': 'Blender', 'version': '1.0.0',
              'description': 'Exported from Blender'}
    with open(os.path.join(output, 'mod.vdf'), 'w', encoding='utf-8', newline='\n') as stream:
        stream.write('"Mod"\n{\n' + ''.join(f'\t"{key}"\t\t"{value}"\n' for key, value in fields.items()) + '}\n')


def install(tool, game, mod, output):
    result = game_rigs.run(tool, 'redeploy', 'install', '--source', output, '--game', game, '--folder', mod.folder, '--replace')
    try:
        answer = json.loads(result.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        answer = {}
    if result.returncode or not answer.get('ok'):
        problems = [entry['message'] for entry in answer.get('errors', [])]
        if any(f'[WinError {code}]' in problem for problem in problems for code in (5, 32)):
            raise ExportError(f'A file of {mod.folder} is in use. Close the game or the program that has it open, then export again')
        raise ExportError('The mod was not installed: ' + ('; '.join(problems) or last_line(result)))


def launch_options(tool):
    """ReSource Universal Tool's own launch options, with the user's change to them."""
    root = os.path.dirname(os.path.dirname(tool))
    workspace = os.environ.get('RUT_WORKSPACE') or root + ' Workspace'
    normal = game_rigs.load(os.path.join(root, 'foundation', 'profiles', 'universal-settings-defaults.json'), {})
    own = game_rigs.load(os.path.join(workspace, 'universal-settings.json'), {}).get('gameLaunchOptions')
    return normal['settings']['gameLaunchOptions']['default'] if own is None else own


def launch(tool, game):
    subprocess.Popen(f'"{os.path.join(game, GAME)}" {launch_options(tool)}', cwd=game, close_fds=True,
                     creationflags=getattr(subprocess, 'DETACHED_PROCESS', 0))


# The whole export

def place(source, assets, path):
    target = os.path.join(assets, *path.split('/'))
    os.makedirs(os.path.dirname(target), exist_ok=True)
    shutil.copyfile(source, target)


def blend_name():
    return os.path.splitext(os.path.basename(bpy.data.filepath))[0]


class Export:
    """1 export of the active armature (or of selected meshes without one) into an assets folder."""

    def __init__(self, context, settings, tool, game, title, rigs):
        self.context, self.settings, self.tool, self.game = context, settings, tool, game
        self.rigs, self.lines = rigs, []
        self.space = f'blender/{clean(title, "Animation")}'.lower()
        self.made = {}
        self.new, self.dropped, self.simplified, self.elsewhere = [], [], [], []
        self.mods, self.lost = set(), []
        self.library, self.loose = None, 0
        self.arm, self.meshes = subject(context)
        self.props = list(context.scene.resource_props.items) if settings.props else []
        # A prop is a model of its own, so it is not in the model of the armature too.
        held = {entry.mesh for prop in self.props for entry in prop.meshes}
        self.meshes = [ob for ob in self.meshes if ob not in held]
        if not (settings.model or settings.animation):
            return
        if self.arm is None and not self.meshes:
            raise ExportError('Select an armature or a mesh')
        self.object = clean((self.arm or self.meshes[0]).name, 'model')
        self.stem = f'{self.space}/{self.object}'.lower()

    def material(self, library, assets, material, mesh):
        name = material.name if material else ''
        if name in self.made:
            return self.made[name]
        short = clean(name.replace('\\', '/').rsplit('/', 1)[-1], 'no_material').lower()
        if short.startswith('tools'):
            self.dropped.append(name)
            chosen = None
        elif found := library.find(name) if name else None:
            chosen = found.name + game_materials.SKINNED, found.guid
            if found.pack[0] == 1:
                parts = found.pack[1].split('/')
                self.mods.add(parts[len(parts) - 1 - parts[::-1].index('mods') + 1])
            elif found.pack[0]:
                self.elsewhere.append(f'{short} ({os.path.basename(found.pack[1])})')
        else:
            taken = {value[0] for value in self.made.values() if value}
            home = f'models/{self.space}/'
            title, number = short.removesuffix(game_materials.SKINNED), 2
            while home + title + game_materials.SKINNED in taken:
                title, number = f'{short}_{number}', number + 1
            look = game_materials.make(material, home + title, assets, self.tool, self.game)
            self.new.append(short if name else f'{mesh.name} without a material')
            self.lost += look.missing
            if look.approximate:
                self.simplified.append(short)
            # The game finds materials by their whole path.
            chosen = home + title + game_materials.SKINNED, '-'
        self.made[name] = chosen
        return chosen

    def run(self, assets):
        if self.settings.model or self.settings.animation:
            self.main(assets)
        if self.props:
            self.export_props(assets)
        if self.library:
            self.notes()

    def model(self, assets, folder, arm, meshes, frames, collision):
        self.library = self.library or game_materials.Library(self.tool, self.game, made_folders())
        files, loose = export_model(self.context, self.tool, arm, meshes, frames, folder, self.stem, f'models/{self.space}',
                                    lambda material, mesh: self.material(self.library, assets, material, mesh), collision)
        self.loose += loose
        for path in files:
            place(path, assets, f'mdl/{self.stem}{os.path.splitext(path)[1]}')

    def export_props(self, assets):
        """Every prop as a set that belongs together: its model, its rig and its animation."""
        scene, settings = self.context.scene, self.settings
        name = self.animation_name()
        taken = {self.stem} if settings.model or settings.animation else set()
        with props.at_rest(self.context, self.props):
            plans = props.plans(self.props, self.tool)
            for plan in plans:
                plan.stem = f'{self.space}/{clean(plan.name, "prop")}'.lower()
                if plan.stem in taken:
                    raise ExportError(f'2 exports would be called {plan.name}. Give the prop another name')
                taken.add(plan.stem)
                plan.frames = Frames(plan.prepared, plan.links)
        poses = props.sample(self.context, plans)
        for plan, (frames, shapes) in zip(plans, poses):
            self.stem = plan.stem
            with tempfile.TemporaryDirectory(prefix='resource_prop_') as folder:
                rig, sequence = export_animation(self.tool, scene, plan.prepared, frames, folder, self.stem, name, settings.loop)
                verify(plan.prepared, rig)
                with props.at_rest(self.context, self.props):
                    self.model(assets, folder, None, plan.meshes, plan.frames, False)
                found = props.compare(self.tool, plan, rig, sequence, shapes, os.path.join(folder, 'check'), scene.frame_start)
                path = f'animseq/{self.stem}/{name}.rseq'
                place(sequence, assets, path)
                self.animation = name, path
                self.keep_rig(rig, assets, True)
            self.lines += [f'Prop {plan.name}: mdl/{self.stem}.rmdl', f'Its animation: {path}, {len(frames)} frames',
                           *plan.lines, found]

    def animation_name(self):
        return clean(self.settings.animation_name or blend_name(), 'animation').lower()

    def main(self, assets):
        settings, arm = self.settings, self.arm
        model = settings.model and bool(self.meshes)
        animation = settings.animation and arm is not None
        if arm is None:
            prepared = still_rig()
        else:
            prepared = prepare(arm, self.tool, animation and not settings.model and settings.respawn_only,
                               settings.respawn_rig)
            prepared, removed = bone_removal.from_rig(prepared, settings.remove_bones)
        if settings.model and not self.meshes and not animation:
            raise ExportError(f'No visible mesh belongs to {arm.name}')
        frames = Frames(prepared)
        with tempfile.TemporaryDirectory(prefix='resource_export_') as folder:
            if animation:
                rig = self.animate(prepared, frames, assets, folder)
            else:
                rig = compile_rig(self.tool, prepared.original[0], prepared.bones, self.stem, folder)
                verify(prepared, rig)
            self.keep_rig(rig, assets, animation)
            if model:
                self.model(assets, folder, arm, self.meshes, frames, settings.collision)
                self.lines.insert(0, f'Model: mdl/{self.stem}.rmdl')
                if settings.collision:
                    self.lines.append('Collision: moves with the bones. Spawn it with SOLID_VPHYSICS')
        if settings.model and not model:
            self.lines.append(f'No model: no visible mesh belongs to {arm.name}')
        if arm is not None:
            self.lines += [f'Rig: {summary(prepared)}', *removed]

    def animate(self, prepared, frames, assets, folder):
        scene, settings = self.context.scene, self.settings
        name = self.animation_name()
        first_person = settings.view == 'FIRST' or settings.view == 'AUTO' and is_first_person(scene, self.arm)
        if first_person and not (self.arm.data.bones.get(CAMERA) or is_first_person(scene, self.arm)):
            raise ExportError(f'First person needs a bone called {CAMERA}')
        poses, scaled = sample(scene, self.arm, frames, first_person)
        rig, sequence = export_animation(self.tool, scene, prepared, poses, folder, self.stem, name, settings.loop)
        verify(prepared, rig)
        path = f'animseq/{self.stem}/{name}.rseq'
        place(sequence, assets, path)
        self.animation = name, path
        self.lines.append(f"Animation: {path}, {len(poses)} frames, {'first' if first_person else 'third'} person")
        if scaled:
            self.lines.append(f'Bone scale is not exported: {some(scaled)}')
        return rig

    def keep_rig(self, rig, assets, animation):
        """The rig of this export. Animations made on an older version of it no longer fit and are taken out."""
        path = os.path.join(assets, 'animrig', *self.stem.split('/')) + '.rrig'
        known = self.rigs.setdefault(self.stem, {'animations': {}})
        if os.path.isfile(path) and signature(read_rig(path).bones) != signature(read_rig(rig).bones):
            old = [name for name in known['animations'] if not (animation and name == self.animation[0])]
            if old:
                for name in old:
                    file = os.path.join(assets, *known['animations'].pop(name).split('/'))
                    if os.path.isfile(file):
                        os.remove(file)
                self.lines.append(f'The rig changed, export these animations again: {some(old)}')
        place(rig, assets, f'animrig/{self.stem}.rrig')
        if animation:
            known['animations'][self.animation[0]] = self.animation[1]

    def notes(self):
        found = len([value for value in self.made.values() if value]) - len(self.new)
        self.lines.append(f'Materials: {found} from the game, {len(self.new)} new')
        if self.new:
            self.lines.append(f'New: {some(self.new)}')
        if self.lost:
            self.lines.append(f'Images missing on disk, a plain color was used: {some(self.lost)}. '
                              'File > External Data > Find Missing Files brings them back')
        if self.simplified:
            self.lines.append(f'Mixed from several nodes, only 1 image was used: {some(self.simplified)}')
        if self.mods:
            self.lines.append(f'Uses materials of these mods, keep them on: {some(sorted(self.mods))}')
        if self.elsewhere:
            self.lines.append(f'Only shown in levels that load their pack: {some(self.elsewhere)}')
        if self.dropped:
            self.lines.append(f'Left out, invisible in the game: {some(self.dropped)}')
        if self.loose:
            self.lines.append(f'{self.loose} vertices had no weights and follow the first bone')


def still_rig():
    """1 bone for a mesh without an armature."""
    return Prepared([RigBone('root', -1, Matrix())], {'root': ''}, [], (None, None),
                    {'root': FACING.inverted() @ Matrix() @ SOURCE_AXES.inverted()}, SOURCE_AXES, False)


def export(context, settings, start_game=False):
    tool = saved_tool()
    if not os.path.isfile(tool):
        raise ExportError('Choose resource_universal.exe first')
    if settings.props and not context.scene.resource_props.items:
        raise ExportError('Add a prop first: select its mesh and press Add Prop')
    if not (settings.model or settings.animation or settings.props):
        raise ExportError('Tick Model, Animation or Props')
    scene = context.scene
    before = scene.frame_current, scene.frame_subframe
    try:
        # An animated armature object turns its rest pose too: always read it on the same frame, wherever the playhead is.
        scene.frame_set(scene.frame_start)
        game = game_rigs.game_folder(tool)
        if settings.target == 'FOLDER' and not start_game:
            return to_folder(context, settings, tool, game)
        return to_mod(context, settings, tool, game, start_game)
    except game_rigs.GameError as error:
        raise ExportError(str(error)) from error
    finally:
        scene.frame_set(before[0], subframe=before[1])


def to_folder(context, settings, tool, game):
    target = bpy.path.abspath(settings.folder)
    if not settings.folder or not os.path.isdir(target):
        raise ExportError('Choose a folder first')
    with tempfile.TemporaryDirectory(prefix='resource_files_') as assets:
        work = Export(context, settings, tool, game, blend_name(), {})
        work.run(assets)
        shutil.copytree(assets, target, dirs_exist_ok=True)
    return [f'Saved in {target}', *work.lines]


def to_mod(context, settings, tool, game, start_game):
    title = settings.mod_name if settings.target == 'NAMED' else blend_name() or 'Animation'
    if not title.strip():
        raise ExportError('Give the mod a name first')
    mod = Mod(title)
    place_in_game = os.path.join(game, 'mods', mod.folder)
    if os.path.isdir(place_in_game) and not os.path.isfile(mod.record):
        raise ExportError(f'The game already has a mod called {mod.folder} that was not made here. Choose another name')
    os.makedirs(EXPORTS, exist_ok=True)
    # Worked out beside the kept files, which are only replaced once the mod is installed.
    with tempfile.TemporaryDirectory(prefix='resource_mod_', dir=os.path.dirname(EXPORTS)) as folder:
        kept, mod.assets = mod.assets, os.path.join(folder, 'assets')
        if os.path.isdir(kept):
            shutil.copytree(kept, mod.assets)
        else:
            os.makedirs(mod.assets)
        work = Export(context, settings, tool, game, mod.name, mod.rigs)
        work.run(mod.assets)
        output = os.path.join(folder, 'mod')
        pack(tool, mod, output)
        install(tool, game, mod, output)
        shutil.rmtree(kept, ignore_errors=True)
        os.makedirs(mod.store, exist_ok=True)
        shutil.copytree(mod.assets, kept)
        mod.save()
    if start_game:
        launch(tool, game)
    return [f'Installed as {mod.folder}' + (', the game is starting' if start_game else ''), *work.lines]


# Panel

class RESOURCE_OT_pick_removed_bones(props.BonePicker, bpy.types.Operator):
    bl_idname = 'resource.pick_removed_bones'
    bl_description = 'Click bones, or the parts of a mesh that they move, to remove them from the animation or keep them'

    chosen_note = 'removed'

    @classmethod
    def ready(cls, context):
        return subject(context)[0] is not None

    def keep(self, context):
        self.only = subject(context)[0]
        return context.scene.resource_game_export.remove_bones

    def restore(self, context, kept):
        context.scene.resource_game_export.remove_bones = kept

    def is_chosen(self, context, arm, name):
        chosen = bone_removal.names(context.scene.resource_game_export.remove_bones)
        return arm == self.only and name.lower() in {other.lower() for other in chosen}

    def click(self, context, arm, name):
        settings = context.scene.resource_game_export
        settings.remove_bones = bone_removal.toggled(settings.remove_bones, name)


def fitting_rigs(_settings, context, typed):
    arm = subject(context)[0]
    try:
        return [title for title in rigs_for(arm, saved_tool()) if typed.lower() in title.lower()] if arm else []
    except (ExportError, OSError, game_rigs.GameError):
        return []


class GameExportSettings(bpy.types.PropertyGroup):
    model: BoolProperty(name='Model', default=True, description='The visible meshes of the armature')
    collision: BoolProperty(name='Collision', description='Players and bullets hit the model, and every part moves with its bone. '
                                                          'For vehicles, doors and machines, not for characters or weapons')
    animation: BoolProperty(name='Animation', default=True, description="The final pose on every frame of the scene's range")
    props: BoolProperty(name='Props', description='Weapons, knives and other held objects, each as a model, rig and animation of its own')
    animation_name: StringProperty(name='Name', description='Name of the animation in the game. Empty uses the name of the .blend file')
    loop: BoolProperty(name='Loop', description='The animation repeats in the game')
    respawn_only: BoolProperty(name="Only Respawn's bones", description='Your extra bones are left out and the animation is '
                                                                        "built on the game's original rig. For animations without a model")
    respawn_rig: StringProperty(name='Rig', search=fitting_rigs, search_options={'SUGGESTION'},
                                description='The game rig that the animation is for. Empty uses the closest one')
    remove_bones: StringProperty(name='Remove bone from animation', description=bone_removal.HELP)
    view: EnumProperty(name='View', items=(
        ('AUTO', 'Automatic view', 'First person when the scene camera is attached to a bone of the rig'),
        ('FIRST', 'First person', "Placed around the player's camera, like the game's own first person animations"),
        ('THIRD', 'Third person', 'Placed around the origin of the armature')))
    target: EnumProperty(name='Export to', items=(
        ('AUTO', 'Automatic mod', 'A mod named after the .blend file, installed and switched on'),
        ('NAMED', 'Mod with a name', 'A mod with the name you choose, installed and switched on'),
        ('FOLDER', 'Folder', 'The separate game files in a folder you choose')))
    mod_name: StringProperty(name='Mod name', description='Exports with the same name are added to the same mod')
    folder: StringProperty(name='Folder', subtype='DIR_PATH')
    message: StringProperty()
    state: EnumProperty(items=(('NONE', '', ''), ('OK', '', ''), ('ERROR', '', '')))


class RESOURCE_OT_export_game(bpy.types.Operator):
    bl_idname = 'resource.export_game'
    bl_label = 'Export'
    bl_description = 'Build the ticked parts and put them where you chose'
    bl_options = {'REGISTER'}

    launch: BoolProperty(options={'HIDDEN', 'SKIP_SAVE'})

    @classmethod
    def description(cls, _context, properties):
        return 'Build, pack and install the mod, then start the game' if properties.launch else cls.bl_description

    @classmethod
    def poll(cls, context):
        return context.view_layer.objects.active is not None or context.scene.resource_game_export.props

    def execute(self, context):
        settings = context.scene.resource_game_export
        context.window.cursor_set('WAIT') if context.window else None
        try:
            settings.message = '\n'.join(export(context, settings, self.launch))
            settings.state = 'OK'
        except (ExportError, OSError) as error:
            settings.message, settings.state = str(error), 'ERROR'
            self.report({'ERROR'}, settings.message)
            return {'CANCELLED'}
        finally:
            context.window.cursor_set('DEFAULT') if context.window else None
        self.report({'INFO'}, settings.message.splitlines()[0])
        return {'FINISHED'}


class RESOURCE_PT_export(bpy.types.Panel):
    bl_idname = 'RESOURCE_PT_export_section'
    bl_label = 'Export'
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = 'ReSource'
    bl_order = 5
    bl_options = {'DEFAULT_CLOSED'}

    def draw(self, context):
        layout = self.layout
        settings = context.scene.resource_game_export
        if not os.path.isfile(saved_tool()):
            column = layout.column(align=True)
            column.label(text='ReSource Universal Tool')
            column.prop(context.window_manager, 'resource_universal_path', text='')
        active = context.view_layer.objects.active
        if not settings.props and (active is None or active.type not in ('ARMATURE', 'MESH')):
            layout.label(text='Select an armature or a mesh', icon='INFO')
        else:
            self.scene_part(layout, context, settings, active)
        layout.operator('resource.fix_smd', icon='FILE_REFRESH')
        if settings.state != 'NONE':
            box = layout.box().column(align=True)
            box.alert = settings.state == 'ERROR'
            box.label(text='Not finished' if box.alert else 'Finished', icon='ERROR' if box.alert else 'CHECKMARK')
            for line in settings.message.splitlines():
                wrapped_label(box, context, line, inset=16)

    def scene_part(self, layout, context, settings, active):
        if active:
            layout.label(text=active.name, icon='ARMATURE_DATA' if active.type == 'ARMATURE' else 'MESH_DATA')
        row = layout.row()
        row.prop(settings, 'model')
        row.prop(settings, 'animation')
        if settings.model:
            layout.prop(settings, 'collision')
        if (settings.model or settings.animation) and subject(context)[0]:
            column = layout.column(align=True)
            column.label(text='Remove bone from animation')
            row = column.row(align=True)
            row.prop(settings, 'remove_bones', text='', placeholder='Bone name', icon='BONE_DATA')
            row.operator('resource.pick_removed_bones', text='', icon='EYEDROPPER')
        layout.prop(settings, 'props')
        if settings.props:
            props.draw(layout, context)
        if settings.animation or settings.props:
            column = layout.column()
            column.prop(settings, 'animation_name', text='', placeholder=clean(blend_name(), 'animation').lower())
            row = column.row()
            if settings.animation:
                row.prop(settings, 'view', text='')
            row.prop(settings, 'loop')
            if settings.animation and not settings.model:
                column.prop(settings, 'respawn_only')
                if settings.respawn_only:
                    column.prop(settings, 'respawn_rig', text='', placeholder='Closest rig', icon='ARMATURE_DATA')
        column = layout.column()
        column.label(text='Export to')
        column.prop(settings, 'target', text='')
        if settings.target == 'NAMED':
            column.prop(settings, 'mod_name', text='', placeholder='Mod name')
        elif settings.target == 'FOLDER':
            column.prop(settings, 'folder', text='')
        column = layout.column()
        column.operator('resource.export_game', icon='EXPORT')
        if settings.target != 'FOLDER':
            column.operator('resource.export_game', text='Export and Launch Game', icon='PLAY').launch = True
        layout.separator()
        layout.operator('resource.export_rig', text='Save Rig Only', icon='ARMATURE_DATA')


CLASSES = (GameExportSettings, RESOURCE_OT_pick_removed_bones, RESOURCE_OT_export_game, RESOURCE_PT_export)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.Scene.resource_game_export = PointerProperty(type=GameExportSettings)


def unregister():
    del bpy.types.Scene.resource_game_export
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
