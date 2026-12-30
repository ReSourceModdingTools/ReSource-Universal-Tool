"""An event that a new bank borrows from another bank becomes an event of its own. Small fixtures, no game needed."""

import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ReAudition/audio_authoring'))
import miles_v40_copy  # noqa: E402
from miles_records import u32  # noqa: E402

TEXTS = b'\0step\0/owner/gear\0gear\0speed\0'


def record(kind, body, count=0):
    return struct.pack('<BBH', kind, count, 1 + len(body) // 4) + body


def bank(folder, events):
    """A bank file with the parts that a copy reads: the directory, the records and the texts."""
    head, rows, blobs = bytearray(0xC0), b'', b''
    for name, records in events.items():
        rows += struct.pack('<2I', TEXTS.index(b'\0' + name.encode() + b'\0') + 1, len(blobs))
        blobs += struct.pack('<HH', len(records), len(records)) + records
    struct.pack_into('<I', head, 0x68, 0xC0)
    struct.pack_into('<I', head, 0x70, 0xC0 + len(rows))
    struct.pack_into('<I', head, 0x80, 0xC0 + len(rows) + len(blobs))
    struct.pack_into('<I', head, 0xB0, len(events))
    path = Path(folder) / 'owner.mbnk'
    path.write_bytes(head + rows + blobs + TEXTS)
    return path


class Copies(unittest.TestCase):
    def copies(self, folder, events):
        self.texts = []

        def intern(text):
            if text not in self.texts:
                self.texts.append(text)
            return self.texts.index(text)

        made = miles_v40_copy.EventCopies(bank(folder, events), intern, {}, {}, None)
        self.addCleanup(made.data.close)
        return made

    def test_a_started_event_is_started_as_a_copy_too(self):
        start = record(8, struct.pack('<4I', 1, 0, TEXTS.index(b'/owner/gear'), 0))
        asked = []
        with tempfile.TemporaryDirectory() as folder:
            made = self.copies(folder, {'step': start, 'gear': record(13, bytes(8))})
            records, started, state = made.copy('STEP', lambda name: asked.append(name) or 77, 5)
            made.data.close()
        self.assertEqual((asked, started, state), (['gear'], ['gear'], 5))
        self.assertEqual(u32(records[0], 12), 77)

    def test_the_inputs_of_a_copy_have_the_texts_of_the_new_bank(self):
        with tempfile.TemporaryDirectory() as folder:
            made = self.copies(folder, {'step': record(11, struct.pack('<I', TEXTS.index(b'speed')), 1)})
            records, _, _ = made.copy('step', None, 0)
            made.data.close()
        self.assertEqual(self.texts[u32(records[0], 4)], 'speed')

    def test_a_recording_is_named_with_the_bank_that_has_it(self):
        with tempfile.TemporaryDirectory() as folder:
            made = self.copies(folder, {})
            leaf = bytearray(struct.pack('<2I', 0, TEXTS.index(b'gear\0speed')))
            made._sources(leaf, 0, 0, set(), 0)
            made.data.close()
        self.assertEqual(self.texts[u32(leaf, 4)], '/owner/gear')

    def test_what_is_not_understood_is_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            made = self.copies(folder, {'step': record(3, bytes(8))})
            with self.assertRaisesRegex(ValueError, 'step cannot be copied'):
                made.copy('step', None, 0)
            made.data.close()
        with self.assertRaisesRegex(ValueError, 'unknown setting 0x800'):
            miles_v40_copy._known(0x801, miles_v40_copy.PLAY_CURVES, 'a sound')


if __name__ == '__main__':
    unittest.main()
