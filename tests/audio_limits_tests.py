"""What a sound project can hold is set by its format, not by RUT. Made up projects; no game files."""
from pathlib import Path
import struct
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReAudition/audio_authoring'), str(ROOT / 'foundation/scripts')]
import miles_v40_pack as pack  # noqa: E402
import reaudition_actions as actions  # noqa: E402
import miles_voice_lines as voices  # noqa: E402
import reaudition_legacy_export as export  # noqa: E402

CLASS = 0x44


def project(classes=1):
    """A project header with this many voice classes and no controllers."""
    data = bytearray(0x200)
    strings = len(data)
    struct.pack_into('<Q', data, 0x18, strings)
    rows = b''
    for i in range(classes):
        row = bytearray(CLASS)
        struct.pack_into('<I', row, 0, len(data) - strings)
        data += f'own{i}\0'.encode()
        row[0x17] = i
        rows += row
    data += bytes(-len(data) % 16)
    struct.pack_into('<Q', data, 0x10, len(data))
    struct.pack_into('<Q', data, 0x80, len(data))
    data += rows
    data[0xF3] = classes
    return data


class Limits(unittest.TestCase):
    def test_more_controllers_than_32(self):
        data = project()
        layout = pack.install_controllers(data, {f'made_up_{i}': {'min': 0, 'max': i + 1, 'default': 0} for i in range(300)})
        self.assertEqual((len(layout), pack.u32(data, 0xE4)), (300, 300))
        again = pack.install_controllers(data, {})
        self.assertEqual(again['made_up_299'], ('made_up_299', 0.0, 300.0))

    def test_voice_classes_up_to_what_the_format_holds(self):
        rows = {f'made_up_{i}': {'physical_limit': 1, 'virtual_limit': 1, 'inherit_index': 0} for i in range(pack.U8_MAX)}
        most = dict(list(rows.items())[:-1])
        data = project()
        ids = pack.install_voice_classes(data, {'classes': most})
        self.assertEqual((len(set(ids.values())), data[0xF3]), (254, 255))
        self.assertRaisesRegex(ValueError, 'up to 255 voice classes: 1 are its own', pack.install_voice_classes, project(), {'classes': rows})

    def test_a_curve_has_as_many_points_as_its_count_can_hold(self):
        points = [[i, -1] for i in range(pack.U8_MAX + 1)]
        data = bytearray(4)
        at = pack.curve(data, points[:-1], (0, 999), (-96, 12), 'Made up')
        self.assertEqual((data[at], len(data) - at), (255, 8 + 24 * 255))
        self.assertRaisesRegex(ValueError, '1 to 255', pack.curve, data, points, (0, 999), (-96, 12), 'Made up')

    def test_an_action_of_actions_runs_at_any_depth_and_never_forever(self):
        registry = actions.Registry(load=False)
        step = leaf = next(a.id for a in registry.actions.values() if not a.custom)
        for i in range(40):
            registry.actions[f'x{i}'] = actions.Action(f'x{i}', 'x', 'Custom', 'global', steps=[step])
            step = f'x{i}'
        self.assertEqual(registry.expand(step), [leaf])
        registry.actions['x0'].steps[:] = [step]
        self.assertEqual(registry.expand(step), [])

    def test_a_damaged_recording_is_named_and_the_others_go_on(self):
        good = b'1FCB\x02' + bytes(40)
        sources = [types.SimpleNamespace(name=n, directory_index=i, language=-1, sample_rate=48000, decoded_frames=48000, descriptor_offset=0)
                   for i, n in enumerate(('first', 'damaged', 'last'))]

        def read(_, source):
            if source.name == 'damaged':
                raise ValueError('its stream is cut off')
            return good, 'a.mstr'

        with tempfile.TemporaryDirectory() as folder:
            bank, out = Path(folder) / 'a.mbnk', Path(folder) / 'out'
            bank.write_bytes(b'x')
            with mock.patch.object(export, 'open_sources', lambda *_: (types.SimpleNamespace(language='english'), types.SimpleNamespace(data=b'x'))), \
                 mock.patch.object(export, '_wanted', lambda *_: [(s.name, s) for s in sources]), \
                 mock.patch.object(export, 'read_source', read), mock.patch.object(export, 'bink_info', lambda *_, **__: None):
                report = export.export_sources(bank, out)
            self.assertEqual([r['name'] for r in report['sources']], ['first', 'last'])
            self.assertEqual(report['failed'], [{'name': 'damaged', 'alias': 'damaged', 'error': 'its stream is cut off'}])
            self.assertEqual(sorted(p.name for p in out.glob('*.bcf')), ['first.bcf', 'last.bcf'])

        with mock.patch.multiple(voices, name_parts=lambda event, _: {'event': event}, event_sources=lambda _, event: ([event], False),
                                 describe_source=lambda _, name: next(s for s in sources if s.name == name), why_not_cast=lambda *_, **__: '',
                                 read_source=read, is_silent=lambda _: False):
            rows = voices.event_rows(None, None, None, ['first', 'damaged', 'last'], {'cast': {}})
        self.assertEqual([rows[n].get('duration') for n in ('first', 'damaged', 'last')], [1.0, None, 1.0])
        self.assertIn('its stream is cut off', rows['damaged']['unreadable'])


if __name__ == '__main__':
    unittest.main()
