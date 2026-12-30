"""Script animation windows: QC round trip, engine limits, TF|2 omission, settings catalog. QC tests need remdl.exe."""

import os
import copy
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tests'), str(ROOT / 'formats/scripts')]
import anim_window_settings as windows  # noqa: E402
from studio_break_tests import REMDL, box, only, remdl  # noqa: E402

BEGIN, END = 'AE_CL_SCRIPT_ANIM_WINDOW_BEGIN', 'AE_CL_SCRIPT_ANIM_WINDOW_END'
ASSET = 'settings/scriptAnimWindow/test.rpak'


def animation(frames=11):
    lines = ['version 1', 'nodes', '0 "root" -1', 'end', 'skeleton']
    for frame in range(frames):
        lines += [f'time {frame}', f'0 {frame} 0 0 0 0 0']
    return '\n'.join(lines + ['end', ''])


@unittest.skipUnless(REMDL.is_file(), 'remdl.exe is not built')
class Windows(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)

    def compile(self, events, name='a', target='apex-s3'):
        folder = self.dir / name
        folder.mkdir()
        (folder / 'box.smd').write_text(box())
        (folder / 'move.smd').write_text(animation())
        rows = ''.join(f'{{ event {event} {frame} "{options}" }}\n' for event, frame, options in events)
        qc = folder / 'box.qc'
        qc.write_text(
            '$modelname "test/box.mdl"\n$cdmaterials "test"\n$body "body" "box.smd"\n'
            '$sequence "move" "move.smd" {\nfps 30\n' + rows + '}\n'
        )
        return remdl('compile', '--target', target, '--out', folder / 'out', qc), folder / 'out'

    def accepted(self, *args, **options):
        result, out = self.compile(*args, **options)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result, out

    def test_round_trip(self):
        _, out = self.accepted([(BEGIN, 2, f'fx one {ASSET}'), (END, 8, 'fx')])
        source = self.dir / 'source'
        done = remdl('decompile', '--out', source, only(out, '.rmdl'))
        self.assertEqual(done.returncode, 0, done.stderr)
        text = ''.join(p.read_text(errors='replace') for p in source.rglob('*') if p.suffix in ('.qc', '.qci'))
        for part in (BEGIN, END, f'fx one {ASSET}'):
            self.assertIn(part, text)

    def test_unpaired_events_are_kept(self):
        for name, events, message in (
            ('noend', [(BEGIN, 2, f'fx one {ASSET}')], ''),
            ('nobegin', [(END, 2, 'fx')], 'no matching begin'),
            ('short', [(BEGIN, 2, 'fx')], 'needs a name'),
        ):
            with self.subTest(name):
                result, _ = self.accepted(events, name)
                self.assertIn(message, result.stderr)

    def test_same_name_twice(self):
        result, _ = self.accepted(
            [(BEGIN, 1, f'fx one {ASSET}'), (END, 4, 'fx'), (BEGIN, 4, f'fx two {ASSET}'), (END, 9, 'fx')]
        )
        self.assertNotIn('matching begin', result.stderr)

    def test_option_length(self):
        start = 'fx one '
        self.accepted([(BEGIN, 1, start + 'a' * (255 - len(start)))], 'fits')
        result, _ = self.compile([(BEGIN, 1, start + 'a' * (256 - len(start)))], 'long')
        self.assertNotEqual(result.returncode, 0)

    def test_active_limit(self):
        rows = [row for i in range(9) for row in ((BEGIN, 1, f'w{i} id{i} {ASSET}'), (END, 9, f'w{i}'))]
        self.accepted(rows[:16], 'eight')
        result, _ = self.compile(rows, 'nine')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('9 client animation windows are active', result.stderr)

    def test_tf_omits_and_lists(self):
        result, _ = self.accepted([(BEGIN, 2, f'fx one {ASSET}'), (END, 8, 'fx')], target='tf2')
        self.assertEqual(result.stderr.count('animation window event omitted'), 2)


def stgs(name, kind, **values):
    fields = [{'name': 'type', 'type': 'string', 'value': kind}]
    fields += [{'name': k, 'type': t, 'value': v} for k, (t, v) in values.items()]
    layout = {'name': f'settings_layout/settings_scriptAnimWindowArguments_{kind}.rpak'}
    return {'schema': windows.SCHEMA, 'asset_type': 'stgs', 'name': name, 'data': {'layout': layout, 'fields': fields}}


class Settings(unittest.TestCase):
    def test_types_come_from_layouts(self):
        layout = {
            'schema': windows.SCHEMA,
            'asset_type': 'stlt',
            'guid': '1',
            'name': 'settings_layout/settings_scriptAnimWindowArguments_NewKind.rpak',
            'data': {'name': '', 'fields': [{'name': 'x', 'type': 'int32', 'offset': 0}]},
        }
        other = copy.deepcopy(layout) | {'name': 'settings_layout/settings_player.rpak'}
        self.assertEqual(list(windows.layouts([layout, other])), ['NewKind'])

    def test_catalog_and_edit(self):
        document = stgs(ASSET, 'PlayParticle', scale=('float', 1.0), offset=('float3', [0, 0, 0]))
        with tempfile.TemporaryDirectory() as folder:
            (Path(folder) / 'a.json').write_text(json.dumps(document))
            (Path(folder) / 'b.json').write_text('[]')
            found = windows.catalog(folder)['settings']
        self.assertEqual([(row['name'], row['type']) for row in found], [(ASSET, 'PlayParticle')])
        changed = windows.edited(document, {'scale': 2})
        self.assertEqual(windows.values(changed['data']['fields'])['scale'], 2)
        self.assertEqual(windows.values(document['data']['fields'])['scale'], 1.0)
        for bad in ({'none': 1}, {'scale': 'x'}, {'scale': True}, {'offset': [1, 2]}):
            with self.assertRaises(ValueError):
                windows.edited(document, bad)

    def test_check(self):
        available = windows.settings([stgs(ASSET, 'CreateProp')])
        event = lambda name, options: {'name': name, 'options': options}
        self.assertEqual(windows.check([event(BEGIN, f'w id $"{ASSET}"'), event(END, 'w')], available), [])
        self.assertEqual(len(windows.check([event(BEGIN, 'w id settings/none.rpak')], available)), 1)
        self.assertEqual(len(windows.check([event(BEGIN, 'w id')], available)), 1)
        self.assertEqual(len(windows.check([{'id': 0x8B, 'options': f'w id {ASSET}'}], available)), 1)


class PortPolicy(unittest.TestCase):
    """Porting keeps the windows whose settings exist on the target and lists the others."""

    def test_resolved_windows_stay(self):
        sys.path.insert(0, str(ROOT / 'modules/RePort/porting'))
        from types import SimpleNamespace
        from resource_model.animations import AnimationError, apply_event_policy

        rows = [
            (0.1, BEGIN, f'a id $"{ASSET}"'),
            (0.2, BEGIN, 'b id settings/none.rpak'),
            (0.3, END, 'a'),
            (0.4, END, 'b'),
            (0.5, 'AE_CL_CREATE_PROP', 'x'),
            (0.6, 'AE_OTHER', 'y'),
        ]

        def run(policy):
            events = [
                SimpleNamespace(cycle=c, name=n, options=o.encode() + b'\0', event=0, type=0) for c, n, o in rows
            ]
            sequence, report = SimpleNamespace(name='s', events=events), {}
            apply_event_policy(sequence, event_policy=policy, conversion_report=report)
            return [event.cycle for event in sequence.events], report

        name = 'omit-prop-script-window'
        self.assertEqual(run('preserve')[0], [row[0] for row in rows])
        self.assertEqual(run(name)[0], [0.6])
        kept, report = run(json.loads(json.dumps({'policy': name, 'window_settings': [windows.asset_key(ASSET)]})))
        self.assertEqual(kept, [0.1, 0.3, 0.6])
        self.assertEqual([row['original_event_index'] for row in report['removed_events']], [1, 3, 4])
        self.assertEqual(report['kept_window_events'], 2)
        for bad in ('other', None, {'policy': name}, {'policy': 'preserve', 'window_settings': []}):
            with self.assertRaises(AnimationError):
                run(bad)


if __name__ == '__main__':
    unittest.main()
