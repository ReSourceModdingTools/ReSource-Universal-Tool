"""The shared sound bank of ReDeploy, with small banks made here."""
import os
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
for folder in ('modules/ReDeploy/scripts', 'modules/RePort/porting', 'modules/ReAudition/audio_authoring', 'foundation/scripts'):
    sys.path.insert(0, str(ROOT / folder))
import universal_redeploy as redeploy  # noqa: E402
import universal_replug as replug  # noqa: E402
import universal_shared_audio as shared_audio  # noqa: E402
import bank_states  # noqa: E402
import mod_banks  # noqa: E402
from universal_transactions import keeping  # noqa: E402
import port_sounds  # noqa: E402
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


def write_bank(ship, name, slot, bank_hash, sounds, events, start=0):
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
        for at in (0x1C, 0x24, 0x28, 0x30, 0x54, 0x68):
            struct.pack_into('<I', play, at, NONE)
        play[0x61] = 1
        struct.pack_into('<I', play, 0x64, 0)
        route = bytes(16)
        group = bytearray(0x58 + 0x24)  # a head as RUT walks it (bank_states.GROUP) and 1 region
        group[4], group[8] = 1, 1
        for at in (0x2C, 0x58, 0x5C, 0x60, 0x64, 0x68):
            struct.pack_into('<I', group, at, NONE)
        layer = struct.pack('<IHH', 0, 0, 0) + bytes(0x10) + struct.pack('<I', NONE) + bytes(4)
        selector = struct.pack('<BBHII', 1, 0, 1, 0, 2) + struct.pack('<HH', 4, 0) + struct.pack('<BBHI', 0, 0, 0, intern(name_))
        table = bytes(4)
        starts, body = [], play
        for part in (route, group, table, layer, selector):  # the table of groups follows the groups
            starts.append(len(body) // 4)
            body = body + part
        for at, start in zip((0x6E, 0x72, 0x7A, 0x74, 0x76), starts):
            struct.pack_into('<H', body, at, start)
        for at in (2, 0x62):  # its length, and a switch table without rows
            struct.pack_into('<H', body, at, len(body) // 4)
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
    data = bank_states.moved(directory, data, start)
    head += bytes(-len(head) % 16)
    head[:0x20] = stream_header(-1, len(head), TAG)
    expression = struct.pack('<4BIff', 0, 0, 0, 0, NONE, 1.0, 1.0)
    tables = bank_tables(listing, rows, directory, data, strings, expression, b'', len(head), 1)
    (ship / f'{name}.mbnk').write_bytes(bank_file(name, slot, bank_hash, TAG, tables, len(sounds), len(events), 16 + 4 * start))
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
        workspace = self.game.parent / 'workspace'
        workspace.mkdir()
        self.voices = mock.Mock(return_value=[])
        for tool, target, value in ((redeploy, '_home', Path), (redeploy, '_game_closed', lambda game: None),
                                    (replug, 'refresh_voices', self.voices),
                                    (shared_audio.rut_paths, 'WORKSPACE', workspace)):
            patch = mock.patch.object(tool, target, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.mod('One', {'tone': b'one tone', 'same': b'the same'}, {
            'shot': [('play', 'tone')], 'only_one': [('play', 'same'), ('call', 'one_bank/shot')], 'quiet': [('stop', '/one_bank/shot')]}, start=8)
        self.mod('Two', {'tone': b'two tones', 'same': b'the same'}, {'Shot': [('play', 'tone'), ('play', 'same')]})
        self.mod('Own', {'tone': b'own'}, {'own': [('play', 'tone')]}, shared=False)

    def mod(self, name, sounds, events, shared=True, start=0):
        path, bank = self.game / mod_banks.PROJECT, name.lower() + '_bank'
        data, slot, bank_hash = shared_bank.with_row(path, bank)
        path.write_bytes(data)
        write_bank(self.ship, bank, slot, bank_hash, sounds, events, start)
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

    @keeping(True)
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
        self.assertEqual(played(bank, 'shot'), [16, 18, b'two tones', 16, 18, b'the same'])  # the bank loaded last
        self.assertEqual(played(bank, 'shot_one_bank'), [12, 14, b'one tone'])  # what the call of the other bank plays
        self.assertEqual(played(bank, 'only_one'), [12, 14, b'the same', 'resource_shared_audio/shot_one_bank'])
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

    @keeping(True)
    def test_the_old_shared_bank_is_not_kept_and_an_undo_makes_it_again(self):
        kept = lambda: [p.name for p in self.game.rglob('RUT-backups/**/resource_shared_audio*')]  # noqa: E731
        undo = lambda: redeploy.rollback(self.game, redeploy.history(self.game)['transactions'][0]['id'])  # noqa: E731
        redeploy.merge(self.game)
        write_bank(self.ship, 'two_bank', 2, 1, {'tone': b'new tones'}, {'shot': [('play', 'tone')]})
        redeploy.merge(self.game)
        changed = self.state()
        redeploy.set_enabled(self.game, 'Test.Two', False)  # takes the shared bank away
        self.assertEqual(kept(), [])
        undo()
        self.assertEqual(self.state(), changed)
        self.assertEqual(kept(), [])

    def test_a_bank_that_is_asked_for_comes_along_when_its_mod_is_off(self):
        script = self.game / 'mods/Own/scripts/vscripts/own.gnut'
        script.parent.mkdir(parents=True)
        script.write_text('EmitSoundOnEntity( player, "Only.One" ) // "shot"\n')
        value = redeploy.set_enabled(self.game, 'Test.One', False)
        self.assertEqual(self.lists(), {'Own', 'ReSourceSharedAudio'})
        self.assertIn('mods/Own asks for 1 of its events, such as only_one', value['warnings'][0])
        self.assertFalse(redeploy.merge(self.game)['changed'])
        redeploy.set_enabled(self.game, 'Test.Two', False)  # 1 bank whose own mod is off still needs the shared one
        self.assertEqual(set(shared_bank.Bank(self.ship / 'resource_shared_audio.mbnk').events), {'shot', 'only_one', 'quiet'})
        script.write_text('EmitSoundOnEntity( player, "own" )\n')
        redeploy.merge(self.game)
        self.assertFalse((self.ship / 'resource_shared_audio.mbnk').exists())

    def test_what_a_mod_asks_for_is_read_once_until_it_changes(self):
        script = self.game / 'mods/Own/scripts/vscripts/own.gnut'
        script.parent.mkdir(parents=True)
        script.write_text('EmitSoundOnEntity( player, "Only.One" )\n')
        ask = lambda: shared_audio.asked(self.game, ['mods/Own'], {self.ship / 'one_bank.mbnk'}, set())  # noqa: E731
        with mock.patch.object(port_sounds, 'names_said', wraps=port_sounds.names_said) as reader:
            self.assertEqual(ask(), {'one_bank': {'mods/Own': ['only_one']}})
            self.assertEqual(ask(), {'one_bank': {'mods/Own': ['only_one']}})
            self.assertEqual(reader.call_count, 1)
            script.write_text('EmitSoundOnEntity( player, "quiet" ) \n\n')
            self.assertEqual(ask(), {'one_bank': {'mods/Own': ['quiet']}})

    def test_a_changed_member_is_merged_again(self):
        redeploy.merge(self.game)
        write_bank(self.ship, 'two_bank', 2, 1, {'tone': b'new tones'}, {'shot': [('play', 'tone')]})
        self.assertTrue(redeploy.merge(self.game)['changed'])
        self.assertIn(b'new tones', played(shared_bank.Bank(self.ship / 'resource_shared_audio.mbnk'), 'shot'))

    def test_no_loaded_banks_have_a_state_number_in_common(self):
        self.assertIn(('own_bank', 'two_bank'), bank_states.shared(bank_states.ranges(self.ship)))
        redeploy.merge(self.game)
        loaded = {name: row for name, row in bank_states.ranges(self.ship).items() if name in ('own_bank', 'resource_shared_audio')}
        self.assertEqual((len(loaded), bank_states.shared(loaded)), (2, []))
        # A bank that comes in later with the same numbers: the shared one gives way.
        write_bank(self.ship, 'own_bank', 3, 1, {'tone': b'own'}, {'own': [('play', 'tone')]}, start=loaded['resource_shared_audio'][0])
        self.assertTrue(redeploy.merge(self.game)['changed'])
        found = bank_states.ranges(self.ship)
        self.assertEqual(bank_states.shared({name: found[name] for name in loaded}), [])

    def test_one_bank_whose_numbers_are_taken_gets_new_ones(self):
        write_bank(self.ship, 'one_bank', 1, 1, {'tone': b'one tone'}, {'shot': [('play', 'tone')]})
        redeploy.set_enabled(self.game, 'Test.Two', False)
        self.assertEqual(self.lists(), {'Two', 'Own', 'ReSourceSharedAudio'})  # Two is off, so its list stays


class SoundsComeAlong(SharedAudio):
    """A package came into the game without its sound bank, and nobody noticed the 5 sounds that were lost."""

    def made(self, name, sounds, events):
        """A made mod: an output folder with the mod, its bank and the project it was made for."""
        top = self.game.parent / 'output'
        ship, bank = top / mod_banks.SHIP, name.lower() + '_bank'
        ship.mkdir(parents=True)
        data, slot, bank_hash = shared_bank.with_row(self.game / mod_banks.PROJECT, bank)
        (top / mod_banks.PROJECT).write_bytes(data)
        write_bank(ship, bank, slot, bank_hash, sounds, events, 0)
        folder = top / 'mods' / name
        folder.mkdir(parents=True)
        (folder / 'mod.vdf').write_text(f'"Mod"\n{{\n"id" "Test.{name}"\n"name" "{name}"\n"author" "t"\n"version" "1"\n"description" "t"\n}}\n')
        mod_banks.write_lists(folder, bank)
        return folder

    def names(self, bank):
        return shared_audio.events(self.ship / f'{bank}.mbnk')

    def test_a_mod_folder_brings_the_bank_that_lies_beside_it(self):
        folder = self.made('Three', {'tone': b'three'}, {'new_one': [('play', 'tone')]})
        value = redeploy.install(self.game, folder)
        self.assertTrue(value['ok'], value)
        self.assertEqual(value['sound_banks'], ['three_bank'])
        self.assertEqual(self.names('three_bank'), {'new_one'})
        self.assertIn('new_one', self.names('resource_shared_audio'))

    def test_a_bank_that_comes_again_keeps_the_sounds_of_the_one_in_the_game(self):
        folder = self.made('Own', {'tone': b'own'}, {'other': [('play', 'tone')]})
        value = redeploy.install(self.game, folder.parent.parent, replace=True)
        self.assertEqual(self.names('own_bank'), {'own', 'other'})
        self.assertFalse([line for line in value['warnings'] if 'loses' in line])

    def test_a_bank_that_is_not_there_is_named(self):
        folder = self.made('Three', {'tone': b'three'}, {'new_one': [('play', 'tone')]})
        shutil.rmtree(folder.parent.parent / 'audio')
        value = redeploy.install(self.game, folder)
        self.assertTrue([line for line in value['warnings'] if 'three_bank' in line and 'does not have' in line], value['warnings'])

    def test_every_lost_sound_is_named_before_the_bank_is_replaced(self):
        bank, seen = self.ship / 'one_bank.mbnk', []
        old = bank.read_bytes()
        write_bank(self.game.parent, 'one_bank', 1, 1, {'tone': b'x'}, {'shot': [('play', 'tone')]}, 0)
        with mock.patch.object(shared_audio.rut_job_log, 'warn', side_effect=lambda line: seen.append((line, bank.read_bytes() == old))):
            with redeploy._begin(self.game, 'test', 'x') as txn:
                txn.change(f'{mod_banks.SHIP}/one_bank.mbnk', source=self.game.parent / 'one_bank.mbnk')
        self.assertEqual(seen, [('The sound bank one_bank loses 2 sounds that the game has now: only_one, quiet', True)])
        self.assertEqual(txn.said, [seen[0][0]])

    def test_the_events_of_a_bank_are_read_once_until_it_changes(self):
        import bank_states
        bank = self.ship / 'one_bank.mbnk'
        with mock.patch.object(bank_states, 'event_names', wraps=bank_states.event_names) as read:
            for _ in range(3):
                shared_audio.events(bank)
            self.assertEqual(read.call_count, 1)
            os.utime(bank, ns=(1, 1))
            shared_audio.events(bank)
            self.assertEqual(read.call_count, 2)


for _name in [n for n in dir(SharedAudio) if n.startswith('test_')]:
    setattr(SoundsComeAlong, _name, None)  # only its own


class MadeEarlier(unittest.TestCase):
    """A finished bank is installed after another bank took the row and the state numbers it was made for."""

    def test_it_gets_a_free_place_and_plays_the_same(self):
        with tempfile.TemporaryDirectory() as folder:
            game, *made = (Path(folder, n) for n in ('game', 'first', 'second'))
            (game / mod_banks.SHIP).mkdir(parents=True)
            path = game / mod_banks.PROJECT
            path.write_bytes(project())
            before = path.read_bytes()
            for output in made:
                (output / mod_banks.SHIP).mkdir(parents=True)
                data, slot, bank_hash = shared_bank.with_row(path, output.name)
                (output / mod_banks.PROJECT).write_bytes(data)
                write_bank(output / mod_banks.SHIP, output.name, slot, bank_hash, {'tone': output.name.encode()}, {'shot': [('play', 'tone')]})
            sound = [x for x in played(shared_bank.Bank(made[1] / mod_banks.SHIP / 'second.mbnk'), 'shot') if isinstance(x, bytes)]
            stream = made[1] / mod_banks.SHIP / 'second_stream.mstr'
            source = Path(folder, 'made mod.mstr')
            os.link(stream, source)  # as ReDeploy puts a made mod into the folder that it installs
            content, stamp = source.read_bytes(), source.stat().st_mtime_ns
            moved = []
            for output in made:
                moved += mod_banks.fit(game, output, Path(folder, 'work'))
                self.assertTrue(mod_banks.grows(path, output / mod_banks.PROJECT))
                shutil.copytree(output, game, dirs_exist_ok=True)
            self.assertEqual(moved, ['second'])
            self.assertEqual((source.read_bytes(), source.stat().st_mtime_ns), (content, stamp))  # the mod itself stays as it was made
            self.assertTrue(source.samefile(stream))  # only the numbers changed, so no sound was written again
            self.assertEqual([name for name, _ in read_project(path)[2]], ['general', 'first', 'second'])
            self.assertEqual([(game / mod_banks.SHIP / f'{o.name}.mbnk').read_bytes()[0xA0] for o in made], [1, 2])
            self.assertEqual(bank_states.shared(bank_states.ranges(game / mod_banks.SHIP)), [])
            self.assertEqual([x for x in played(shared_bank.Bank(game / mod_banks.SHIP / 'second.mbnk'), 'shot') if isinstance(x, bytes)], sound)
            self.assertEqual(mod_banks.fit(game, made[1], Path(folder, 'work')), [])
            self.assertFalse((made[1] / mod_banks.PROJECT).exists())  # the game has its row already
            path.write_bytes(before)  # a game without the rows
            self.assertEqual(mod_banks.fit(game, made[1], Path(folder, 'work')), ['second'])

    def test_mods_that_share_a_bank_and_were_made_apart_keep_the_sounds_of_each_other(self):
        for order in (0, 1), (1, 0):
            with self.subTest(order=order), tempfile.TemporaryDirectory() as folder:
                game, *made = (Path(folder, n) for n in ('game', 'first', 'second'))
                (game / mod_banks.SHIP).mkdir(parents=True)
                path = game / mod_banks.PROJECT
                path.write_bytes(project())
                for output in made:
                    (output / mod_banks.SHIP).mkdir(parents=True)
                    data, slot, bank_hash = shared_bank.with_row(path, 'both')
                    (output / mod_banks.PROJECT).write_bytes(data)
                    write_bank(output / mod_banks.SHIP, 'both', slot, bank_hash, {'tone': output.name.encode()},
                               {output.name: [('play', 'tone')], 'shot': [('play', 'tone')]})
                for at in order:
                    mod_banks.fit(game, made[at], Path(folder, f'work{at}'))
                    shutil.copytree(made[at], game, dirs_exist_ok=True)
                bank = shared_bank.Bank(game / mod_banks.SHIP / 'both.mbnk')
                self.assertEqual(set(bank.events), {'first', 'second', 'shot'})
                for name in ('first', 'second'):
                    self.assertIn(name.encode(), played(bank, name))
                self.assertIn(made[order[1]].name.encode(), played(bank, 'shot'))  # the one installed last
                self.assertEqual([name for name, _ in read_project(path)[2]], ['general', 'both'])
                size = bank.data[0xC4:0xC8], bank.stream.stat().st_size
                mod_banks.fit(game, made[order[0]], Path(folder, 'again'))  # the sounds of the other stay when 1 comes again
                self.assertEqual(set(shared_bank.Bank(made[order[0]] / mod_banks.SHIP / 'both.mbnk').events), {'first', 'second', 'shot'})
                again = shared_bank.Bank(made[order[0]] / mod_banks.SHIP / 'both.mbnk')
                self.assertEqual((again.data[0xC4:0xC8], again.stream.stat().st_size), size)  # and the bank does not grow by it


class JoinedAtOnce(unittest.TestCase):
    def test_the_banks_of_several_mods_are_joined_in_1_go(self):
        with tempfile.TemporaryDirectory() as folder:
            top = Path(folder)
            results = {}
            for way in ('each', 'once'):
                game, *made = (top / way / n for n in ('game', 'first', 'second', 'third'))
                (game / mod_banks.SHIP).mkdir(parents=True)
                path = game / mod_banks.PROJECT
                path.write_bytes(project())
                for output in made:
                    (output / mod_banks.SHIP).mkdir(parents=True)
                    data, slot, bank_hash = shared_bank.with_row(path, 'both')
                    (output / mod_banks.PROJECT).write_bytes(data)
                    write_bank(output / mod_banks.SHIP, 'both', slot, bank_hash, {'tone': output.name.encode() * 50, 'own': b'same' * 50},
                               {output.name: [('play', 'tone')], 'shot': [('play', 'own')]})
                with mock.patch.object(shared_bank, 'merge', wraps=shared_bank.merge) as merge:
                    if way == 'each':
                        for at, output in enumerate(made):
                            mod_banks.fit(game, output, top / f'work{at}')
                            shutil.copytree(output, game, dirs_exist_ok=True)
                    else:
                        mod_banks.fit(game, made[0], top / 'work', {'both': [output / mod_banks.SHIP / 'both.mbnk' for output in made[1:]]})
                        shutil.copytree(made[0], game, dirs_exist_ok=True)
                        self.assertEqual(merge.call_count, 1)
                bank = shared_bank.Bank(game / mod_banks.SHIP / 'both.mbnk')
                self.assertEqual(set(bank.events), {'first', 'second', 'third', 'shot'})
                results[way] = {name: [sound for sound in played(bank, name) if isinstance(sound, bytes)] for name in bank.events}, bank.stream.stat().st_size
            self.assertEqual(results['each'], results['once'])

    def test_only_sounds_that_can_be_the_same_are_read(self):
        with tempfile.TemporaryDirectory() as folder:
            top, banks = Path(folder), []
            for name, sounds in (('one', {'a': b'1' * 64, 'b': b'2' * 80}), ('two', {'a': b'1' * 64, 'b': b'3' * 96})):
                (top / name).mkdir()
                write_bank(top / name, 'both', 1, 5, sounds, {name: [('play', next(iter(sounds)))]})
                banks.append(shared_bank.Bank(top / name / 'both.mbnk'))
                banks[-1].key = name  # as merge() gives each its own
            found = shared_bank._digests(banks)
            self.assertEqual(sorted(label for _, label in found), ['a', 'a'])  # the 2 of the name b have other lengths
            self.assertEqual(len(set(found.values())), 1)


class EndedTexts(unittest.TestCase):
    def test_only_texts_with_an_end_count(self):
        self.assertEqual(port_sounds.ended_texts(b'\1name_a\0abc\0no end\1x\0 name.b\0last', 4), {'name_a', ' name.b'})

    def test_a_long_run_without_an_end_is_read_once(self):
        started = time.monotonic()
        self.assertEqual(port_sounds.ended_texts(b'w' * 4_000_000 + b'\1name\0', 4), {'name'})
        self.assertLess(time.monotonic() - started, 5)


class StateNumbers(unittest.TestCase):
    def test_the_first_gap_that_is_wide_enough_is_taken(self):
        found = {'general': (0, 100), 'near': (110, 120), 'mine': (120, 500), 'far': (200, 300)}
        with mock.patch.object(bank_states, 'ranges', lambda ship: found):
            self.assertEqual([bank_states.free_start('', 'Mine', count) for count in (10, 11, 81)], [100, 120, 300])

    def test_a_join_gives_each_state_its_words_even_when_a_member_was_joined_too_tight(self):
        with tempfile.TemporaryDirectory() as folder:
            game, output = Path(folder, 'game'), Path(folder, 'made')
            for path in (game, output):
                (path / mod_banks.SHIP).mkdir(parents=True)
                (path / mod_banks.PROJECT).write_bytes(project())
            data, slot, bank_hash = shared_bank.with_row(game / mod_banks.PROJECT, 'tight')
            (game / mod_banks.PROJECT).write_bytes(data)
            (output / mod_banks.PROJECT).write_bytes(data)
            path = output / mod_banks.SHIP / 'tight.mbnk'
            write_bank(path.parent, 'tight', slot, bank_hash, {'tone': b'tone', 'hum': b'hums'}, {'shot': [('play', 'tone')], 'hum': [('play', 'hum')]})
            self.assertFalse(bank_states.crowded(path.read_bytes()))
            data, number = bytearray(path.read_bytes()), 0
            for i in range(u32(data, 0xB0)):  # every state right behind the one before it, as an earlier build wrote them
                at = u32(data, 0x70) + u32(data, u32(data, 0x68) + 8 * i + 4)
                for place, _, _ in list(bank_states.states(bytes(data[at + 4 : at + 4 + struct.unpack_from('<H', data, at)[0]]))):
                    struct.pack_into('<I', data, at + 4 + place, number)
                    number += 1
            struct.pack_into('<I', data, 0xC4, 4 * number)
            path.write_bytes(data)
            self.assertTrue(bank_states.crowded(data))
            self.assertEqual(mod_banks.fit(game, output, Path(folder, 'work')), ['tight'])
            data = path.read_bytes()
            self.assertFalse(bank_states.crowded(data))
            self.assertEqual((number, u32(data, 0xC4) // 4), (4, 4 * bank_states.state_size()))  # 2 plays and 2 selectors

    @unittest.skipUnless(os.environ.get('RUT_TEST_GAME'), 'needs the game')
    def test_the_sizes_are_those_of_the_bank_of_the_game(self):
        data = Path(os.environ['RUT_TEST_GAME'], mod_banks.SHIP, 'general.mbnk').read_bytes()
        uses = {}
        for _, raw in bank_states.event_records(data):
            plays = {at + bank_states.PLAY_STATE for at, opcode, _ in bank_states.records(raw) if opcode == 0}
            for at, number, size in bank_states.states(raw):
                uses[number] = max(uses.get(number, (0, False)), (size, at in plays or raw[at - 8] & 7 == bank_states.SHUFFLE))
        numbers, gaps = sorted(uses), {}
        for number, following in zip(numbers, [*numbers[1:], u32(data, 0xC4) // 4]):
            size, exact = uses[number]
            if exact:
                gaps[size] = min(following - number, gaps.get(size, following))
        self.assertGreater(len(gaps), 1)
        self.assertEqual(gaps, {size: size for size in gaps})


if __name__ == '__main__':
    unittest.main()
