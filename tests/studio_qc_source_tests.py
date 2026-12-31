"""QC and SMD sources of real projects compile: what a source leaves out or repeats is named, not refused.
Needs a built remdl.exe."""

from pathlib import Path
import struct
import tempfile
import unittest

from studio_break_tests import CORNERS, REMDL, box, only, remdl

HEAD = '$cdmaterials "test"\n'
BODY = '$modelname "test/box.mdl"\n' + HEAD + '$body "body" "box.smd"\n'


def moving(distance, frames=11):
    """The skeleton of the box, moving forward."""
    rows = [row for frame in range(frames)
            for row in (f'time {frame}', f'0 {distance * frame / (frames - 1)} 0 0 0 0 0')]
    return '\n'.join(['version 1', 'nodes', '0 "root" -1', 'end', 'skeleton', *rows, 'end', ''])


def shifted(offset):
    """2 boxes side by side in 1 mesh."""
    lines, extra = box().splitlines(), []
    start = lines.index('triangles') + 1
    for line in lines[start:-1]:
        parts = line.split()
        if len(parts) > 3:
            parts[1] = str(float(parts[1]) + offset)
        extra.append(' '.join(parts))
    return '\n'.join(lines[:-1] + extra + ['end', ''])


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class QcSources(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)
        (self.dir / 'box.smd').write_text(box())
        (self.dir / 'pair.smd').write_text(shifted(100))
        (self.dir / 'walk.smd').write_text(moving(50))
        (self.dir / 'run.smd').write_text(moving(200))

    def compile(self, text, target='tf2', name='box'):
        qc = self.dir / f'{name}.qc'
        qc.write_text(text)
        out = self.dir / f'out-{name}-{target}'
        done = remdl('compile', '--target', target, '--out', out, qc)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        return out, done.stderr

    def decompile(self, model, name):
        out = self.dir / f'source-{name}'
        done = remdl('decompile', model, '--out', out)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        return out

    def test_name_comes_from_the_qc(self):
        for target, suffix in (('tf2', '.mdl'), ('apex-s3', '.rmdl')):
            out, _ = self.compile(HEAD + '$body "body" "box.smd"\n', target, 'crate')
            self.assertEqual(only(out, suffix).stem, 'crate')

    def test_source_folder_that_moved(self):
        _, notes = self.compile(BODY.replace('box.smd', 'old/project/box.smd'))
        self.assertIn('same name near the QC', notes)

    def test_missing_source_is_an_error(self):
        qc = self.dir / 'gone.qc'
        qc.write_text(BODY.replace('box.smd', 'gone.smd'))
        done = remdl('compile', '--target', 'tf2', '--out', self.dir / 'gone', qc)
        self.assertNotEqual(done.returncode, 0)
        self.assertIn('gone.smd', done.stderr)

    def test_repeated_sequence_names(self):
        out, notes = self.compile(BODY + '$sequence "idle" "box.smd"\n$sequence "idle" "walk.smd"\n')
        self.assertIn('idle_2', notes)
        self.assertIn(b'idle_2\0', only(out, '.mdl').read_bytes())

    def test_lod_levels(self):
        out, _ = self.compile(BODY + '$sequence "idle" "box.smd"\n'
                              '$lod 20 {\nreplacemodel "box.smd" "pair.smd"\n}\n'
                              '$lod 60 {\nreplacemodel "box.smd" "box.smd"\n}\n')
        data = only(out, '.mdl').read_bytes()
        strips = struct.unpack_from('<i', data, 0x1AC)[0]
        self.assertEqual(struct.unpack_from('<i', data, strips + 20)[0], 3)

    def test_separate_collision_pieces(self):
        for target in ('tf2', 'apex-s3'):
            self.compile(BODY + '$collisionmodel "pair.smd" {\n$concave\n}\n', target)
        model = only(self.dir / 'out-box-tf2', '.mdl')
        source = self.decompile(model, 'pieces')
        corners = {tuple(round(float(value)) for value in line.split()[1:4])
                   for file in source.rglob('*.smd') if 'collision' in file.name or 'phys' in file.name
                   for line in file.read_text().split('triangles')[-1].splitlines() if len(line.split()) > 6}
        # A hull around both boxes would hold the same outer corners and lose the 8 between them.
        self.assertEqual(corners, set(CORNERS) | {(x + 100, y, z) for x, y, z in CORNERS})

    def test_animations_without_a_mesh(self):
        text = '$modelname "test/moves.mdl"\n$sequence "walk" "walk.smd" loop\n'
        out, _ = self.compile(text, 'tf2', 'moves')
        model = only(out, '.mdl')
        source = self.decompile(model, 'moves')
        self.assertIn('$sequence', only(source, '.qc').read_text())
        out, _ = self.compile(text, 'apex-s3', 'moves')
        only(out, '.rrig')
        self.assertTrue(list(out.rglob('*.rseq')))

    def test_each_blended_animation_keeps_its_motion(self):
        for name, distance in (('walk', 50), ('run', 200)):
            (self.dir / f'{name}.motion').write_text(
                ''.join(f'{frame} {distance * frame / 10} 0 0 0\n' for frame in range(11)))
        out, _ = self.compile(BODY + '$poseparameter "speed" 0 1\n'
                              '$sequence "move" {\n"walk.smd"\n"run.smd"\nblend "speed" 0 1\nloop\n'
                              'rootmotion "walk.motion" "run.motion"\n}\n')
        source = self.decompile(only(out, '.mdl'), 'blend')
        ends = sorted(round(max(abs(float(value)) for value in file.read_text().split()[-4:]))
                      for file in source.rglob('*.motion'))
        self.assertEqual(ends, [50, 200])

    def test_key_values_in_the_sequence_line(self):
        for target, kind in (('tf2', '.mdl'), ('apex-s3', '.rmdl')):
            out, _ = self.compile(BODY + '$sequence "idle" "walk.smd" loop keyvalues { "aa" { "bb" "cc" } }\n', target)
            source = self.decompile(only(out, kind), 'keys-' + target)
            self.assertEqual(only(source, '.qc').read_text().count('$sequence'), 1)
            self.assertIn('bb', ''.join(file.read_text() for file in source.rglob('*.json')))

    def test_an_unknown_word_in_a_sequence_is_named(self):
        qc = self.dir / 'typo.qc'
        qc.write_text(BODY + '$sequence "idle" "walk.smd" lopp\n')
        done = remdl('compile', '--target', 'tf2', '--out', self.dir / 'typo', qc)
        self.assertNotEqual(done.returncode, 0)
        self.assertIn('lopp is neither an option nor a file', done.stderr)

    def test_an_animation_no_sequence_uses_is_named(self):
        text = BODY + '$animation "a" "walk.smd"\n$animation "b" "run.smd"\n$sequence "s" "a"\n'
        for target in ('tf2', 'apex-s3'):
            said = self.compile(text, target)[1]
            self.assertIn('No $sequence uses b.', said)
            self.assertNotIn('uses a', said)

    def test_a_layer_of_the_same_model_keeps_its_name(self):
        text = BODY + '$sequence "top" "walk.smd"\n$sequence "idle" "walk.smd" addlayer "top"\n'
        out, _ = self.compile(text, 'apex-s3')
        source = self.decompile(only(out, '.rmdl'), 'layers')
        recipe = only(source, '.qc').read_text()
        self.assertRegex(recipe, r'autolayer "top"')
        # The recipe serves both games, under any model path.
        for target in ('tf2', 'apex-s3'):
            result = remdl('compile', only(source, '.qc'), '--target', target, '--out', self.dir / ('again-' + target))
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
