# SPDX-License-Identifier: GPL-3.0-or-later
"""Export: the model, animation and rig in Blender as game files, or straight into a mod.

A model and its animations share 1 rig that is exported with them, so a mod needs nothing else. Everything
exported to a mod is kept in the user's local ReSource folder; the next export to that mod adds to it.
"""
import contextlib
import json
import os
import re
import shutil
import subprocess
import tempfile
from collections import namedtuple

import bpy
import numpy as np
from bpy.props import BoolProperty, EnumProperty, PointerProperty, StringProperty
from mathutils import Matrix

from . import bone_removal, export_assets, game_materials, game_rigs, props, smd_fix
from .export_assets import Options, focus, group_path, is_ticked, parts, playing, subject, ticked_clips
from .rig_export import (SOURCE_AXES, ExportError, Prepared, RigBone, controls, compile_rig, prepare, read_rig,
                         rest_heads, saved_tool, signature, some, summary, verify,
                         write_source)
from .props import clean
from .unkeyed import Edits
from .weapon import wrapped_label

EXPORTS = os.path.join(os.path.dirname(game_rigs.STORE), 'blender-exports')
FACING = SOURCE_AXES.inverted()     # Blender's front (-Y) to the game's (+X)
CAMERA = 'jx_c_camera'
GAME = 'r5apex.exe'
DIGITS = ('Zero', 'One', 'Two', 'Three', 'Four', 'Five', 'Six', 'Seven', 'Eight', 'Nine')
SKINNED_TYPE = 4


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
    os.makedirs(os.path.join(folder, 'meshes'), exist_ok=True)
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
            label = f'{clean(ob.name, "mesh")[:48]}_{number}'
            path = os.path.join(folder, 'meshes', label + '.smd')
            loose += write_mesh(path, ob, arm, frames, names, graph)
            if os.path.isfile(path):
                lines.append(f'$body "{label}" "meshes/{label}.smd"')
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


def has_camera(scene, arm):
    return bool(arm.data.bones.get(CAMERA)) or is_first_person(scene, arm)


def sample(scene, arm, frames, first_person, span):
    """Every frame of the span as the bones' final pose, whatever moves them. Also the bones that are scaled."""
    prepared, scaled = frames.prepared, set()
    names = [(at, arm.data.bones.get(bone.name) or next(
        (own for own in arm.data.bones if own.name.lower() == bone.name.lower()), None)) for at, bone in enumerate(prepared.bones)]
    result, start = [], None
    for frame in range(span[0], span[1] + 1):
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
    return result, sorted(scaled)


Take = namedtuple('Take', 'name poses loop')


def export_animations(tool, scene, prepared, takes, folder, stem):
    """Compiles the rig animrig/<stem> with its animations. Returns (rig file, {name: animation file})."""
    write_source(os.path.join(folder, 'skeleton.smd'), prepared.bones)
    os.makedirs(os.path.join(folder, 'animations'), exist_ok=True)
    lines = [f'$modelname "{stem}.mdl"', '$rig "skeleton.smd"']
    if prepared.original[0]:
        shutil.copyfile(prepared.original[0], os.path.join(folder, 'original.rrig'))
        lines.append('$append "original.rrig"')
    for take in takes:
        with open(os.path.join(folder, 'animations', take.name + '.smd'), 'w', encoding='ascii', newline='\n') as stream:
            stream.write('\n'.join([*skeleton_lines(prepared.bones, take.poses), '']))
        lines.append(f'$sequence "{take.name}" "animations/{take.name}.smd" {{ fps {scene.render.fps / scene.render.fps_base:g}'
                     + (' loop' if take.loop else '') + ' }')
    source = os.path.join(folder, 'animation.qc')
    with open(source, 'w', encoding='utf-8', newline='\n') as stream:
        stream.write('\n'.join([*lines, '']))
    files = compiled(tool, 'compile-animation', source, os.path.join(folder, 'animation'), 'animation')
    # ReMDL numbers the files in the order of the QC.
    made = {takes[int(found[1])].name: path for path in files if (found := re.search(r'\.sequence-(\d+)\.rseq$', path))}
    if missing := [take.name for take in takes if take.name not in made]:
        raise ExportError(f'ReSource could not build the animation: {some(missing)} is missing')
    return next(path for path in files if path.endswith('.rrig')), made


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


def scene_animations(scene, arm):
    """[(name or None for the animation as a whole, loop, first and last frame, what plays it)] of an armature."""
    settings = scene.resource_game_export
    if settings.clips == 'SCENE' or arm is None:
        return [(None, settings.loop, (scene.frame_start, scene.frame_end), contextlib.nullcontext)]
    found = []
    for clip in ticked_clips(arm):
        first, last = clip.action.frame_range
        name = clean(clip.action.name, 'animation').lower()
        if any(name == other for other, *_ in found):
            raise ExportError(f'2 animations would be called {name}. Rename 1 of the actions')
        found.append((name, clip.loop, (round(first), round(last)), lambda clip=clip: playing(arm, clip)))
    return found


Asset = namedtuple('Asset', 'arm meshes stem options')


class Export:
    """1 export of the selection or of the ticked lines of the list into an assets folder."""

    def __init__(self, context, settings, tool, game, title, rigs):
        self.context, self.settings, self.tool, self.game = context, settings, tool, game
        self.rigs, self.lines = rigs, []
        self.space = f'blender/{clean(title, "Animation")}'.lower()
        self.source = settings.format == 'SOURCE'
        self.made = {}
        self.new, self.dropped, self.simplified, self.elsewhere = [], [], [], []
        self.mods, self.lost = set(), []
        self.library, self.loose = None, 0
        self.props = list(context.scene.resource_props.items) if settings.props else []
        self.assets = self.chosen() if settings.model or settings.animation else []

    def chosen(self):
        if self.settings.scope == 'LIST':
            items = [item for item in self.context.scene.resource_export_list.items if item.use]
            if not items:
                raise ExportError('Tick an asset in the list first')
            if any(item.object is None or item.object.name not in self.context.view_layer.objects for item in items):
                raise ExportError('An asset in the list is no longer in the scene. Remove its line')
            found = [(*parts(self.context, item.object), item) for item in items]
        else:
            found = [(*subject(self.context), self.settings)]
        # A prop is a model of its own, so it is not in the model of the armature too.
        held = {entry.mesh for prop in self.props for entry in prop.meshes}
        assets = []
        for arm, meshes, options in found:
            if arm is None and not meshes:
                raise ExportError('Select an armature or a mesh')
            main = arm or meshes[0]
            meshes = [ob for ob in meshes if ob not in held and is_ticked(ob)]
            stem = f'{self.space}/{group_path(main)}{clean(main.name, "model")}'.lower()
            if any(stem == asset.stem for asset in assets):
                raise ExportError(f'2 assets would be called {main.name}. Give them different names or groups')
            if arm is None and not meshes:
                raise ExportError(f'{main.name}: no mesh is ticked')
            assets.append(Asset(arm, meshes, stem, options))
        return assets

    def keep(self, source, assets, path):
        """A finished game file, which an export of the sources only makes to prove that they work."""
        if not self.source:
            place(source, assets, path)

    def keep_sources(self, folder, assets):
        """The QC and SMD files that the game files were made from."""
        if not self.source:
            return
        for part in ('', 'meshes', 'animations'):
            home = os.path.join(folder, part)
            for file in sorted(os.listdir(home)) if os.path.isdir(home) else ():
                if file.endswith(('.qc', '.smd')) or file == 'original.rrig':
                    place(os.path.join(home, file), assets, '/'.join(filter(None, (self.stem, part, file))))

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
        for asset in self.assets:
            self.stem = asset.stem
            self.context.scene.frame_set(self.context.scene.frame_start)
            self.main(asset, assets)
        if self.props:
            self.context.scene.frame_set(self.context.scene.frame_start)
            self.export_props(assets)
        if self.library:
            self.notes()

    def model(self, assets, folder, arm, meshes, frames, collision):
        self.library = self.library or game_materials.Library(self.tool, self.game, made_folders())
        files, loose = export_model(self.context, self.tool, arm, meshes, frames, folder, self.stem, f'models/{self.space}',
                                    lambda material, mesh: self.material(self.library, assets, material, mesh), collision)
        self.loose += loose
        for path in files:
            self.keep(path, assets, f'mdl/{self.stem}{os.path.splitext(path)[1]}')

    def export_props(self, assets):
        """Every prop as a set that belongs together: its model, its rig and its animation."""
        scene, settings = self.context.scene, self.settings
        taken = {asset.stem for asset in self.assets}
        takes = {}      # {prop: [(take, shapes, first frame)]}
        with props.at_rest(self.context, self.props):
            plans = props.plans(self.props, self.tool)
            for plan in plans:
                plan.stem = f'{self.space}/{clean(plan.name, "prop")}'.lower()
                if plan.stem in taken:
                    raise ExportError(f'2 exports would be called {plan.name}. Give the prop another name')
                taken.add(plan.stem)
                plan.frames = Frames(plan.prepared, plan.links)
        for prop, plan in zip(self.props, plans):
            takes[plan] = []
            for name, loop, span, play in scene_animations(scene, props.mover(prop)):
                with play():
                    (poses, shapes), = props.sample(self.context, [plan], span)
                takes[plan].append((Take(name or self.animation_name(), poses, loop), shapes, span[0]))
        for plan, made in takes.items():
            self.stem = plan.stem
            with tempfile.TemporaryDirectory(prefix='resource_prop_') as folder:
                rig, files = export_animations(self.tool, scene, plan.prepared, [take for take, *_ in made], folder, self.stem)
                verify(plan.prepared, rig)
                with props.at_rest(self.context, self.props):
                    self.model(assets, folder, None, plan.meshes, plan.frames, False)
                found = [props.compare(self.tool, plan, rig, files[take.name], shapes,
                                       os.path.join(folder, 'check', take.name), first) for take, shapes, first in made]
                self.keep_sequences(files, assets)
                self.keep_rig(rig, assets)
                self.keep_sources(folder, assets)
            self.lines.append(f'Prop {plan.name}: {self.place_of_model()}')
            for (take, *_), line in zip(made, found):
                self.lines += [self.line_of(take), line]
            self.lines += plan.lines

    def place_of_model(self):
        return f'{self.stem}/model.qc' if self.source else f'mdl/{self.stem}.rmdl'

    def line_of(self, take):
        path = f'{self.stem}/animations/{take.name}.smd' if self.source else f'animseq/{self.stem}/{take.name}.rseq'
        return f"Animation: {path}, {len(take.poses)} frames{', loops' if take.loop else ''}"

    def keep_sequences(self, files, assets):
        self.sequences = {name: f'animseq/{self.stem}/{name}.rseq' for name in files}
        for name, path in self.sequences.items():
            self.keep(files[name], assets, path)

    def animation_name(self):
        return clean(self.settings.animation_name or blend_name(), 'animation').lower()

    def main(self, asset, assets):
        settings, arm, options, lines = self.settings, asset.arm, asset.options, []
        model = settings.model and bool(asset.meshes)
        animation = settings.animation and arm is not None
        if arm is None:
            prepared = still_rig()
        else:
            prepared = prepare(arm, self.tool, animation and not settings.model and options.respawn_only,
                               options.respawn_rig if options.respawn_only else '')
            prepared, removed = bone_removal.from_rig(prepared, options.remove_bones)
        if settings.model and not model and not animation:
            raise ExportError(f'No visible, ticked mesh belongs to {arm.name}')
        frames = Frames(prepared)
        self.sequences = {}
        with tempfile.TemporaryDirectory(prefix='resource_export_') as folder:
            if animation:
                rig, animated = self.animate(asset, prepared, frames, assets, folder)
            else:
                rig, animated = compile_rig(self.tool, prepared.original[0], prepared.bones, self.stem, folder), []
                verify(prepared, rig)
            self.keep_rig(rig, assets)
            if model:
                self.model(assets, folder, arm, asset.meshes, frames, options.collision)
                lines.append(f'Model: {self.place_of_model()}')
            lines += animated
            if model and options.collision:
                lines.append('Collision: moves with the bones. Spawn it with SOLID_VPHYSICS')
            self.keep_sources(folder, assets)
        if settings.model and not model:
            lines.append(f'No model: no visible, ticked mesh belongs to {arm.name}')
        if arm is not None:
            lines += [f'Rig: {summary(prepared)}', *removed]
        if len(self.assets) > 1:
            lines.insert(0, f'{(arm or asset.meshes[0]).name}:')
        self.lines += lines

    def animate(self, asset, prepared, frames, assets, folder):
        scene, arm, takes, stretched = self.context.scene, asset.arm, [], set()
        first_person = asset.options.view != 'THIRD'
        if first_person and not has_camera(scene, arm):
            raise ExportError(f'{arm.name}: First person needs a bone called {CAMERA}. Choose Third person if it has none')
        for name, loop, span, play in scene_animations(scene, arm):
            with play():
                poses, scaled = sample(scene, arm, frames, first_person, span)
            takes.append(Take(name or self.animation_name(), poses, loop))
            stretched.update(scaled)
        rig, files = export_animations(self.tool, scene, prepared, takes, folder, self.stem)
        verify(prepared, rig)
        self.keep_sequences(files, assets)
        lines = [f"{self.line_of(take)}, {'first' if first_person else 'third'} person" for take in takes]
        if stretched:
            lines.append(f'Bone scale is not exported: {some(sorted(stretched))}')
        return rig, lines

    def keep_rig(self, rig, assets):
        """The rig of this export. Animations made on an older version of it no longer fit and are taken out."""
        if self.source:
            return
        path = os.path.join(assets, 'animrig', *self.stem.split('/')) + '.rrig'
        known = self.rigs.setdefault(self.stem, {'animations': {}})
        if os.path.isfile(path) and signature(read_rig(path).bones) != signature(read_rig(rig).bones):
            old = [name for name in known['animations'] if name not in self.sequences]
            if old:
                for name in old:
                    file = os.path.join(assets, *known['animations'].pop(name).split('/'))
                    if os.path.isfile(file):
                        os.remove(file)
                self.lines.append(f'The rig changed, export these animations again: {some(old)}')
        place(rig, assets, f'animrig/{self.stem}.rrig')
        known['animations'].update(self.sequences)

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
    edits = Edits(scene)        # a pose that is not keyed yet is still there after the export
    try:
        # An animated armature object turns its rest pose too: always read it on the same frame, wherever the playhead is.
        scene.frame_set(scene.frame_start)
        game = game_rigs.game_folder(tool)
        if settings.format == 'SOURCE' or settings.target == 'FOLDER' and not start_game:
            return to_folder(context, settings, tool, game)
        return to_mod(context, settings, tool, game, start_game)
    except game_rigs.GameError as error:
        raise ExportError(str(error)) from error
    finally:
        edits.go(edits.frame, context.view_layer)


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


# Near Z. The view setup of the game, 0x1405d4740, takes the player's value only while the player itself plays an animation.

NEAR_Z = (
    'The game does not draw what is closer to the camera than near Z. Normally that is 7 units, so hands and weapons '
    'close to the camera are cut open.',
    'player.SetAnimNearZ( value ) changes it, from above 0 up to 16. Lower shows more: Respawn uses 1 for close work, like the data knife.',
    'It only counts while the player itself plays an animation. In your script, give the sequence a third person '
    'animation as well as the first person one, or nothing changes.',
    'player.ClearAnimNearZ() goes back to normal afterwards.')
NEAR_Z_SCRIPT = '''// In a server script. player is the player, ref is an entity where the animation takes place.
FirstPersonSequenceStruct sequence
sequence.firstPersonAnim = "{path}"
sequence.thirdPersonAnim = ""    // Needed: an animation for the player's body. Without it near Z stays 7.

player.SetAnimNearZ( 1 )
waitthread FirstPersonSequence( sequence, player, ref )
if ( IsValid( player ) )
	player.ClearAnimNearZ()
'''


class RESOURCE_OT_copy_near_z(bpy.types.Operator):
    bl_idname = 'resource.copy_near_z'
    bl_label = 'Copy Script Example'
    bl_description = 'Copy the lines for your script that play this animation with a near Z of 1'

    def execute(self, context):
        settings, arm = context.scene.resource_game_export, focus(context)[0]
        title = settings.mod_name if settings.target == 'NAMED' else blend_name()
        name = clean(settings.animation_name or blend_name(), 'animation')
        if settings.clips == 'ACTIONS' and arm and 0 <= arm.resource_export.selected < len(arm.resource_export.clips):
            action = arm.resource_export.clips[arm.resource_export.selected].action
            name = clean(action.name, 'animation') if action else name
        home = f"{clean(title, 'Animation')}/{group_path(arm) if arm else ''}{clean(arm.name if arm else '', 'model')}"
        context.window_manager.clipboard = NEAR_Z_SCRIPT.format(path=f'animseq/blender/{home}/{name}.rseq'.lower())
        self.report({'INFO'}, 'Copied. Paste it into your script')
        return {'FINISHED'}


# Panel

class RESOURCE_OT_pick_removed_bones(props.BonePicker, bpy.types.Operator):
    bl_idname = 'resource.pick_removed_bones'
    bl_description = 'Click bones, or the parts of a mesh that they move, to remove them from the animation or keep them'

    chosen_note = 'removed'

    @classmethod
    def ready(cls, context):
        return focus(context)[0] is not None

    def keep(self, context):
        self.only, _, self.options = focus(context)
        return self.options.remove_bones

    def restore(self, context, kept):
        self.options.remove_bones = kept

    def is_chosen(self, context, arm, name):
        chosen = bone_removal.names(self.options.remove_bones)
        return arm == self.only and name.lower() in {other.lower() for other in chosen}

    def click(self, context, arm, name):
        self.options.remove_bones = bone_removal.toggled(self.options.remove_bones, name)


class GameExportSettings(Options, bpy.types.PropertyGroup):
    model: BoolProperty(name='Model', default=True, description='The visible meshes of the armature')
    animation: BoolProperty(name='Animation', default=True, description='The final pose of every bone on every frame')
    props: BoolProperty(name='Props', description='Weapons, knives and other held objects, each as a model, rig and animation of its own')
    animation_name: StringProperty(name='Name', description='Name of the animation in the game. Empty uses the name of the .blend file')
    loop: BoolProperty(name='Loop', description='In the game it starts again when it ends, until something else plays. For idle '
                                                'and walk. Off for animations that play once or that a script plays in a sequence')
    scope: EnumProperty(name='What to export', items=(
        ('SELECTED', 'Selected', 'What is selected in the 3D view'),
        ('LIST', 'List', 'Every ticked asset of a list, sorted in groups')))
    clips: EnumProperty(name='Animations', items=(
        ('SCENE', 'Scene', "1 animation: everything that moves in the scene's frame range"),
        ('ACTIONS', 'Actions', 'The ticked actions of the armature, each as an animation of its own')))
    format: EnumProperty(name='Format', items=(
        ('GAME', 'Game files', 'RMDL, RSEQ and RRIG, ready for the game'),
        ('SOURCE', 'QC and SMD', 'The text files that ReMDL and StudioMDL build game files from, to edit or build yourself')))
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
    bl_description = 'Build what is ticked and put it where you chose'
    bl_options = {'REGISTER'}

    launch: BoolProperty(options={'HIDDEN', 'SKIP_SAVE'})

    @classmethod
    def description(cls, _context, properties):
        return 'Build, pack and install the mod, then start the game' if properties.launch else cls.bl_description

    @classmethod
    def poll(cls, context):
        settings = context.scene.resource_game_export
        return bool(context.view_layer.objects.active or settings.props or settings.scope == 'LIST')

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
        layout.row().prop(settings, 'scope', expand=True)
        if settings.scope == 'LIST':
            export_assets.draw_list(layout, context)
        arm, meshes, options = focus(context)
        if arm or meshes:
            self.chosen_part(layout, context, settings, arm, meshes)
        elif settings.scope != 'LIST':
            layout.label(text='Select an armature or a mesh in the 3D view', icon='INFO')
        if options and (arm or meshes or settings.props):
            self.parts_part(layout, context, settings, arm, meshes, options)
        if arm or meshes or settings.props:
            self.target_part(layout, settings)
        smd_fix.draw(layout, context)
        if settings.state != 'NONE':
            box = layout.box().column(align=True)
            box.alert = settings.state == 'ERROR'
            box.label(text='Not finished' if box.alert else 'Finished', icon='ERROR' if box.alert else 'CHECKMARK')
            for line in settings.message.splitlines():
                wrapped_label(box, context, line, inset=16)

    def chosen_part(self, layout, context, settings, arm, meshes):
        box = layout.box().column(align=True)
        active = context.view_layer.objects.active
        if arm is None:
            box.label(text=meshes[0].name if len(meshes) == 1 else f'{len(meshes)} meshes', icon='MESH_DATA')
            wrapped_label(box, context, 'A model without an armature. It does not move.', inset=16)
            return
        box.label(text=f'Armature: {arm.name}', icon='ARMATURE_DATA')
        if settings.scope == 'LIST':
            text = 'This is the chosen line of the list.'
        elif active == arm:
            text = 'This is the armature selected in the 3D view.'
        elif active.type == 'ARMATURE':
            text = f'It is moved by {active.name}, the control rig selected in the 3D view.'
        else:
            text = f'It moves {active.name}, the mesh selected in the 3D view.'
        wrapped_label(box, context, text, inset=16)

    def parts_part(self, layout, context, settings, arm, meshes, options):
        row = layout.grid_flow(row_major=True, columns=2, align=True)
        row.prop(settings, 'model')
        row.prop(settings, 'animation')
        row.prop(settings, 'props')
        if settings.model and meshes:
            export_assets.draw_meshes(layout, meshes)
            layout.prop(options, 'collision')
        if settings.animation and arm:
            self.camera_part(layout, context, arm, options)
        if settings.animation and arm or settings.props:
            self.clip_part(layout, context, settings, arm)
        if arm and (settings.model or settings.animation):
            self.bone_part(layout, settings, options)
        if settings.props:
            props.draw(layout, context)

    def bone_part(self, layout, settings, options):
        header, body = layout.panel('RESOURCE_export_bones', default_closed=True)
        header.label(text='Leave out bones')
        if not body:
            return
        if settings.animation and not settings.model:
            column = body.column()
            column.prop(options, 'respawn_only')
            if options.respawn_only:
                column.prop(options, 'respawn_rig', text='', placeholder='Closest rig', icon='ARMATURE_DATA')
        column = body.column(align=True)
        column.label(text='Remove bone from animation')
        row = column.row(align=True)
        row.prop(options, 'remove_bones', text='', placeholder='Bone name', icon='BONE_DATA')
        row.operator('resource.pick_removed_bones', text='', icon='EYEDROPPER')

    def camera_part(self, layout, context, arm, options):
        column = layout.column()
        column.label(text='Camera perspective')
        column.row().prop(options, 'view', expand=True)
        if options.view == 'THIRD':
            return
        if not has_camera(context.scene, arm):
            wrapped_label(column, context, f'This armature has no {CAMERA} bone. Choose Third person or add the bone.')
        header, body = layout.panel('RESOURCE_export_near_z', default_closed=True)
        header.label(text='Arms cut open near the camera')
        if body:
            for line in NEAR_Z:
                wrapped_label(body.column(align=True), context, line)
            body.operator('resource.copy_near_z', icon='COPYDOWN')

    def clip_part(self, layout, context, settings, arm):
        column = layout.column()
        column.label(text='Animations')
        column.row().prop(settings, 'clips', expand=True)
        if settings.clips == 'SCENE':
            column.prop(settings, 'animation_name', text='Name', placeholder=clean(blend_name(), 'animation').lower())
            column.prop(settings, 'loop')
        elif arm:
            export_assets.draw_clips(layout, arm)
        column = layout.column(align=True)
        column.active = False
        wrapped_label(column, context, 'Loop: starts again when it ends, for idle and walk. Leave it off for animations '
                                       'that play once or that a script plays in a sequence.')

    def target_part(self, layout, settings):
        column = layout.column()
        column.label(text='Format')
        column.row().prop(settings, 'format', expand=True)
        column.label(text='Export to')
        if settings.format == 'SOURCE':
            column.prop(settings, 'folder', text='')
        else:
            column.prop(settings, 'target', text='')
            if settings.target == 'NAMED':
                column.prop(settings, 'mod_name', text='', placeholder='Mod name')
            elif settings.target == 'FOLDER':
                column.prop(settings, 'folder', text='')
        column = layout.column()
        column.operator('resource.export_game', icon='EXPORT')
        if settings.format == 'GAME' and settings.target != 'FOLDER':
            column.operator('resource.export_game', text='Export and Launch Game', icon='PLAY').launch = True
        layout.separator()
        layout.operator('resource.export_rig', text='Save Rig Only', icon='ARMATURE_DATA')


CLASSES = (GameExportSettings, RESOURCE_OT_pick_removed_bones, RESOURCE_OT_export_game, RESOURCE_OT_copy_near_z, RESOURCE_PT_export)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.Scene.resource_game_export = PointerProperty(type=GameExportSettings)


def unregister():
    del bpy.types.Scene.resource_game_export
    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)
