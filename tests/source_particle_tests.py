"""Particle operators of Titanfall 2 in the layout of Season 3. The expected bytes are those of Season 3's own copies of the same effects."""

import contextlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'modules/RePort/porting'))
import pcf_pipeline  # noqa: E402
from pcf_compare import compare_one  # noqa: E402
from pcf_io import loads  # noqa: E402
from pcf_operator_codecs import UnsupportedOperator, compile_operator  # noqa: E402
from pcf_to_efct import compile_header, load_root_profile  # noqa: E402

KINDS = {bool: 4, int: 2, float: 3, str: 5, list: 23}
IDENT = '00000000-0000-0000-0000-000000000001'


def payload(name, group, **fields):
    values = {'functionName': name, **fields.pop('named', {}), **fields}
    attributes = {k: {'type': KINDS[type(v)], 'value': v} for k, v in values.items()}
    return bytes.fromhex(compile_operator({'id': IDENT, 'attributes': attributes}, group)['payloadHex'])


class SourceParticles(unittest.TestCase):
    def test_epitrochoid(self):
        name, group = 'Position Along Epitrochoid', 'initializers'
        named = {
            'first dimension 0-2 (-1 disables)': 2, 'radius 1': 7.0, 'radius 2': -3.5, 'point offset': 3.0, 'particle density': 0.4,
            'use particle count instead of creation time': True, 'offset from existing position': True,
        }  # fmt: skip
        self.assertEqual(payload(name, group, named=named), struct.pack('<4i4f4B', 2, 1, 0, -1, 0.4, 3.0, 7.0, -3.5, 1, 0, 1, 0))
        # A source file leaves out the values that the source game has by itself.
        self.assertEqual(payload(name, group), struct.pack('<4i4f4B', 0, 1, 0, -1, 10.0, 4.0, 40.0, 24.0, 0, 0, 0, 0))

    def test_difference_to_the_previous_particle(self):
        named = {
            'difference minimum': 7.9, 'difference maximum': 8.0, 'output field': 16, 'output minimum': 1.0, 'output maximum': 0.0,
            'also set ouput to previous particle': True,
        }  # fmt: skip
        found = payload('Remap Difference of Sequential Particle Vector to Scalar', 'operators', named=named)
        self.assertEqual(found, struct.pack('<2f2i2f4B', 7.9, 8.0, 0, 16, 1.0, 0.0, 0, 0, 1, 0))

    def test_model_at_the_control_point(self):
        named = {'sequence 0 model': 'fx\\glow.mdl', 'attach to control point 0': True}
        self.assertEqual(payload('Render models', 'renderers', named=named)[0x324:], bytes((1, 0, 0, 1)))

    def test_ring_scaled_by_control_points(self):
        named = {'Override CP (X/Y/Z *= Radius/Thickness/Speed)': 1, 'Override CP 2 (X/Y/Z *= Pitch/Yaw/Roll)': 2}
        self.assertEqual(payload('Position Along Ring', 'initializers', named=named)[0x2C:0x34], struct.pack('<2i', 1, 2))

    def test_flipped_sprites(self):
        plain = payload('render_animated_sprites', 'renderers')
        for at, axis in ((20, 'u'), (21, 'v')):
            flipped = payload('render_animated_sprites', 'renderers', named={f'flip texture coord {axis}': True})
            self.assertEqual((plain[at], flipped[at]), (0, 1))
            self.assertEqual(plain[:at] + plain[at + 1:], flipped[:at] + flipped[at + 1:])

    def test_graph_of_one_point(self):
        found = payload('Graph Scalar', 'operators', named={'graph': [[0.0, 1.0]], 'output field': 16})
        self.assertEqual(found[:128], struct.pack('<2f', 0.0, 1.0) + bytes(120))
        with self.assertRaises(UnsupportedOperator):
            payload('Graph Scalar', 'operators', graph=[])

    def test_a_file_that_is_not_a_season_pcf_says_what_it_is(self):
        head = b'<!-- dmx encoding %s format %s -->\n\0'
        for data, text in (
            (b'', 'empty'),
            (b'plain text', 'no DMX header'),
            (head % (b'binary 2', b'pcf 1'), 'DMX binary 2, format pcf 1'),
            (head % (b'keyvalues2 1', b'pcf 1'), 'DMX keyvalues2 1, format pcf 1'),
        ):
            with self.assertRaisesRegex(ValueError, text):
                loads(data)

    def test_a_port_of_an_unreadable_file_names_the_report(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder, 'broken.pcf')
            source.write_bytes(b'not a particle file')
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaisesRegex(ValueError, 'source.json says which'):
                pcf_pipeline.main(['port', '--input', str(source), '--out', str(Path(folder, 'out'))])
            self.assertIn('broken.pcf', Path(folder, 'out/source.json').read_text(encoding='utf-8'))

    def test_compare_reads_the_replacement_of_the_source(self):
        profile = load_root_profile()
        fallback = {'fallback replacement definition': {'type': 5, 'value': 'smoke_cheap'}}
        system = {'id': IDENT, 'name': 'smoke', 'attributes': fallback}
        header, maximum, material, _ = compile_header(system, profile)
        native = {'headerHex': header.hex(), 'maximumParticles': maximum, 'material': material}
        for written, scopes in (('smoke_cheap', []), ('', ['fallback'])):
            found = compare_one((system, {}, {**native, 'fallback': written}, profile, []))
            self.assertEqual([d['scope'] for d in found['serializationDifferences']], scopes)


if __name__ == '__main__':
    unittest.main()
