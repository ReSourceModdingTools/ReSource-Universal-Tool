"""What a sound project can hold is set by its format, not by RUT. Made up projects; no game files."""
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/ReAudition/audio_authoring'), str(ROOT / 'foundation/scripts')]
import miles_v40_pack as pack  # noqa: E402
import reaudition_actions as actions  # noqa: E402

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

    def test_an_action_of_actions_runs_at_any_depth_and_never_forever(self):
        registry = actions.Registry(load=False)
        step = leaf = next(a.id for a in registry.actions.values() if not a.custom)
        for i in range(40):
            registry.actions[f'x{i}'] = actions.Action(f'x{i}', 'x', 'Custom', 'global', steps=[step])
            step = f'x{i}'
        self.assertEqual(registry.expand(step), [leaf])
        registry.actions['x0'].steps[:] = [step]
        self.assertEqual(registry.expand(step), [])


if __name__ == '__main__':
    unittest.main()
