"""The camera of first person moves that the source game has but never shows. Small fixtures, no game needed."""

import hashlib
import json
import math
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
from pilots import first_person_moves  # noqa: E402
from resource_model.animations import FILE_BYTES, Animation, Sequence, _sampled_sections, parse_rseq, write_rseq  # noqa: E402
from resource_model.first_person_camera import EyeCamera  # noqa: E402
from resource_model.format_profiles import studio, studio_shift_from  # noqa: E402

SCRIPT = '''
void function Init()
{
	AddMoves( "big", "big", true )
	AddMoves( "small", "small" )
	// AddMoves( "gone", "gone", true )
}

void function AddMoves( string titan, string kind, bool outside = false )
{
	foreach ( item in Array )
	{
		local other = "pt_mount_" + kind + "_" + item
		local own = "ptpov_mount_" + kind + "_" + item

		if ( outside )
			own = ""
	}
}
'''
BONES = ('root', -1, (0, 0, 0)), ('body', 0, (0, 0, 40)), ('neck', 1, (0, 0, 20)), ('head', 2, (0, 0, 6)), ('arm', 1, (0, 20, 15)), \
        ('hand', 4, (0, 20, 0)), ('view_base', 0, (0, 0, 60)), ('view', 6, (4, 0, 8))
HEAD, VIEW = 3, 7


def model(view='CAMERA', version=53):
    """A first person model: bones, 1 attachment and 1 sequence with an activity of the view model."""
    shift, stride = studio('header_shift', version), studio('bone_stride', version)
    out = bytearray(512)
    struct.pack_into('<4si', out, 0, b'IDST', version)

    def text(base, field, value):
        struct.pack_into('<i', out, base + field, len(out) - base)
        out.extend(value.encode() + b'\0')

    table = len(out)
    struct.pack_into('<2i', out, 156 + shift, len(BONES), table)
    out += bytes(stride * len(BONES))
    for at, (name, parent, place) in enumerate(BONES):
        struct.pack_into('<i3f', out, table + at * stride + 4, parent, *(0, 0, 0))
        struct.pack_into('<3f4f', out, table + at * stride + 32, *place, 0, 0, 0, 1)
        text(table + at * stride, 0, name)
    table = len(out)
    struct.pack_into('<2i', out, 244 - studio_shift_from(54, version), 1, table)
    out += bytes(studio('ikchain_stride', version))
    struct.pack_into('<i', out, table + 8, VIEW if view == 'CAMERA' else 5)
    text(table, 0, view)
    table = len(out)
    struct.pack_into('<2i', out, 188 + shift, 1, table)
    out += bytes(studio('seqdesc_stride', version))
    text(table, 8, 'ACT_VM_IDLE')
    return bytes(out)


def move(frames, away):
    """A walk forward with the view at the eyes, or away from the body in the middle of the move."""
    samples = {1: {'position': [(float(i), 0.0, 0.0) for i in range(frames)]},
               3: {'rotation': [(0.0, 0.0, i / frames) for i in range(frames)]},
               7: {'position': [(float(i) - away * (0 < i < frames - 1), 0.0, 0.0) for i in range(frames)]}}
    animation = Animation('move', 30.0, 0x20000, frames)  # it has tracks
    _sampled_sections(animation, len(BONES), samples, None, maximum_bytes=FILE_BYTES)
    return animation


def distances(camera, animation):
    samples = camera._samples(animation)
    return [math.dist(camera._place(VIEW, samples, i)[0], camera._place(HEAD, samples, i)[0]) for i in range(animation.frames)]


class EyeCameras(unittest.TestCase):
    def test_the_camera_and_the_head_come_from_the_model(self):
        for view in ('CAMERA', 'KNIFE'):  # an animation library lacks the attachment of the engine
            camera = EyeCamera.of(model(view))
            self.assertEqual((camera.camera, camera.head), (VIEW, HEAD), view)

    def test_only_a_camera_outside_the_body_is_brought_back(self):
        camera = EyeCamera.of(model())
        for frames in (2, 30, 61, 62, 123, 200):  # in 1 part, and in sections with and without a full last one
            good, bad = move(frames, 0), move(frames, 400)
            before = list(good.sections)
            self.assertFalse(camera.bring_back(good, maximum_bytes=FILE_BYTES))
            self.assertEqual(good.sections, before)
            self.assertEqual(camera.bring_back(bad, maximum_bytes=FILE_BYTES), frames > 2)
            if frames > 2:
                at_rest = math.hypot(*camera.eyes[0])
                self.assertTrue(all(abs(d - at_rest) < .05 for d in distances(camera, bad)), frames)
                self.assertFalse(camera.is_outside(bad))
                samples = camera._samples(bad)
                self.assertAlmostEqual(samples[1]['position'][frames - 1][0], frames - 1, 1)


class Moves(unittest.TestCase):
    def test_the_script_tells_which_moves_are_never_shown(self):
        found = first_person_moves.Cameras(first_person_moves.unshown(SCRIPT)).moves
        self.assertTrue(found.fullmatch('ptpov_mount_big_front'))
        for name in ('ptpov_mount_small_front', 'ptpov_mount_gone_front', 'pt_mount_big_front', 'ptpov_dismount_big_front'):
            self.assertFalse(found.fullmatch(name), name)
        with self.assertRaises(ValueError):
            first_person_moves.unshown(SCRIPT.replace('true', 'false'))

    def test_a_project_gets_the_cameras_of_the_named_moves_only(self):
        with tempfile.TemporaryDirectory() as folder:
            source, run = Path(folder, 'arms.mdl'), Path(folder, 'run1')
            source.write_bytes(model())
            (run / 'assets').mkdir(parents=True)
            (run / 'provenance').mkdir()
            outputs = {}
            for name, away in (('ptpov_mount_big_front', 400), ('ptpov_mount_big_back', 0), ('ptpov_cinematic', 400)):
                made = Sequence(name, scalars={68: 1, 72: 1}, animations=[move(90, away)], blends=[0], weights=[1.0] * len(BONES))
                data = write_rseq(made)
                (run / 'assets' / (name + '.rseq')).write_bytes(data)
                outputs[name + '.rseq'] = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
            (run / 'build.json').write_text(json.dumps(
                {'assetsDir': str(run / 'assets'), 'files': [{'_type': 'aseq', '_path': name} for name in outputs]}))
            (run / 'provenance/project-1.json').write_text(json.dumps({
                'target': 'Apex Season 3', 'outputs': outputs, 'jobs': {'arms': {'outputs': outputs}},
                'plan': {'jobs': [{'identity': 'arms', 'source': str(source), 'source_sha256': hashlib.sha256(model()).hexdigest()}]}}))
            before = {name: (run / 'assets' / name).read_bytes() for name in outputs}

            cameras = first_person_moves.Cameras(first_person_moves.unshown(SCRIPT))
            made, = cameras.link([run / 'build.json'])
            after = {name: Path(json.loads(made.read_text())['assetsDir'], name).read_bytes() for name in outputs}
            self.assertEqual({name for name in outputs if before[name] != after[name]}, {'ptpov_mount_big_front.rseq'})
            self.assertEqual((cameras.seen, cameras.changed), ({'ptpov_mount_big_front', 'ptpov_mount_big_back'}, {'ptpov_mount_big_front'}))
            self.assertEqual({name: (run / 'assets' / name).read_bytes() for name in outputs}, before)
            animation, = parse_rseq(after['ptpov_mount_big_front.rseq'], len(BONES)).animations
            self.assertFalse(EyeCamera.of(model()).is_outside(animation))
            receipt = json.loads((made.parent / 'provenance/project-1.json').read_text())
            digest = hashlib.sha256(after['ptpov_mount_big_front.rseq']).hexdigest()
            self.assertEqual(receipt['outputs']['ptpov_mount_big_front.rseq']['sha256'], digest)

            again = first_person_moves.Cameras(first_person_moves.unshown(SCRIPT))
            again.link([made])
            self.assertEqual(again.changed, set())

    def test_a_script_edit_that_shows_the_moves_comes_with_their_cameras(self):
        """The edit of the Titans keeps the names that the script of Titanfall 2 takes away, so the pilots must finish the moves."""
        bundled, keeps = ROOT / 'modules/ReDeploy/bundled', []
        for path in bundled.glob('*/edits/*.json'):
            scripts = json.loads(path.read_text(encoding='utf-8'))
            for script, edits in scripts.items() if isinstance(scripts, dict) else ():
                keeps += [script for edit in (edits if isinstance(edits, list) else ()) if isinstance(edit, dict) and re.search(r'^\^first\w+ = ""\$$', edit.get('to', ''))]
        recipe = (bundled / 'tf2-pilots/recipe.py').read_text(encoding='utf-8')
        self.assertIn('titan/sh_titan_embark.gnut', keeps)
        self.assertIn('cameras.link(', recipe)
        for script in keeps:
            self.assertIn(f"'scripts/vscripts/{script}'", recipe)


if __name__ == '__main__':
    unittest.main()
