"""The shared sound bank of ReDeploy, with small banks made here."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
for folder in ('modules/ReDeploy/scripts', 'modules/RePort/porting', 'modules/ReAudition/audio_authoring', 'foundation/scripts'):
    sys.path.insert(0, str(ROOT / folder))
import universal_redeploy as redeploy  # noqa: E402
import universal_replug as replug  # noqa: E402
import mod_banks  # noqa: E402
import shared_bank  # noqa: E402
from miles_records import u32  # noqa: E402
from miles_v40_pack import bank_file, bank_tables, stream_header  # noqa: E402
from reaudition_stock_catalog import read_project  # noqa: E402

TAG, NONE = 7, 0xFFFFFFFF


def project():
    data = bytearray(0x110)
    data[:8] = struct.pack('<4sI', b'JRPC', 40)
    strings = b'english\0general\0'
    struct.pack_into('<Q', data, 0x18, len(data))
    struct.pack_into('<Q', data, 0x98, 0x100)
    struct.pack_into('<Q', data, 0x68, 0x108)
    struct.pack_into('<II', data, 0x100, 0, 0)
    struct.pack_into('<II', data, 0x108, 8, 5)
    struct.pack_into('<I', data, 0xD8, 1)
    struct.pack_into('<I', data, 0xFC, TAG)
    data[0xF2] = 1
    data += strings
    struct.pack_into('<I', data, 8, len(data))
    return bytes(data) + b'after the body'


def write_bank(ship, name, slot, bank_hash, sounds, events):
    """sounds: {source: bytes}. events: {event: [('play', source) | ('call', event) | ('stop', event)]}."""
    strings, refs = bytearray(), {}

    def intern(text):
        if text not in refs:
            refs[text] = len(strings)
            strings.extend(text.encode() + b'\0')
        return refs[text]

    def action(kind, name_):
        if kind == 'stop':
            return struct.pack('<BBHIII', 2, 0, 4, intern(name_), 0x40, 0)
        if kind == 'call':
            return struct.pack('<BBHBBHII', 8, 0, 4, 1, 0, 0, 0, intern(name_))
        play = bytearray(0x80)
        for at in (0x1C, 0x24, 0x28, 0x30, 0x54):
            struct.pack_into('<I', play, at, NONE)
        play[0x61] = 1
        struct.pack_into('<I', play, 0x64, 0)
        route = bytes(16)
        group = bytearray(0x60)
        group[4] = 1
        layer = struct.pack('<IHH', 0, 0, 0) + bytes(0x18)
        selector = struct.pack('<BBHII', 1, 0, 1, 0, 2) + struct.pack('<HH', 4, 0) + struct.pack('<BBHI', 0, 0, 0, intern(name_))
        table = bytes(4)
        starts, body = [], play
        for part in (route, group, layer, selector, table):
            starts.append(len(body) // 4)
            body = body + part
        for at, start in zip((0x6E, 0x72, 0x74, 0x76, 0x7A), starts):
            struct.pack_into('<H', body, at, start)
        struct.pack_into('<H', body, 2, len(body) // 4)
        return bytes(body)

    intern(name)
    head, tail, rows, listing = bytearray(0x20), bytearray(), bytearray(), bytearray()
    for index, (label, raw) in enumerate(sorted(sounds.items())):
        head += bytes(-len(head) % 16)
        tail += bytes(-len(tail) % 16)
        row = bytearray(0x48)
        struct.pack_into('<III', row, 0, intern(label), 0, len(raw))
        row[0x13] = slot
        struct.pack_into('<IIQQ', row, 0x20, 4, 0, len(head), len(tail))
        struct.pack_into('<I', row, 0x3C, NONE)
        head += raw[:4]
        tail += raw[4:]
        rows += row
        listing += struct.pack('<II', intern(label), index)
    directory, data = bytearray(), bytearray()
    for label, actions in sorted(events.items()):
        raw = b''.join(action(*row) for row in actions)
        directory += struct.pack('<II', intern(label), len(data))
        data += struct.pack('<HH', len(raw), len(raw)) + raw
    head += bytes(-len(head) % 16)
    head[:0x20] = stream_header(-1, len(head), TAG)
    expression = struct.pack('<4BIff', 0, 0, 0, 0, NONE, 1.0, 1.0)
    tables = bank_tables(listing, rows, directory, data, strings, expression, b'', len(head), 1)
    (ship / f'{name}.mbnk').write_bytes(bank_file(name, slot, bank_hash, TAG, tables, len(sounds), len(events), 16))
    (ship / f'{name}_stream.mstr').write_bytes(bytes(head) + tail)
    (ship / f'{name}_english.mstr').write_bytes(stream_header(0, 0x20, TAG))


def played(bank, event):
    """What an event does, with the sound data in place of the names of the sources."""
    out = []
    for at, kind in shared_bank.references(bank.events[bank.by_name[event]]):
        ref = u32(bank.events[bank.by_name[event]], at)
        if kind == 'source':
            row = bank.sources[bank.text(ref)]
            size, (prefix, _, first, rest) = u32(row, 8), struct.unpack_from('<IIQQ', row, 0x20)
            data = bank.stream.read_bytes()
            out.append(data[first : first + prefix] + data[bank.resident + rest :][: size - prefix])
        elif kind in ('event', 'target'):
            out.append(bank.text(ref))
        elif kind == 'state':
            out.append(ref)
    return out


class SharedAudio(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.game = Path(folder.name).resolve() / 'game'
        self.ship = self.game / mod_banks.SHIP
        self.ship.mkdir(parents=True)
        (self.game / 'mods').mkdir()
        (self.game / 'mods/mods.vdf').write_text('"ModList"\n{\n\t"Test.One"\t\t"1"\n\t"Test.Two"\t\t"1"\n\t"Test.Own"\t\t"1"\n}\n')
        (self.game / mod_banks.PROJECT).write_bytes(project())
        self.voices = mock.Mock(return_value={'voices': []})
        listing = {'bundled': [{'files': ['voices.dll'], 'voices': {'installed': True}}, {'files': ['mute.dll'], 'voices': None}]}
        for tool, target, value in ((redeploy, '_home', Path), (redeploy, '_game_closed', lambda game: None),
                                    (replug, 'listing', lambda game: listing), (replug, 'voices', self.voices)):
            patch = mock.patch.object(tool, target, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.mod('One', {'tone': b'one tone', 'same': b'the same'}, {
            'shot': [('play', 'tone')], 'only_one': [('play', 'same'), ('call', 'one_bank/shot')], 'quiet': [('stop', '/one_bank/shot')]})
        self.mod('Two', {'tone': b'two tones', 'same': b'the same'}, {'Shot': [('play', 'tone'), ('play', 'same')]})
        self.mod('Own', {'tone': b'own'}, {'own': [('play', 'tone')]}, shared=False)

    def mod(self, name, sounds, events, shared=True):
        path, bank = self.game / mod_banks.PROJECT, name.lower() + '_bank'
        data, slot, bank_hash = shared_bank.with_row(path, bank)
        path.write_bytes(data)
        write_bank(self.ship, bank, slot, bank_hash, sounds, events)
        folder = self.game / 'mods' / name
        folder.mkdir()
        (folder / 'mod.vdf').write_text(f'"Mod"\n{{\n"id" "Test.{name}"\n"name" "{name}"\n"author" "t"\n"version" "1"\n"description" "t"\n}}\n')
        mod_banks.write_lists(folder, bank, (mod_banks.LIST, mod_banks.SHARED_LIST)[: 2 if shared else 1])

    def state(self):
        return {p.relative_to(self.game).as_posix(): p.read_bytes() for p in self.game.rglob('*')
                if p.is_file() and 'RUT-backups' not in p.parts}

    def lists(self):
        return {p.parents[2].name for p in self.game.glob('mods/*/' + mod_banks.LIST)}

    def test_row_is_added_once_and_the_project_only_grows(self):
        path = self.game / mod_banks.PROJECT
        grown = self.game / 'grown'
        data, slot, bank_hash = shared_bank.with_row(path, 'new_bank')
        grown.write_bytes(data)
        self.assertTrue(mod_banks.grows(path, grown))
        self.assertTrue(data.endswith(b'after the body'))
        self.assertEqual((slot, read_project(grown)[2][-1]), (4, ('new_bank', bank_hash)))
        self.assertEqual(shared_bank.with_row(grown, 'New_Bank'), (data, slot, bank_hash))

    def test_round_trip(self):
        before = self.state()
        self.assertEqual(redeploy.merge(self.game, dry_run=True)['shared_audio'], ['one_bank', 'two_bank'])
        self.assertEqual(self.state(), before)
        value = redeploy.merge(self.game)
        self.assertEqual(self.lists(), {'Own', 'ReSourceSharedAudio'})
        self.voices.assert_called_once()  # the voice bank holds a copy of the project, which has a new row
        self.assertFalse(redeploy.merge(self.game)['changed'])
        self.voices.assert_called_once()
        bank = shared_bank.Bank(self.ship / 'resource_shared_audio.mbnk')
        self.assertEqual(set(bank.events), {'Shot', 'only_one', 'quiet', 'shot_one_bank'})
        self.assertEqual(played(bank, 'shot'), [4, 6, b'two tones', 4, 6, b'the same'])  # the bank loaded last
        self.assertEqual(played(bank, 'shot_one_bank'), [0, 2, b'one tone'])  # what the call of the other bank plays
        self.assertEqual(played(bank, 'only_one'), [0, 2, b'the same', 'resource_shared_audio/shot_one_bank'])
        self.assertEqual(played(bank, 'quiet'), ['/resource_shared_audio/Shot'])
        self.assertEqual(len(bank.sources), 3)

        redeploy.set_enabled(self.game, 'Test.Two', False)  # 1 bank is left, so it needs no shared one
        self.assertEqual(self.lists(), {'One', 'Two', 'Own'})
        self.assertFalse((self.ship / 'resource_shared_audio.mbnk').exists())
        redeploy.set_enabled(self.game, 'Test.Two', True)
        self.assertEqual(self.lists(), {'Own', 'ReSourceSharedAudio'})
        self.assertEqual(redeploy.rollback(self.game, redeploy.history(self.game)['transactions'][0]['id'])['ok'], True)
        self.assertEqual(self.lists(), {'One', 'Two', 'Own'})
        self.assertTrue(value['ok'])

    def test_a_changed_member_is_merged_again(self):
        redeploy.merge(self.game)
        write_bank(self.ship, 'two_bank', 2, 1, {'tone': b'new tones'}, {'shot': [('play', 'tone')]})
        self.assertTrue(redeploy.merge(self.game)['changed'])
        self.assertIn(b'new tones', played(shared_bank.Bank(self.ship / 'resource_shared_audio.mbnk'), 'shot'))


if __name__ == '__main__':
    unittest.main()
