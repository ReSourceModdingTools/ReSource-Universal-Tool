"""The folders of a source game: installed, packed and unpacked files, several folders, and what each reader finds in them."""

from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'foundation/scripts'))
import rut_paths  # noqa: E402

rut_paths.bootstrap()
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'modules/ReBuild/ai_authoring')]
import port_sounds  # noqa: E402
import source_folders  # noqa: E402
from source_set import SourceSet  # noqa: E402
import universal_tf2port as tf2port  # noqa: E402
from weapons.source_files import SourceFiles  # noqa: E402

PROFILE = tf2port.load_profile()


def vpk(files):
    """A directory VPK with its files in the directory itself. files: {name: bytes}."""
    tree = {}
    for name, data in files.items():
        folder, _, rest = name.rpartition('/')
        stem, _, suffix = rest.rpartition('.')
        tree.setdefault(suffix, {}).setdefault(folder, {})[stem] = data
    out = b''
    for suffix, folders in tree.items():
        out += suffix.encode() + b'\0'
        for folder, names in folders.items():
            out += folder.encode() + b'\0'
            for stem, data in names.items():  # the preload of an entry has 16 bits
                assert len(data) < 65536, stem
                out += stem.encode() + b'\0' + struct.pack('<IHHIIH', zlib.crc32(data), len(data), 0x7FFF, 0, 0, 0xFFFF) + data
            out += b'\0'
        out += b'\0'
    out += b'\0'
    return struct.pack('<III', 0x55AA1234, 1, len(out)) + out


def model(version, text=b''):
    return b'IDST' + struct.pack('<i', version) + text


def bank(version):
    return b'MSTR' + struct.pack('<I', version) + bytes(64)


class Folders(unittest.TestCase):
    def setUp(self):
        held = tempfile.TemporaryDirectory(dir=rut_paths.WORKSPACE)
        self.addCleanup(held.cleanup)
        self.top, self.tools = Path(held.name).resolve(), tf2port.Tools()

    def write(self, name, data=b'x'):
        path = self.top / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data if isinstance(data, bytes) else data.encode())
        return path

    def source(self, *folders, game='tf2'):
        return tf2port.Source(self.tools, PROFILE, game, tf2port.find_source(PROFILE, game, [self.top / f for f in folders]))

    def kinds(self, folder, game='tf2'):
        data = PROFILE['sources'][game]
        return source_folders.Part(data, tf2port.source_games(PROFILE)[0][game].get('executable'), self.top / folder).kinds()

    def test_what_a_folder_holds(self):
        exe = tf2port.source_games(PROFILE)[0]['tf2']['executable']
        self.write('install/' + exe)
        self.write('install/vpk/englishclient_mp_common.bsp.pak000_dir.vpk')
        self.write('install/r2/paks/Win64/ui.rpak')
        self.write('packed/deep/client_mp_common.bsp.pak000_dir.vpk')
        self.write('loose/materials/a.vmt')
        self.write('both/materials/a.vmt')
        self.write('both/other/ui.rpak')
        self.write('sounds/general.mbnk', bank(13))
        self.write('nothing/readme.txt')
        self.assertEqual([self.kinds(f) for f in ('install', 'packed', 'loose', 'both', 'sounds', 'nothing')],
                         [['installed'], ['packed'], ['unpacked'], ['packed', 'unpacked'], ['packed'], []])

    def test_a_folder_without_the_game_is_refused_and_says_what_is_expected(self):
        self.write('nothing/readme.txt')
        self.write('one/models/a.mdl', model(52))
        with self.assertRaisesRegex(ValueError, 'is not in .*Choose the folder of the installed game'):
            self.source('nothing')
        with self.assertRaisesRegex(ValueError, 'are those of Titanfall'):
            self.source('one')
        self.assertTrue(self.source('one', game='tf1').loose)
        with self.assertRaisesRegex(ValueError, 'is not there'):
            self.source('absent')

    def test_the_first_folder_counts_and_unpacked_comes_before_packed(self):
        self.write('a/materials/one.vmt', 'loose a')
        self.write('a/x_dir.vpk', vpk({'materials/one.vmt': b'packed a', 'materials/two.vmt': b'packed a'}))
        self.write('b/materials/one.vmt', 'loose b')
        self.write('b/materials/two.vmt', 'loose b')
        self.write('b/materials/three.vmt', 'loose b')
        said = lambda *folders: {n: SourceFiles(self.tools, self.source(*folders), self.top / ('work' + ''.join(folders))).text(f'materials/{n}.vmt')  # noqa: E731
                                 for n in ('one', 'two', 'three')}
        self.assertEqual(said('a', 'b'), {'one': 'loose a', 'two': 'packed a', 'three': 'loose b'})
        self.assertEqual(said('b', 'a'), {'one': 'loose b', 'two': 'loose b', 'three': 'loose b'})

    def test_several_folders_are_saved_and_joined_with_the_install(self):
        self.write('a/materials/one.vmt')
        self.write('b/materials/one.vmt')
        settings = self.write('settings.json', json.dumps({'sourceGames': {'tf2': [str(self.top / n) for n in ('b', 'gone', 'a')]}}))
        with mock.patch.dict(os.environ, RUT_SETTINGS=str(settings)), mock.patch.object(tf2port, 'installed_source', return_value=self.top / 'game'):
            found = tf2port.find_source(PROFILE, 'tf2')
        self.assertEqual(source_folders.folders(found), (self.top / 'b', self.top / 'a', self.top / 'game'))

    def test_a_link_that_leads_out_of_the_folder_is_left_alone(self):
        self.write('secret/materials/hidden.vmt')
        self.write('secret/bank.rpak')
        self.write('chosen/materials/own.vmt')
        for link, target in (('chosen/more', 'secret'), ('chosen/materials/in', 'secret/materials')):
            made = subprocess.run(['cmd', '/c', 'mklink', '/J', str(self.top / link), str(self.top / target)], capture_output=True)
            if made.returncode:
                self.skipTest('no links on this disk')
            self.addCleanup(os.rmdir, self.top / link)
        source = self.source('chosen')
        self.assertEqual([part.packages for part in source.parts], [[]])
        self.assertEqual(sorted(SourceFiles(self.tools, source, self.top / 'work').names), ['materials/own.vmt'])

    def test_a_missing_package_is_named(self):
        self.write('packed/client_mp_common.bsp.pak000_dir.vpk', vpk({'a/b.txt': b'x'}))
        with self.assertRaisesRegex(ValueError, r'ui\.rpak is not in .*packed'):
            self.source('packed').package('ui')
        with self.assertRaisesRegex(ValueError, r'server\.dll of .* comes with the installed game'):
            self.source('packed').file('server.dll')

    def test_a_sound_bank_beside_other_files_of_the_game_is_found(self):
        self.write('a/materials/one.vmt')
        self.write('a/audio/old.mbnk', bank(12))
        wanted = self.write('a/audio/general.mbnk', bank(13))
        self.assertEqual(port_sounds.source_install([self.top / 'a']), (self.top / 'a', wanted))

    def test_the_footsteps_of_a_game_come_from_packed_and_unpacked_settings(self):
        text = '"x"\n{\n"model" "models/one.mdl"\n"footstep_type" "%s"\n}\n'
        self.write('packed/x_dir.vpk', vpk({'scripts/aisettings/npc_one.txt': (text % 'old').encode()}))
        self.write('loose/scripts/aisettings/npc_one.txt', text % 'new')
        for folders, step in ((['packed'], 'old'), (['loose'], 'new'), (['loose', 'packed'], 'new')):
            source = tf2port.find_source(PROFILE, 'tf2', [self.top / f for f in folders])
            self.assertEqual(port_sounds.footstep_types(source, ['models/one.mdl'], self.top / f'work-{"-".join(folders)}'), {step})

    def test_a_packed_older_game_gives_the_same_files_as_an_unpacked_one(self):
        material = b'"VertexLitGeneric" { "$basetexture" "models/a/skin" }'
        files = {'materials/models/a/skin.vmt': material, 'materials/models/a/skin.vtf': b'VTF', 'scripts/surfaceproperties.txt': b'"a" {}'}
        for name, data in files.items():
            self.write('loose/' + name, data)
        self.write('packed/x_dir.vpk', vpk(files))
        made = {}
        for form in ('loose', 'packed'):
            source = self.source(form, game='tf1')
            held = None if source.loose else SourceFiles(self.tools, source, self.top / 'files')
            taken = SourceSet(held.work if held else source.root, self.top / ('set-' + form), held)
            taken.add_material_files(['models/a/skin'])
            taken.add_files(['scripts/surfaceproperties.txt'])
            made[form] = {p.relative_to(taken.folder).as_posix(): p.read_bytes() for p in sorted(taken.folder.rglob('*')) if p.is_file()}
        self.assertEqual(made['loose'], files)
        self.assertEqual(made['packed'], files)


class SharedLists(unittest.TestCase):
    def test_a_list_that_is_still_being_made_is_not_answered_from(self):
        """Models ask for their loose materials at the same time. The list takes a moment, and each of them needs all of it."""
        first, last = PROFILE['sources']['tf2']['loose_material']
        name = first.replace('\\', '/') + 'models/made_up/one' + last
        asked = threading.Event()

        class Slow:
            def list(self, archives, *_):
                asked.set()
                time.sleep(0.2)
                return [{'name': name, 'package': str(archives[0])}]

        with tempfile.TemporaryDirectory() as folder:
            source = tf2port.Source(Slow(), PROFILE, 'tf2', folder)
            archive = Path(folder) / 'a.vpk'
            source._places = {tf2port._same_file(archive): (0,)}
            with mock.patch.object(source, 'archives', return_value=[archive]), ThreadPoolExecutor() as pool:
                one = pool.submit(source.loose_file, 'loose_material', archive, 'models/made_up/one')
                self.assertTrue(asked.wait(5))
                others = [pool.submit(source.loose_file, 'loose_material', archive, 'models/made_up/one') for _ in range(4)]
                self.assertEqual([(str(archive), name)] * 5, [job.result() for job in (one, *others)])


if __name__ == '__main__':
    unittest.main()
