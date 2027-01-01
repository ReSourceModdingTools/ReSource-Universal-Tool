"""Models and lit materials of Source games that keep a model in several files, on made up data."""

import re
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'app/scripts'), str(ROOT / 'foundation/scripts')]
import port_materials  # noqa: E402
import porting_core  # noqa: E402
from resource_model.animations import encode_bone_section  # noqa: E402
from resource_model.companions import companion_files  # noqa: E402
from resource_model.model import append_model_sections, parse_model  # noqa: E402
from resource_model.rigs import RigError, _Append, _metadata, critical_boxes  # noqa: E402
from resource_model.source_sequences import keep_sequences, relabel_sequences, sequences, set_includes  # noqa: E402
from resource_model.source_skins import add_skins, split_names  # noqa: E402
import universal_tf2port  # noqa: E402

LIT = '''"VertexLitGeneric" {
 "$basetexture" "a\\\\body_col"
 "$bumpmap" "a\\\\body_nml"
 "$reflectiontint" "a\\\\body_spc"
 "$reflectiontintcolor" "1"
 "$selfillum" "%d"
 "$selfillummask" "a\\\\body_glw"
}'''


COUNTER = '''"Basic" {
 "$basetexture" "a/rounds" "$translucent" "1" "$decal" "1"
 "$ammo" "0" "$frames" "[4 1]" "$start" "[0 0]" "$count" "[1 1]"
 "Proxies" {
  "ClipAmmo" { "resultVar" "$ammo" }
  "TickCounterAtlasFrames" { "tickCount" "$ammo" "rowLength" "$ammo" "atlasFrameSize" "$frames[0]"
   "resultAtlasFrameStartVar" "$start[0]" "resultAtlasFrameCountVar" "$count[0]" }
  "ClipAmmoColor" { "resultVar" "$color" }
  "TextureAtlas" { "frameSize" "$frames" "frameStart" "$start" "frameCount" "$count" "resultVar" "$basetexturetransform" }
 }
}'''


def vtf(fmt, data, width=4, height=4):
    head = bytearray(80)
    head[:4] = b'VTF\0'
    struct.pack_into('<III', head, 4, 7, 2, 80)
    struct.pack_into('<HHIH', head, 16, width, height, 0, 1)
    struct.pack_into('<I', head, 52, fmt)
    head[56] = 1
    struct.pack_into('<IBBH', head, 57, 0xFFFFFFFF, 0, 0, 1)
    return bytes(head) + data


def model(names, version=52):
    """A model with nothing but materials and 1 skin that uses them in order."""
    shift, stride = (4, 44) if version == 53 else (0, 64)
    out = bytearray(420)
    struct.pack_into('<4sii', out, 0, b'IDST', version, 7)
    table = len(out)
    out += bytes(stride * len(names))
    for i, name in enumerate(names):
        struct.pack_into('<i', out, table + stride * i, len(out) - table - stride * i)
        out += name.encode() + b'\0'
    out += bytes(-len(out) % 4)
    skins = len(out)
    out += struct.pack(f'<{len(names)}H', *range(len(names)))
    struct.pack_into('<2i', out, 204 + shift, len(names), table)
    struct.pack_into('<3i', out, 220 + shift, len(names), 1, skins)
    struct.pack_into('<i', out, 76 + shift, len(out))
    return bytes(out)


class Titanfall1Source(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)

    def test_a_one_frame_section_holds_the_next_sample_too(self):
        track = (None, [[5], [-6], [7]])
        block = encode_bone_section(1, {0: {'rotation': track}})
        self.assertEqual(block, encode_bone_section(1, {0: {'rotation': (None, [[5, 5], [-6, -6], [7, 7]])}}))
        self.assertIn(struct.pack('<BBhh', 0, 2, 5, 5), block)

    def test_longer_sections_keep_their_samples(self):
        block = encode_bone_section(1, {0: {'rotation': (None, [[5, 6, 7]] * 3)}})
        self.assertEqual(block.count(struct.pack('<BBhhh', 0, 3, 5, 6, 7)), 3)

    def test_the_files_beside_a_model_are_found(self):
        for name in ('a.mdl', 'a.vvd', 'a.dx11.vtx', 'a.ani', 'a.phy', 'b.vvd', 'a.txt'):
            (self.dir / name).write_bytes(b'x')
        self.assertEqual({p.name for p in companion_files(self.dir / 'a.mdl')}, {'a.vvd', 'a.dx11.vtx', 'a.ani', 'a.phy'})

    def test_every_companion_is_an_input_not_an_unknown_file(self):
        for name in ('a.vvd', 'a.vvc', 'a.dx11.vtx', 'a.ani', 'a.phy'):
            (self.dir / name).write_bytes(b'x')
            row = porting_core.inspect_one(self.dir / name, 'apex-s3', root=self.dir)
            self.assertEqual((row['action'], row['status']), ('Companion', 'Ready'), name)

    def test_a_lit_material_names_every_map_it_reads(self):
        self.assertEqual(
            {name[-3:] for name in port_materials.vmt_references(LIT % 1)}, {'col', 'nml', 'spc', 'glw'}
        )
        self.assertEqual({name[-3:] for name in port_materials.vmt_references(LIT % 0)}, {'col', 'nml', 'spc'})

    def test_a_material_the_game_drives_keeps_its_declared_look(self):
        source, texture = self.dir / 'materials/a/counter.vmt', self.dir / 'materials/a/rounds.vtf'
        texture.parent.mkdir(parents=True)
        source.write_text(COUNTER)
        texture.write_bytes(vtf(13, bytes(8)))
        found = port_materials.inspect_material(source, self.dir / 'materials', draw_family='sknp')
        self.assertNotIn('clipammo', [p['name'] for p in found['parsed']['proxies']])
        self.assertTrue(found['parameters']['mesh_decal_depth_bias'])
        self.assertFalse(found['parameters'].get('additive'))
        self.assertFalse(port_materials.inspect_material(source, self.dir / 'materials', 'strict', draw_family='sknp')['supported'])

    def test_block_compressed_normal_maps_convert(self):
        for fmt, code, size in ((34, b'ATI2', 16), (35, b'ATI1', 8)):
            source = self.dir / f'{fmt}.vtf'
            source.write_bytes(vtf(fmt, bytes(range(size))))
            dds = porting_core.convert_vtf(source, self.dir / f'{fmt}.dds').read_bytes()
            self.assertEqual((dds[84:88], dds[128:]), (code, bytes(range(size))))

    def test_maps_that_are_not_block_compressed_keep_every_texel(self):
        from port_vmt_surface_model import _maps, _r8_from_bc2

        texels = bytes(range(64))
        path = self.dir / 'plain.vtf'
        path.write_bytes(vtf(0, texels))
        maps = _maps({'maps': dict.fromkeys(('color', 'normal', 'specular'), 'plain'), 'alpha': False}, lambda name: path)
        code = lambda data: (struct.unpack_from('<I', data, 128)[0], data[148:])  # noqa: E731
        opaque = b''.join(texels[i : i + 3] + b'\xff' for i in range(0, 64, 4))
        self.assertEqual(code(maps['0']), (29, opaque))
        self.assertEqual(code(maps['3']), (29, opaque))
        self.assertEqual(code(maps['2']), (61, texels[3::4]))
        self.assertEqual(code(maps['1']), (49, b''.join(texels[i : i + 2] for i in range(0, 64, 4))))
        self.assertEqual(_r8_from_bc2(4, 2, 1, bytes.fromhex('10325476') + bytes(12)), bytes(17 * i for i in range(8)))
        root = self.dir / 'export'
        root.mkdir()
        from import_opaque_fix import texture_for_slot

        for slot, data in maps.items():
            (root / f'{slot}.dds').write_bytes(data)
            self.assertTrue(texture_for_slot(root.resolve(), f'{slot}.rpak', slot, extended=True).is_file())

    def test_added_skins_keep_the_first_and_share_materials(self):
        looks = [('red', {'a/Body': 'a/body_red'}), ('blue', {'a\\body': 'a/body_red', 'a/head': 'a/head_blue'})]
        data, numbers = add_skins(model(['a/body', 'a/head']), looks)
        parsed = parse_model(data)
        self.assertEqual((numbers, parsed.materials), ([1, 2], ['a/body', 'a/head', 'a/body_red', 'a/head_blue']))
        self.assertEqual(parsed.skins, [(0, 1), (2, 1), (2, 3)])
        again, numbers = add_skins(data, [('green', {})])
        self.assertEqual((numbers, parse_model(again).skins[1:]), ([3], [(2, 1), (2, 3), (0, 1)]))
        self.assertEqual(split_names(parse_model(again).keyvalues), ({1: 'red', 2: 'blue', 3: 'green'}, b''))
        with self.assertRaises(ValueError):
            add_skins(data, [('red', {})])

    def test_skin_names_reach_the_finished_model_and_leave_the_key_values(self):
        parsed = parse_model(add_skins(model(['a/body']), [('red', {})])[0])
        parsed.keyvalues = b'prop_data { "base" "x" }\n' + parsed.keyvalues
        out = append_model_sections(bytearray(548), parsed, [1])
        self.assertIn(b'red\0', out)
        self.assertIn(b'prop_data { "base" "x" }', out)
        self.assertNotIn(b'skin_names', out)


def library(rows, blocks=()):
    """A version 52 animation library: rows are (clip, activity, animation, layer or None), each with 1 animation of its own number."""
    out, count = bytearray(408), 1 + max(row[2] for row in rows)
    out[:4] = b'IDST'
    struct.pack_into('<i', out, 4, 52)
    anims, seqs = len(out), len(out) + 100 * count
    out += bytes(100 * count + 212 * len(rows))

    def add(raw):
        out.extend(raw)
        return len(out) - len(raw)

    for i in range(count):
        at = anims + 100 * i
        struct.pack_into('<2i', out, at, -at, add(b'anim%d\0' % i) - at)
        struct.pack_into('<f2i', out, at + 8, 30.0, 0, 5)
        struct.pack_into('<2i', out, at + 80, add(struct.pack('<6i', 0, add(b'DATA%d' % i) - at, int(i in blocks), 40 + i, 0, 0)) - at, 4)
    for i, (clip, activity, animation, layer) in enumerate(rows):
        at = seqs + 212 * i
        struct.pack_into('<3i', out, at, -at, add(clip.encode() + b'\0') - at, add(activity.encode() + b'\0') - at)
        struct.pack_into('<2i', out, at + 56, 1, add(struct.pack('<h', animation)) - at)
        if layer is not None:
            struct.pack_into('<2i', out, at + 148, 1, add(struct.pack('<hhi4f', layer, 0, 0, 0, 0, 0, 0)) - at)
    struct.pack_into('<4i', out, 180, count, anims, len(rows), seqs)
    return bytes(out)


class ChosenAnimations(unittest.TestCase):
    ROWS = [('walk', 'ACT_WALK', 0, None), ('aim', '', 1, None), ('salute', 'ACT_IDLE', 2, 1), ('run', 'ACT_RUN', 3, None)]

    def test_kept_clips_bring_their_layers_and_lose_taken_activities(self):
        kept = keep_sequences(library(self.ROWS), ['Salute'], silent=['act_idle'])
        self.assertEqual(sequences(kept), [('aim', ''), ('salute', '')])
        table = struct.unpack_from('<i', kept, 192)[0] + 212
        layer = struct.unpack_from('<i', kept, table + 152)[0]
        self.assertEqual(struct.unpack_from('<h', kept, table + layer)[0], 0)

    def test_only_played_animations_stay_and_find_their_data(self):
        kept = keep_sequences(library(self.ROWS, blocks=(3,)), ['run', 'walk'])
        count, table, _, rows = struct.unpack_from('<4i', kept, 180)
        self.assertEqual(count, 2)
        for number, (name, data) in enumerate(((b'anim0', b'DATA0'), (b'anim3', b'DATA3'))):
            at = table + 100 * number
            self.assertEqual(kept[at + struct.unpack_from('<i', kept, at + 4)[0] :][:5], name)
            sections = struct.unpack_from('<6i', kept, at + struct.unpack_from('<i', kept, at + 80)[0])
            self.assertEqual(kept[at + sections[1] :][:5], data)
            if number:
                self.assertEqual(sections[2:4], (1, 43))  # a place in a block file does not move
            sequence = rows + 212 * number
            blend = sequence + struct.unpack_from('<i', kept, sequence + 60)[0]
            self.assertEqual(struct.unpack_from('<h', kept, blend)[0], number)

    def test_included_models_are_replaced_in_order(self):
        from port_models import included_routes

        names = ['models/b.mdl', 'models/a.mdl']
        self.assertEqual(included_routes(set_includes(model(['m']), names)), names)
        self.assertEqual(included_routes(set_includes(model(['m']), ['models//b.mdl', 'models/a.mdl'])), names)

    def test_a_clip_gets_other_activities_and_events_without_other_motion(self):
        made = relabel_sequences(library(self.ROWS), {'Salute': ['ACT_A', 'ACT_B']}, {'salute': [[0.5, 'AE_X']]})
        self.assertEqual(sequences(made), [('aim', ''), ('salute', ''), ('salute_ACT_A', 'ACT_A'), ('salute_ACT_B', 'ACT_B')])
        count, table = struct.unpack_from('<2i', made, 188)
        blends = []
        for number in range(1, count):
            at = table + 212 * number
            blends.append(struct.unpack_from('<h', made, at + struct.unpack_from('<i', made, at + 60)[0])[0])
            self.assertEqual(struct.unpack_from('<i', made, at + 24)[0], int(number > 1))
        self.assertEqual(blends, [1, 1, 1])
        event = at + struct.unpack_from('<i', made, at + 28)[0]
        self.assertEqual(struct.unpack_from('<f2i', made, event), (0.5, 0, 1024))
        self.assertEqual(made[event + struct.unpack_from('<i', made, event + 76)[0] :][:5], b'AE_X\0')


def boned(data, bones):
    """The model with these bones: (name, length, carries vertices)."""
    out = bytearray(data)
    table = len(out)
    out += bytes(216 * len(bones))
    for i, (name, length, drawn) in enumerate(bones):
        at = table + 216 * i
        struct.pack_into('<2i', out, at, len(out) - at, i - 1)
        struct.pack_into('<3f', out, at + 32, length, 0, 0)
        struct.pack_into('<i', out, at + 160, 0x400 if drawn else 0)
        out += name.encode() + b'\0'
    struct.pack_into('<2i', out, 156, len(bones), table)
    return bytes(out)


class OwnAnimations(unittest.TestCase):
    """The game takes the bone lengths from the model that holds the clip, so clips of a taller body stretch a smaller one."""

    def test_only_the_bones_that_draw_decide_the_build(self):
        from source_set import same_build

        body = boned(model(['m']), [('Hip', 39.37, True), ('prop', 1, False)])
        self.assertTrue(same_build(body, boned(model(['m']), [('hip', 39.38, True), ('prop', 4, False), ('extra', 9, True)])))
        self.assertFalse(same_build(body, boned(model(['m']), [('hip', 35.74, True)])))

    def test_a_body_of_another_build_keeps_its_clips_apart_from_those_of_the_other_game(self):
        from port_models import included_routes
        from source_set import SourceSet

        with tempfile.TemporaryDirectory() as folder:
            root, made, far = Path(folder, 'game'), Path(folder, 'set'), Path(folder, 'far.mdl')
            own = library([('walk', 'ACT_WALK', 0, None), ('mp_run', 'ACT_MP_RUN', 1, None)])
            for name, data in {'models/x/body.mdl': set_includes(boned(library([('pose', '', 0, None)]), [('hip', 35, True)]), ['models/x/core.mdl']), 'models/x/core.mdl': own}.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
            far.write_bytes(set_includes(boned(model(['m']), [('hip', 39, True)]), ['models/x/core.mdl']))
            other = mock.Mock(named_model=lambda name: (1, 2, 3), files=lambda rows: [(far,)])
            source = SourceSet(root, made)
            source.add_models(['models/x/body.mdl'])
            self.assertIsNone(source.animate_like('models/x/body.mdl', 'far', other, 'p'))
            self.assertFalse((made / 'models/x/core.mdl').exists())
            counted = source.animate_own('models/x/body.mdl', 'p', {'MP_Run': ['ACT_RUN', 'ACT_WALK']})
            self.assertEqual(counted, {'ACT_RUN': ['mp_run']})
            names = included_routes((made / 'models/x/body.mdl').read_bytes())
            self.assertEqual(names[0], 'models/p/own/x/core.mdl')
            self.assertEqual((made / names[0]).read_bytes(), own)
            self.assertIn(('mp_run_ACT_RUN', 'ACT_RUN'), sequences((made / names[1]).read_bytes()))
            self.assertEqual(len(names), 2)

    def test_a_clip_is_for_what_the_other_game_uses_the_same_clip_for(self):
        from port_models import included_routes
        from source_set import SourceSet

        with tempfile.TemporaryDirectory() as folder:
            root, made, far = Path(folder, 'game'), Path(folder, 'set'), Path(folder, 'far.mdl')
            core = library([('stand', 'ACT_IDLE_ANGRY', 0, None), ('mp_stand', '', 1, None), ('walk', 'ACT_WALK', 2, None)])
            for name, data in {'models/x/body.mdl': set_includes(boned(library([('pose', '', 0, None)]), [('hip', 35, True)]), ['models/x/core.mdl']), 'models/x/core.mdl': core}.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
            far.write_bytes(library([('Stand', 'ACT_IDLE_COMBAT', 0, None), ('walk', 'ACT_WALK', 1, None), ('grunt_only', 'ACT_SIGNAL', 2, None)]))
            other = mock.Mock(named_model=lambda name: (1, 2, 3) if name == 'models/x/core.mdl' else None, files=lambda rows: [(far,)])
            source = SourceSet(root, made)
            source.add_models(['models/x/body.mdl'])
            counted = source.animate_own('models/x/body.mdl', 'p', {'mp_stand': ['ACT_IDLE_COMBAT', 'ACT_RUN']}, other=other)
            self.assertEqual(counted, {'ACT_IDLE_COMBAT': ['stand'], 'ACT_RUN': ['mp_stand']})
            names = included_routes((made / 'models/x/body.mdl').read_bytes())
            self.assertTrue(all(re.match(r'models/p/own(_[0-9a-f]{8})?/', name) for name in names), names)
            far.write_bytes(library([('a', 'ACT_WALK', 0, None), ('b', 'act_signal', 1, None)]))
            whole = mock.Mock(named_model=lambda name: (1, 2, 3), files=lambda rows: [(far,)])
            self.assertEqual(source.lacks('models/x/body.mdl', 'models/far.mdl', whole), ['ACT_SIGNAL'])
            clips = [row for name in names for row in sequences((made / name).read_bytes())]
            self.assertIn(('stand_ACT_IDLE_COMBAT', 'ACT_IDLE_COMBAT'), clips)
            self.assertNotIn('ACT_SIGNAL', [activity for _, activity in clips])

    def test_no_named_character_is_given_a_grunt(self):
        import json

        plan = json.loads((ROOT / 'mods/tf1-npcs/edits/models.json').read_text(encoding='utf-8'))
        for start, body in plan['counterparts'].items():
            for named in ('models/humans/mcor_hero/', 'models/humans/imc_villain/'):
                self.assertFalse('/grunts/' in body and (start.startswith(named) or named.startswith(start)), start)


class PreparedSet(unittest.TestCase):
    def test_materials_bring_every_file_and_missing_ones_are_named(self):
        from source_set import SourceSet

        with tempfile.TemporaryDirectory() as folder:
            root, made = Path(folder, 'game'), Path(folder, 'set')
            for name, data in {
                'models/x/body.mdl': model(['skin', 'gone']),
                'materials/skin.vmt': b'"VertexLitGeneric" { "$basetexture" "a\\\\skin_col" $bumpmap a/skin_nml }',
                'materials/a/skin_col.vtf': b'1',
                'materials/a/skin_nml.vtf': b'2',
                'materials/a/other.vtf': b'3',
            }.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
            source = SourceSet(root, made)
            source.add_models(['Models\\x\\body.mdl'])
            with mock.patch('resource_model.model.parse_model', return_value=mock.Mock(materials=['skin', 'gone'], material_dirs=[''])):
                self.assertEqual(source.add_materials(), ['gone'])
            self.assertEqual(sorted(p.name for p in (made / 'materials').rglob('*.*')), ['skin.vmt', 'skin_col.vtf', 'skin_nml.vtf'])
            with self.assertRaises(ValueError):
                source.add_models(['models/x/none.mdl'])


    def test_a_model_of_packed_files_has_its_companions_also_when_it_was_read_alone_before(self):
        from source_set import SourceSet

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder, 'work')
            packed = {'models/x/core.mdl': b'mdl', 'models/x/core.ani': b'ani'}

            def unpack(names):
                for name in names:
                    (root / name).parent.mkdir(parents=True, exist_ok=True)
                    (root / name).write_bytes(packed[name])

            unpack(['models/x/core.mdl'])
            path = SourceSet(root, Path(folder, 'set'), mock.Mock(names=packed, unpack=unpack))._game('models/x/core.mdl')
            self.assertEqual(path.with_suffix('.ani').read_bytes(), b'ani')

    def test_animation_models_come_along_and_those_of_a_counterpart_stay(self):
        from source_set import SourceSet

        with tempfile.TemporaryDirectory() as folder:
            root, made = Path(folder, 'game'), Path(folder, 'set')
            for name, data in {
                'models/x/body.mdl': set_includes(model(['m']), ['models/X/core.mdl', 'models/x/kept.mdl', 'models/x/gone.mdl']),
                'models/x/core.mdl': set_includes(model(['m']), ['models/x/deep.mdl']),
                'models/x/core.ani': b'ani', 'models/x/deep.mdl': model(['m']),
                'models/x/kept.mdl': model(['m']), 'models/x/kept.ani': b'ani',
            }.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
            source = SourceSet(root, made)
            source.add_models(['models/x/body.mdl'])
            (made / 'models/x/kept.mdl').write_bytes(other := model(['other']))
            source.add_animations()
            self.assertEqual(sorted(p.name for p in made.rglob('*.*')), ['body.mdl', 'core.ani', 'core.mdl', 'deep.mdl', 'kept.mdl'])
            self.assertEqual((made / 'models/x/kept.mdl').read_bytes(), other)


class SkinnedDecal(unittest.TestCase):
    def test_a_skinned_decal_reads_the_vertices_as_skinned_models_store_them(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting/shader_tool/converter-prototype'))
        from import_skinned_decal import write_skinned_decal
        from port_packages import _shader_abi
        from resource_model.draw_check import UINT, shader_reads

        with tempfile.TemporaryDirectory() as folder:
            report = _shader_abi(write_skinned_decal(Path(folder), 'sknp'))
        self.assertEqual(shader_reads(report), {'POSITION': {UINT}, 'NORMAL': {UINT}})

    def test_a_shader_that_reads_the_alpha_test_threshold_is_no_opaque_layout(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
        from porting_core import shader_module

        shader_contract = shader_module('shader_contract')

        class Data(dict):
            interface = True

        layout = mock.Mock(vertex_color=False)
        for used, found in ((False, layout), (True, None)):
            field = {'name': 'c_alphaTestReference', 'used': used}
            program = {'constant_buffers': [{'fields': [field]}], 'inputs': []}
            with (mock.patch.object(shader_contract, 'programs', lambda report, stage: [program]),
                  mock.patch.object(shader_contract, 'identified_layouts', lambda data, matches: matches)):
                self.assertIs(shader_contract.surface_layout(Data(), [layout]), found)

    def test_a_shader_without_the_vertex_colors_it_reads_gets_its_own_material_name(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
        import porting_core

        shaders = ROOT / 'modules/RePort/porting/shader_tool/converter-prototype'
        sys.path.insert(0, str(shaders))
        from windows_shader_compiler import compile_hlsl

        shader = shaders / 'skinned-color-validation/skinned-color-vs.hlsl'
        for color, reads, names in ((False, True, ['', '_no_vertex_color']), (False, False, ['']), (None, True, ['']), (True, True, [''])):
            seen = []

            def convert(index, row, job, options, reads=reads):
                self.assertFalse(job.exists(), 'the importers only write to a new folder')
                (job / 'assets').mkdir(parents=True)
                seen.append(row.get('_material_variant', ''))
                compile_hlsl(shader, 'vs_5_0', preamble=b'#define RESOURCE_SKIN_VERTEX_COLOR 1\n' if reads else b'')
                return {}

            with tempfile.TemporaryDirectory() as folder, mock.patch.object(porting_core, '_convert_material_row', convert):
                porting_core._convert_material_job(0, {'_material_vertex_color': color}, Path(folder) / 'job', {})
            self.assertEqual(seen, names)


class SmallSections(unittest.TestCase):
    def test_a_section_with_more_bones_than_bytes_is_read(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
        from resource_model.animations import decode_rle_section
        from resource_model.binary import FormatError

        # 26 bones have 14 bytes of flags. None of them moves here.
        self.assertEqual(decode_rle_section(bytes(14), 0, 26, 1), {})
        with self.assertRaises(FormatError):
            decode_rle_section(bytes(12), 0, 26, 1)


class SpecularMaps(unittest.TestCase):
    def test_a_reflection_map_that_is_no_color_is_not_bound_as_specular(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
        from port_materials import parse_vmt
        from port_vmt_surface_model import inspect_surface

        colored = LIT % 0
        plain = colored.replace(' "$reflectiontintcolor" "1"\n', '')
        self.assertIn('specular', inspect_surface(parse_vmt(colored))['maps'])
        read = inspect_surface(parse_vmt(plain))
        self.assertNotIn('specular', read['maps'])
        self.assertTrue(any('$reflectiontintcolor' in note for note in read['warnings']))


class SceneGlass(unittest.TestCase):
    def test_a_surface_that_shows_the_scene_through_a_mask_gets_the_glass_shader(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
        from port_materials import parse_vmt
        from port_vmt_surface_model import inspect_surface, table

        named = lambda *keys: inspect_surface(parse_vmt((LIT % 1)[:-1] + ''.join(f' "{key}" "a/b"\n' for key in keys) + '}'))  # noqa: E731
        plain, glass = named(), named('$cockpitscreentexture', '$cockpitscreenmask')
        self.assertEqual(glass['features'], ['scene'])
        self.assertEqual(glass['shaders'], table()['shaders']['scene'])
        for key in ('$cockpitscreentexture', '$cockpitscreenmask'):
            self.assertEqual(named(key)['shaders'], plain['shaders'])

    def test_a_shader_the_source_game_lacks_for_rigid_models_is_named(self):
        import port_vmt_surface_model

        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'glass.vmt'
            path.write_text((LIT % 0)[:-1] + ' "$cockpitscreentexture" "a/b"\n "$cockpitscreenmask" "a/b"\n}')
            with self.assertRaisesRegex(ValueError, 'scene'):
                port_vmt_surface_model.lift(path, Path(folder), Path(folder), 'rgdp')


class Groups(unittest.TestCase):
    def test_models_that_draw_a_material_with_other_vertices_are_converted_in_another_run(self):
        from types import SimpleNamespace

        import universal_tf2port

        source = SimpleNamespace(root=Path('.'), contents=lambda paths: {'pak': set()})
        unit = lambda name, **draws: {'name': name, 'packages': [], 'materials': [], 'collision': 'mesh', 'draws': draws}
        units = [unit('body', metal='sknp'), unit('panel', metal='rgdc'), unit('arms', metal='sknp', glass='sknp'), unit('crate', wood='rgdc'), {**unit('known'), 'draws': None}]
        del units[-1]['draws']
        groups = universal_tf2port.Port.groups(SimpleNamespace(source=source, is_cockpit=lambda unit: False), units)
        self.assertEqual([[u['name'] for u in g['units']] for g in groups], [['body', 'arms', 'crate', 'known'], ['panel']])

    def test_the_package_with_the_most_materials_is_left_when_the_rest_does_not_go_with_it(self):
        packages = {'most': dict.fromkeys('abc', ()), 'left': dict.fromkeys('ab', ()), 'right': dict.fromkeys('cd', ())}
        choose = lambda names: universal_tf2port.choose_packages(  # noqa: E731
            names, lambda guids: {g: [p for p in packages if g in packages[p]] for g in guids}, lambda some: {p: packages[p] for p in some}, lambda p: 0, set())
        self.assertEqual(choose('abcd'), ['left', 'right'])
        self.assertEqual(choose('abc'), ['most'])
        del packages['left']
        self.assertIsNone(choose('abcd'))

    def test_an_asset_comes_from_the_revision_the_game_loads(self):
        import threading

        import universal_tf2port as tf2port

        with tempfile.TemporaryDirectory() as folder:
            tables = {'common(05)': 'abc', 'common(11)': 'a', 'common_mp(10)': 'bc', 'common_mp(11)': 'bc', 'retired': 'd', 'retired(02)': ''}
            paths = {n: Path(folder) / f'{n}.rpak' for n in tables}
            for path in paths.values():
                path.touch()
            key = {c: tf2port.name_guid(c) for c in 'abcd'}
            held = {str(paths[n]): {key[c]: () for c in tables[n]} for n in tables}
            source = tf2port.Source.__new__(tf2port.Source)
            source.root, source.folders, source.data, source.loose = Path(folder), (Path(folder),), {'patch_suffix': r'\((\d+)\)$', 'label': 'x'}, False
            source._newest, source._reading = {}, threading.Lock()
            source.holders = lambda guids: {g: [p for p in held if g in held[p]] for g in guids}
            source.contents = lambda some: {p: held[p] for p in some}
            port = tf2port.Port(None, source, {}, None, Path(folder) / 'work')
            # The old revision has all 3, which is no reason to take them from it.
            self.assertEqual(port.choose({'materials': list('abc')})['packages'], ['common(11).rpak', 'common_mp(11).rpak'])
            self.assertEqual(port.choose({'materials': list('abc'), 'packages': ['common(05).rpak']})['packages'], ['common(11).rpak', 'common_mp(11).rpak'])
            self.assertEqual(port.choose({'materials': ['d']})['packages'], ['retired.rpak'])  # only an old one has it


class Counterparts(unittest.TestCase):
    def test_the_longest_start_counts_and_a_model_without_libraries_keeps_its_own(self):
        import json

        sys.path.insert(0, str(ROOT / 'modules/ReBuild/ai_authoring'))
        import npc_mods
        import source_set

        with tempfile.TemporaryDirectory() as folder:
            base = Path(folder)
            names = ['models/r/a/one.mdl', 'models/r/b/two.mdl', 'models/r/a/gib.mdl', 'models/other/x.mdl']
            for name in names:
                path = base / 'game' / name
                path.parent.mkdir(parents=True, exist_ok=True)
                data = model(['m'])
                path.write_bytes(data if 'gib' in name else set_includes(data, ['models/own.mdl']))
            seen, setting = [], 'scripts/players/mp/one.set'
            (base / 'game' / setting).parent.mkdir(parents=True)
            (base / 'game' / setting).write_text('key "models/r/a/one.mdl"')
            plan = base / 'plan.json'
            plan.write_text(json.dumps({'game': 'one', 'other': 'two', 'counterparts': {'models/r/': 'far', 'models/r/a/': 'near'}, 'clips_below': 'p', 'extra': names}))
            job = mock.Mock(sources={'one': base / 'game', 'two': base}, work=base / 'work')
            with (
                mock.patch.object(npc_mods, 'marked_models', return_value=[]),
                mock.patch.object(npc_mods, 'port', side_effect=lambda *_, source, **kwargs: seen.append((source[1] / setting).is_file())) as port,
                mock.patch.object(source_set.SourceSet, 'animate_like') as like,
                mock.patch.object(source_set.SourceSet, 'animate_own', return_value={}) as own,
                mock.patch.object(source_set.SourceSet, 'add_materials', return_value=[]),
                mock.patch.object(universal_tf2port, 'Source', side_effect=lambda tools, profile, ident, root: mock.Mock(root=Path(root), loose=True, data={'cockpits': ['scripts/players/', 'key']})),
                mock.patch.object(universal_tf2port, 'Tools'),
            ):
                npc_mods.port_with_counterparts(job, base, 'pack', plan)
            self.assertEqual([call.args[:2] for call in like.call_args_list], [(names[0], 'near'), (names[1], 'far')])
            self.assertEqual([call.args[0] for call in own.call_args_list], [names[3]])
            self.assertIs(own.call_args.kwargs['other'], like.call_args.args[2])
            self.assertEqual(port.call_args.kwargs['source'][0], 'one')
            self.assertEqual(seen, [True])  # they tell the port which models are cockpits


class PackingTools(unittest.TestCase):
    def test_a_missing_packer_stops_a_port_before_it_reads_or_converts(self):
        import porting_cli

        with tempfile.TemporaryDirectory() as folder:
            there, lost = Path(folder, 'rsx.exe'), Path(folder, 'packer.exe')
            there.touch()
            for later in ('--pack', '--merged-later'):
                args = porting_cli.parser().parse_args(['port', 'a.mdl', '--output', folder, '--rsx', str(there), '--repak', str(lost), later])
                with mock.patch.object(porting_cli, 'inputs_and_target') as read, self.assertRaisesRegex(ValueError, r'Locate RePackage \(.*packer\.exe\) before'):
                    porting_cli.execute(args, lambda *a: None, None)
                read.assert_not_called()


class PlannedModels(unittest.TestCase):
    def test_a_mod_takes_the_drawn_models_no_other_mod_brings(self):
        import json

        sys.path.insert(0, str(ROOT / 'modules/ReBuild/ai_authoring'))
        import npc_mods

        with tempfile.TemporaryDirectory() as folder:
            root, mods = Path(folder, 'game'), Path(folder, 'mods')
            files = [root / 'models' / n for n in ('a/one.mdl', 'a/one.vvd', 'a/clips.mdl', 'a/clips.vvd', 'b/two.mdl', 'b/two.vvd',
                                                   'b/bad.mdl', 'b/bad.vvd', 'b/named.mdl', 'b/named.vvd', 'b/no_mesh.mdl')]
            plans = {'first': {'below': ['models/a/']},
                     'rest': {'below': ['models/'], 'not_in': ['first'], 'leave_out': {'models/b/bad.mdl': 'why'}, 'extra': ['models/x.mdl']}}
            for path in [*files, *(mods / m / 'edits/models.json' for m in plans)]:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(path.name.encode())
            for mod, plan in plans.items():
                (mods / mod / 'edits/models.json').write_text(json.dumps(plan))
            (mods / 'first/type.txt').write_text('"model" "@models/b/named.mdl@"')
            with mock.patch('port_models.included_routes', lambda data: ['models\\A\\clips.mdl'] if data == b'one.mdl' else []):
                found = {m: npc_mods.planned_models(root, plan, mods) for m, plan in plans.items()}
        self.assertEqual(found, {'first': ['models/a/one.mdl'], 'rest': ['models/x.mdl', 'models/b/two.mdl']})


class LoadedTypes(unittest.TestCase):
    def test_every_type_loads_what_no_script_of_the_mod_loads(self):
        import npc_mods
        with tempfile.TemporaryDirectory() as base:
            mod = Path(base)
            (mod / 'mod.vdf').write_text('"Mod"\n{\n"id" "Some.Mod"\n}\n')
            types = mod / 'overrides' / npc_mods.SETTINGS['folder']
            types.mkdir(parents=True)
            for name, model, gun in (('npc_a', 'mdl/ports/a.rmdl', 'mp_weapon_one'), ('npc_b', 'mdl/ports/b.rmdl', 'mp_weapon_two')):
                (types / (name + '.txt')).write_text(f'#base "npc_soldier.txt"\n\n{name}\n{{\n    DefaultModelName "{model}"\n    DefaultModelName_IMC "{model}"\n    DefaultWeapon "{gun}"\n}}\n')
            game = mod / 'game'
            (game / npc_mods.SETTINGS['folder']).mkdir(parents=True)
            (game / npc_mods.SETTINGS['folder'] / 'npc_soldier.txt').write_text('npc_soldier\n{\n    BaseClass "npc_soldier"\n}\n')
            scripts = mod / npc_mods.SCRIPTS
            scripts.mkdir(parents=True)
            (scripts / 'own.gnut').write_text('PrecacheModel( $"mdl/ports/a.rmdl" )\nPrecacheWeapon( "mp_weapon_one" )\n')
            (scripts / 'scripts.rson').write_text('When: "SERVER"\nScripts:\n[\n    own.gnut\n]\n')
            self.assertEqual(npc_mods.precache_types(game, mod), (['mdl/ports/b.rmdl'], ['mp_weapon_two']))
            made = (scripts / 'some_mod_precache.gnut').read_text()
            self.assertIn('void function CodeCallback_Some_Mod_ModInit()', made)
            self.assertIn('PrecacheModel( $"mdl/ports/b.rmdl" )', made)
            # Season 3 gives an NPC no weapon by itself. Only the type whose weapon no script of the mod names is armed here.
            self.assertIn('AddSpawnCallback( "npc_soldier", Some_Mod_Arm )', made)
            self.assertIn('"npc_b"', made)
            self.assertNotIn('"npc_a"', made)
            rows = (scripts / 'scripts.rson').read_text()
            self.assertIn('own.gnut', rows)
            self.assertIn('some_mod_precache.gnut', rows)
            self.assertEqual(npc_mods.precache_types(game, mod), ([], []))


class DrawCheck(unittest.TestCase):
    """2 triangles on 2 bones, each corner 10 units from the next."""

    MATERIAL = 0x1234

    def files(self, folder, packed):
        from resource_model.geometry import GeometryLod, GeometryMesh, Vertex, encode_vg

        corners = [((0, 0, z), ((1.0,), (0,))) for z in (0, 10)] + [((0, 10, z), ((0.5, 0.5), (0, 1))) for z in (0, 10)]
        vertices = [Vertex(p, (1.0, 0.0, 0.0), (0.0, 0.0), (0.0, 1.0, 0.0, 1.0), *skin) for p, skin in corners]
        lod = GeometryLod([GeometryMesh(vertices, [0, 1, 2, 1, 2, 3], (0, 0, 0))], 0.0)
        model = bytearray(0x200)

        def table(field, count, record):
            struct.pack_into('<2i', model, field, count, len(model))
            model.extend(record)

        bones = bytearray(2 * 0xB8)
        for i, parent in enumerate((-1, 0)):
            struct.pack_into('<2i', bones, i * 0xB8, len(bones) - i * 0xB8, parent)
        table(0xA0, 2, bones + b'bone\0\0\0\0')
        table(0xD0, 1, struct.pack('<iQ', 0, self.MATERIAL))
        struct.pack_into('<3i', model, 0xE0, 1, 1, len(model))
        model.extend(bytes(4))
        table(0xEC, 1, struct.pack('<4i', 0, 1, 1, 16))
        model.extend(bytes(76) + struct.pack('<2i', 1, 0x88) + bytes(0x88 - 84) + bytes(92))
        paths = Path(folder) / 'body.rmdl', Path(folder) / 'body.vg'
        paths[0].write_bytes(model)
        paths[1].write_bytes(encode_vg([lod], 2, native_skin=True, packed_positions=packed))
        return paths

    def test_a_model_must_store_positions_the_way_its_shaders_read_them(self):
        from resource_model import draw_check as check

        still = (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
        turned = (0, -1, 0, 5, 1, 0, 0, 0, 0, 0, 1, 0)
        with tempfile.TemporaryDirectory() as folder:
            for packed in (True, False):
                files = self.files(folder, packed)
                for read in (check.UINT, check.FLOAT):
                    reads = {self.MATERIAL: {'POSITION': {read}, 'NORMAL': {check.UINT}}}
                    model = check.Model(*(p.read_bytes() for p in files))
                    torn, edges, _ = check.torn_edges(model, [still, turned], reads)
                    self.assertEqual(edges, 5)
                    if packed == (read == check.UINT):
                        self.assertEqual(torn, 0)
                        self.assertEqual(check.check_model(*files, reads)['meshes'], 1)
                    else:
                        if read == check.UINT:  # read the other way every corner lands near 0, which tears nothing
                            self.assertGreater(torn, 0)
                        self.assertIn('POSITION is stored as', check.problem((*files, reads, ())))

    def test_the_pack_step_checks_models_with_every_pass_of_their_materials(self):
        import json
        import port_packages

        with tempfile.TemporaryDirectory() as folder:
            self.files(folder, False)
            for name, data in (('look', {'shaderSet': '0x0', '$depthShadowMaterial': 'shade.rpak'}), ('shade', {'shaderSet': 'set.rpak'})):
                (Path(folder) / f'{name}.json').write_text(json.dumps(data))
            (Path(folder) / 'set.msw').write_bytes(b'')
            files = [{'_type': 'mdl_', '_path': 'body.rmdl'}, {'_type': 'matl', '_path': 'look.rpak', '$guid': self.MATERIAL},
                     {'_type': 'matl', '_path': 'shade.rpak'}, {'_type': 'shds', '_path': 'set.rpak'}]
            for kind, fails in ((1, True), (3, False)):
                field = {'semantic': 'POSITION', 'index': 0, 'component_type': kind, 'used_mask': 7}
                report = {'stages': [{'stage': 'vertex', 'variants': [{'abi': {'inputs': [field]}}]}]}
                with mock.patch.object(port_packages, '_shader_abi', return_value=report):
                    manifest = {'version': 8, 'assetsDir': folder, 'files': files}
                    if fails:
                        with self.assertRaisesRegex(ValueError, 'body.rmdl would not draw'):
                            port_packages.validate_models_draw(manifest)
                    else:
                        self.assertEqual(port_packages.validate_models_draw(manifest), {'models_checked': 1})


class FinishedRoutes(unittest.TestCase):
    """What a porter gave each source file, read from the finished pak."""

    def find(self, names, *units):
        rows = {str(i): {'type': 'mdl_' if n.endswith('.rmdl') else 'arig', 'name': n} for i, n in enumerate(names)}
        with mock.patch.object(universal_tf2port, 'made', return_value=rows):
            return universal_tf2port.finished_routes(None, universal_tf2port.load_profile(), 'x.rpak',
                                                     [{'name': n, 'source': n, 'sha256': h * 64} for n, h in units])

    def test_animation_only_model_is_its_rig(self):
        body, rig, library = 'mdl/ports/grunt_aaaaaaaa/grunt.rmdl', 'mdl/ports/grunt_aaaaaaaa/grunt.rrig', 'animrig/ports/core_0123456789ab/core.rrig'
        self.assertEqual(self.find([body, rig, library], ('models/a/grunt.mdl', 'a'), ('models/a/core.mdl', 'b')),
                         {'models/a/grunt.mdl': body, 'models/a/core.mdl': library})

    def test_missing_or_double_is_an_error(self):
        library = 'animrig/ports/core_%s/core.rrig'
        for names in ([], [library % ('0' * 12), library % ('1' * 12)]):
            with self.assertRaises(ValueError):
                self.find(names, ('models/a/core.mdl', 'b'))


class WeakSpotTests(unittest.TestCase):
    TEXT = b'mdlkeyvalue { crit_data { "hitbox0" "%d" "hitbox1" "0" } hit_data { "hip" { "hitbox1" "1" } } }\0'

    def flags(self, box):
        text = self.TEXT % box
        head, sets, boxes = 512, 512, 536  # 2 sets of 3 boxes
        data = bytearray(boxes + 6 * 68)
        struct.pack_into('<ii', data, 172, 2, sets)
        for i in range(2):
            struct.pack_into('<iii', data, sets + 12 * i, 0, 3, boxes + 3 * 68 * i - sets - 12 * i)
        struct.pack_into('<ii', data, 312, len(data), len(text))
        source = type('Rig', (), {'source': bytes(data + text), 'version': 52, 'bones': [None]})
        out = _Append(bytearray(head))
        _metadata(source, out)
        count, at = struct.unpack_from('<ii', out.data, 176)
        found = []
        for i in range(count):
            n, relative = struct.unpack_from('<ii', out.data, at + 12 * i + 4)
            found.append([struct.unpack_from('<i', out.data, at + 12 * i + relative + 44 * j + 36)[0] for j in range(n)])
        return found

    def test_the_listed_boxes_of_the_first_set_get_the_flag(self):
        self.assertEqual(critical_boxes(self.TEXT % 2), {0, 2})
        self.assertEqual(self.flags(2), [[1, 0, 1], [0, 0, 0]])

    def test_a_weak_spot_without_a_box_stops_the_port(self):
        with self.assertRaises(RigError):
            self.flags(3)


if __name__ == '__main__':
    unittest.main()
