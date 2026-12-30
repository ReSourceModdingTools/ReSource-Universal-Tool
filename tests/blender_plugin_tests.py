"""The Blender plugin, run inside Blender in the background: export list, clips, formats, unkeyed poses and panels.

Usage: python tests/blender_plugin_tests.py [blender.exe] [resource_universal.exe]. Skipped without Blender or a built tool."""
import glob
import json
import os
import subprocess
import sys
import tempfile
import types
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def found_blender():
    base = os.path.join(os.environ.get('PROGRAMFILES', ''), 'Blender Foundation')
    return next(iter(sorted(glob.glob(os.path.join(base, 'Blender 5*', 'blender.exe')), reverse=True)), '')


def outside(blender, tool):
    if not os.path.isfile(blender) or not os.path.isfile(tool):
        print('SKIP: needs Blender 5 and a built resource_universal.exe')
        return 0
    with tempfile.TemporaryDirectory(prefix='resource_blender_test_') as folder:
        # The kept rigs and exports of the user stay out of it.
        environment = {**os.environ, 'LOCALAPPDATA': folder}
        return subprocess.run([blender, '--background', '--factory-startup', '--python-exit-code', '1', '--python',
                               os.path.abspath(__file__), '--', tool, folder], env=environment).returncode


def inside(tool, folder):
    import bpy
    from mathutils import Vector
    sys.path.insert(0, os.path.join(ROOT, 'blender'))
    import resource_weapon_rig_tools as addon
    from resource_weapon_rig_tools import game_export, game_materials, game_rigs, parent_switch, rig_export

    rig_export.SETUP = os.path.join(folder, 'rut.json')
    with open(rig_export.SETUP, 'w', encoding='utf-8') as stream:
        json.dump({'resource_universal': tool}, stream)
    game = os.path.join(folder, 'game')
    os.makedirs(os.path.join(game, 'paks', 'Win64'))
    game_rigs.game_folder = lambda _tool: game
    game_rigs.find = lambda _tool: []
    # New materials copy one of the game, which is not here.
    game_materials.make = lambda *_: types.SimpleNamespace(missing=[], approximate=False)
    addon.register()
    context, scene = bpy.context, bpy.context.scene

    def armature(name, bones):
        data = bpy.data.armatures.new(name)
        arm = bpy.data.objects.new(name, data)
        scene.collection.objects.link(arm)
        context.view_layer.objects.active = arm
        bpy.ops.object.mode_set(mode='EDIT')
        parent = None
        for number, bone in enumerate(bones):
            made = data.edit_bones.new(bone)
            made.head, made.tail, made.parent = (0, 0, number * 10), (0, 0, number * 10 + 10), parent
            parent = made
        bpy.ops.object.mode_set(mode='OBJECT')
        return arm

    def mesh(name, arm=None, bone=None):
        data = bpy.data.meshes.new(name)
        data.from_pydata([(0, 0, 0), (9, 0, 0), (0, 9, 0)], [], [(0, 1, 2)])
        data.uv_layers.new()
        ob = bpy.data.objects.new(name, data)
        scene.collection.objects.link(ob)
        if arm:
            ob.modifiers.new('Armature', 'ARMATURE').object = arm
            ob.vertex_groups.new(name=bone).add([0, 1, 2], 1, 'REPLACE')
        return ob

    def action(arm, name, bone, height, last):
        animation = arm.animation_data_create()
        animation.action = None
        for frame, value in ((0, 0), (last, height)):
            arm.pose.bones[bone].location.y = value
            arm.pose.bones[bone].keyframe_insert('location', frame=frame)
        animation.action.name = name
        animation.action.use_fake_user = True
        made = animation.action
        animation.action = None
        arm.pose.bones[bone].location.y = 0
        return made

    def heights(path, bone):
        """The z of a bone on every frame of an SMD."""
        values, active = [], False
        number = None
        with open(path, encoding='ascii') as stream:
            for line in stream:
                parts = line.split()
                if number is None and len(parts) == 3 and parts[1] == f'"{bone}"':
                    number = parts[0]
                elif parts and parts[0] == 'skeleton':
                    active = True
                elif active and len(parts) == 7 and parts[0] == number:
                    values.append([float(value) for value in parts[1:4]])
        return values

    class Plugin(unittest.TestCase):
        def setUp(self):
            for ob in list(bpy.data.objects):
                bpy.data.objects.remove(ob)
            for entry in list(bpy.data.actions):
                bpy.data.actions.remove(entry)
            scene.resource_export_list.items.clear()
            settings = self.settings = scene.resource_game_export
            for name in settings.bl_rna.properties.keys():
                if name not in ('rna_type', 'name'):
                    settings.property_unset(name)
            self.out = tempfile.mkdtemp(dir=folder)
            settings.target, settings.folder = 'FOLDER', self.out
            scene.frame_start, scene.frame_end = 0, 4

        def files(self):
            return sorted(os.path.relpath(os.path.join(home, file), self.out).replace('\\', '/')
                          for home, _, names in os.walk(self.out) for file in names)

        def rigged(self):
            arm = armature('Door', ['root', 'hinge', 'jx_c_camera'])
            return arm, mesh('Panel', arm, 'hinge'), mesh('Handle', arm, 'hinge')

        def test_list_groups_and_clips(self):
            arm, _, handle = self.rigged()
            opening, idle = action(arm, 'Open', 'hinge', 8, 6), action(arm, 'Idle', 'root', 3, 2)
            other = mesh('Crate')
            for ob in bpy.data.objects:
                ob.select_set(True)
            bpy.ops.resource.add_assets()
            items = scene.resource_export_list.items
            self.assertEqual({item.object for item in items}, {arm, other})
            arm.resource_export.group = other.resource_export.group = 'Doors/Big'
            bpy.ops.resource.tick_group(group='Doors/Big')
            self.assertFalse(any(item.use for item in items))
            bpy.ops.resource.tick_group(group='Doors/Big')
            handle.resource_export.use = False
            self.settings.scope, self.settings.clips = 'LIST', 'ACTIONS'
            scene.resource_export_list.selected = next(at for at, item in enumerate(items) if item.object == arm)
            bpy.ops.resource.add_clips()
            clips = arm.resource_export.clips
            self.assertEqual({clip.action for clip in clips}, {opening, idle})
            for clip in clips:
                clip.loop = clip.action == idle
            lines = game_export.export(context, self.settings)
            made = self.files()
            home = 'blender/animation/doors/big/'
            for path in (f'mdl/{home}door.rmdl', f'mdl/{home}crate.rmdl', f'animrig/{home}door.rrig',
                         f'animseq/{home}door/open.rseq', f'animseq/{home}door/idle.rseq'):
                self.assertIn(path, made)
            self.assertTrue(any('idle.rseq, 3 frames, loops' in line for line in lines), lines)
            self.assertTrue(any('open.rseq, 7 frames, first' in line for line in lines), lines)
            self.assertIsNone(arm.animation_data.action)

        def test_sources_build_again(self):
            arm, _, handle = self.rigged()
            action(arm, 'Open', 'hinge', 8, 6), action(arm, 'Idle', 'root', 3, 2)
            context.view_layer.objects.active = arm
            handle.resource_export.use = False
            self.settings.format, self.settings.clips, self.settings.view = 'SOURCE', 'ACTIONS', 'THIRD'
            bpy.ops.resource.add_clips()
            game_export.export(context, self.settings)
            made, home = self.files(), 'blender/animation/door/'
            self.assertFalse([path for path in made if path.endswith(('.rmdl', '.rseq', '.rrig'))])
            for name in ('model.qc', 'animation.qc', 'skeleton.smd', 'meshes/panel_0.smd', 'animations/open.smd', 'animations/idle.smd'):
                self.assertIn(home + name, [path.lower() for path in made])
            # Each clip only holds its own movement.
            base = os.path.join(self.out, home, 'animations')
            opened, still = heights(os.path.join(base, 'open.smd'), 'hinge'), heights(os.path.join(base, 'idle.smd'), 'hinge')
            self.assertEqual((len(opened), len(still)), (7, 3))
            self.assertGreater(max(abs(a - b) for a, b in zip(opened[0], opened[-1])), 7)
            self.assertLess(max(abs(a - b) for a, b in zip(still[0], still[-1])), 1e-3)
            for command, name in (('compile', 'model'), ('compile-animation', 'animation')):
                game_export.compiled(tool, command, os.path.join(self.out, home, name + '.qc'),
                                     os.path.join(self.out, 'again', name), name)
            self.assertEqual(len([path for path in self.files() if path.endswith('.rseq')]), 2)

        def test_unkeyed_pose_survives(self):
            arm, *_ = self.rigged()
            arm.animation_data_create().action = action(arm, 'Open', 'hinge', 8, 4)
            context.view_layer.objects.active = arm
            scene.frame_set(3)
            arm.pose.bones['hinge'].location.x = 5
            game_export.export(context, self.settings)
            self.assertEqual(scene.frame_current, 3)
            self.assertAlmostEqual(arm.pose.bones['hinge'].location.x, 5)

        def test_errors(self):
            arm = armature('Plain', ['root'])
            mesh('Body', arm, 'root')
            context.view_layer.objects.active = arm
            with self.assertRaisesRegex(rig_export.ExportError, 'Third person'):
                game_export.export(context, self.settings)
            self.settings.scope = 'LIST'
            with self.assertRaisesRegex(rig_export.ExportError, 'Tick an asset'):
                game_export.export(context, self.settings)

        def test_parent_switch_keeps_unkeyed(self):
            parent, held, other = (bpy.data.objects.new(name, None) for name in ('Parent', 'Held', 'Other'))
            for ob, place in ((parent, (1, 0, 0)), (held, (5, 5, 5)), (other, (0, 2, 0))):
                scene.collection.objects.link(ob)
                ob.location = place
            follow = held.constraints.new('CHILD_OF')
            follow.target, follow.influence = parent, 0
            context.view_layer.objects.active = held
            context.view_layer.update()
            scene.frame_set(1)
            for ob in (held, other):
                ob.keyframe_insert('location')
            follow.keyframe_insert('influence')
            scene.frame_set(10)
            held.location, other.location = (7, 7, 7), (9, 9, 9)
            context.view_layer.update()
            follow.influence = 1
            context.view_layer.update()
            parent_switch._flush()
            for ob, place in ((held, (7, 7, 7)), (other, (9, 9, 9))):
                self.assertLess((ob.matrix_world.translation - Vector(place)).length, 1e-3)

    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(Plugin))
    addon.unregister()
    sys.exit(not result.wasSuccessful())


if '--' in sys.argv:
    inside(*sys.argv[sys.argv.index('--') + 1:])
elif __name__ == '__main__':
    given = sys.argv[1:]
    sys.exit(outside(given[0] if given else found_blender(),
                     os.path.abspath(given[1] if len(given) > 1 else os.path.join(ROOT, 'build', 'resource_universal.exe'))))
