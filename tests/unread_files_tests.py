"""1 file that cannot be read is named, and what reads many goes on with the others."""

from contextlib import contextmanager, redirect_stderr
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import types
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'foundation/scripts')]
import rut_paths  # noqa: E402

rut_paths.bootstrap()
sys.path[:0] = [str(ROOT / folder) for folder in ('app/scripts', 'modules/RePort/porting', 'modules/ReInterface/rui')]
import port_sounds  # noqa: E402
import rui_corpus  # noqa: E402
import rui_retail_converter as converter  # noqa: E402
import sound_references  # noqa: E402
import tfc_route  # noqa: E402
import universal_map_audio_names as audio_names  # noqa: E402


class Case(unittest.TestCase):
    def setUp(self):
        self.top = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.enterContext(mock.patch.object(rut_paths, 'WORKSPACE', self.top / 'workspace'))
        (self.top / 'workspace').mkdir()
        self.said = self.enterContext(redirect_stderr(io.StringIO()))

    def file(self, name, data=b'good'):
        path = self.top / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        return path


def native(*kinds):
    """ReSearch that lists these kinds for a good file and stops for a bad one."""
    def run(args):
        files = [Path(a) for a in args[1:] if Path(a).is_file()]
        if bad := [p.name for p in files if p.read_bytes() == b'bad']:
            raise ValueError('damaged: ' + bad[0])
        if args[0] == 'export':
            out = Path(args[args.index('--out') + 1])
            for path in files:
                target = out / 'scripts/aisettings' / (path.stem + '.txt')
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(f'"footstep_type" "{path.stem}"')
        rows = [f'"{kind}","0x{i}","{p.name}","mdl/{p.stem}"' for i, p in enumerate(files) for kind in kinds]
        return '\n'.join(['"type","guid","file_name","asset_name"', *rows]).encode()

    return run


class Sounds(Case):
    def test_names_in_the_packages_of_a_mod(self):
        files = [self.file('a.rpak', b'one_sound\0'), self.file('b.rpak', b'bad'), self.file('c.rpak', b'last_sound\0')]
        failed = {}
        with mock.patch.object(port_sounds, '_native', native('stgs')):
            self.assertEqual({'one_sound', 'last_sound'}, port_sounds.names_said([], files, {'one_sound', 'last_sound'}, failed))
            self.assertEqual({files[1]: 'damaged: b.rpak'}, failed)
            self.assertRaisesRegex(ValueError, 'damaged: b.rpak', port_sounds.names_said, [], files, {'one_sound'})

    def test_packages_that_cannot_be_unpacked(self):
        head = b'RPak\x08\x00' + bytes(18) + b'\1' * 8 + bytes(24)
        files = [self.file(name, head + name.encode()) for name in ('a.rpak', 'bad.rpak', 'c.rpak')]

        def repackage(option, path):
            if b'bad' in path.read_bytes():
                raise ValueError('not compressed data')
            path.write_bytes(b'flat ' + path.read_bytes()[56:])

        from pilots import player_settings

        failed = {}
        with mock.patch.object(player_settings, 'repackage', repackage):
            port_sounds.unpack(files, self.top / 'work', failed)
            self.assertEqual({files[1]: 'not compressed data'}, failed)
            self.assertEqual([b'flat a.rpak', b'flat c.rpak'], [port_sounds.unpacked(p, self.top / 'work') for p in files[::2]])
            self.assertRaisesRegex(ValueError, 'bad.rpak: not compressed data', port_sounds.unpack, files, self.top / 'work')

    def test_the_own_assets_of_the_game(self):
        for name in ('common.rpak', 'broken.rpak'):
            self.file('game/paks/Win64/' + name, b'bad' if name[0] == 'b' else b'good')
        with mock.patch.object(port_sounds, '_native', native('aseq')):
            self.assertEqual({'0x0'}, port_sounds.stock_guids(self.top / 'game'))
        self.assertIn('broken.rpak: damaged', self.said.getvalue())

    def test_the_models_of_the_game(self):
        files = [self.file('a.rpak'), self.file('b.rpak', b'bad'), self.file('c.rpak')]
        names = {sound_references._model('mdl/a'), sound_references._model('mdl/c')}
        asked = []
        self.enterContext(mock.patch.object(rut_paths, 'HOST', self.file('host.exe')))

        def run(args):
            if args[0] == 'export':
                asked.append(Path(args[1]).name)
                if asked[-1] == 'a.rpak':
                    raise ValueError('no room')
                return b''
            return native('mdl_')(args)

        for _ in range(2):  # what is not complete is not kept for the next time
            asked.clear()
            with mock.patch.object(port_sounds, '_native', run):
                self.assertEqual([], sound_references.model_sounds(names, files))
            self.assertIn('a.rpak', asked)
            for cause in ('a.rpak: no room', 'b.rpak: damaged'):
                self.assertIn(cause, self.said.getvalue())
            self.said.truncate(0)

    def test_footsteps_of_a_source_game(self):
        import universal_tf2port as tf2port

        archives = [self.file('walker.vpk'), self.file('bad.vpk', b'bad')]
        with mock.patch.object(port_sounds, '_native', native('txt')), \
                mock.patch.object(tf2port, 'source_parts', lambda game: [types.SimpleNamespace(archives=archives, bases=[])]):
            port_sounds.footstep_types(self.top, ['mdl/walker.rmdl'], self.top / 'settings')
        self.assertTrue((self.top / 'settings/scripts/aisettings/walker.txt').is_file())
        self.assertIn('bad.vpk: damaged', self.said.getvalue())

    def test_sound_banks(self):
        banks = [self.file(f'banks/{name}.mbnk', b'bad' if name == 'bad' else b'good') for name in ('a', 'bad', 'c')]

        def run(args, stdout, stderr, **_):
            files = [Path(a) for a in args if a.endswith('.mbnk')]
            if any(p.read_bytes() == b'bad' for p in files):
                stderr.write(b'not a bank')
                return types.SimpleNamespace(returncode=1)
            stdout.write('type,guid,file_name,asset_name\n' + ''.join(f'miles_event,0,{p.name},{p.stem}_event\n' for p in files))
            return types.SimpleNamespace(returncode=0)

        with mock.patch.object(audio_names.subprocess, 'run', run):
            failed = {}
            self.assertEqual((('a.mbnk', 'a_event'), ('c.mbnk', 'c_event')), audio_names.miles_inventory('host', banks, failed))
            self.assertEqual([banks[1]], list(failed))
            self.assertEqual({'a_event', 'c_event'}, audio_names.bank_events('host', self.top / 'banks'))
            self.assertIn('bad.mbnk', self.said.getvalue())
            self.assertRaisesRegex(ValueError, 'not a bank', audio_names.miles_inventory, 'host', banks)
            self.assertRaisesRegex(ValueError, 'No sound bank could be read', audio_names.bank_events, 'host', banks[1])


class Surfaces(Case):
    def test_the_next_archive_is_used_and_the_bad_one_named(self):
        archives = [self.file(f'{name}/englishclient_frontend.bsp.pak000_dir.vpk', name.encode()) for name in ('bad', 'good')]

        def run(args, **_):
            if args[1] == 'list':
                rows = [{'package': str(p), 'name': 'scripts/surfaceproperties_manifest.txt'} for p in archives]
                return types.SimpleNamespace(returncode=2, stderr=b'', stdout=json.dumps(
                    {'passed': False, 'assets': rows, 'unread': [{'package': 'third.vpk', 'error': 'no tree'}]}).encode())
            if Path(args[2]).read_bytes() == b'bad':
                return types.SimpleNamespace(returncode=1, stderr=b'damaged', stdout=b'')
            out = Path(args[args.index('--out') + 1]) / 'made'
            out.mkdir(parents=True)
            return types.SimpleNamespace(returncode=0, stderr=b'', stdout=b'')

        recipe = {'models': {'source_packages': list(map(str, archives))}}
        found = lambda base, kind: base / 'made' if (base / 'made').is_dir() else None  # noqa: E731
        with mock.patch.object(tfc_route.subprocess, 'run', run), mock.patch.object(tfc_route, 'surface_manifest', found):
            self.assertEqual(self.top / 'work/1/made', tfc_route._source_manifest(recipe, self.top / 'none', 'host', self.top / 'work'))
            for cause in ('damaged', 'third.vpk: no tree'):
                self.assertIn(cause, self.said.getvalue())
            archives[1].write_bytes(b'bad')
            (self.top / 'work/1/made').rmdir()
            self.assertRaisesRegex(ValueError, 'third.vpk: no tree; .*damaged; .*damaged',
                                   tfc_route._source_manifest, recipe, self.top / 'none', 'host', self.top / 'work')


class Images(Case):
    def test_atlases(self):
        files = [self.file(f'{name}.rpak', name.encode()) for name in ('a', 'bad', 'c')]

        def run(args):
            package = Path(args[2])
            if package.stem == 'bad':
                raise ValueError('damaged')
            args[-1].mkdir(parents=True)
            (args[-1] / 'sheet.json').write_text(json.dumps({'type': 'uimg', 'columns': ['name', 'hash'], 'rows': [[package.stem, '0x1' + package.stem]]}))

        def reader(host):
            return lambda paths: [{'type': 'uimg', 'guid': '0x1', 'name': p.stem, 'package': str(p), 'dependencies': []} for p in map(Path, paths)]

        host = self.file('host.exe')
        with mock.patch.object(converter.package_listings, 'reader', reader), mock.patch.object(converter, 'run_json', run), mock.patch.object(converter, 'HOME', self.top):
            (self.top / 'build').mkdir()
            host.rename(self.top / 'build/resource_universal.exe')
            failed = {}
            found = converter.atlas_catalog(files, self.top / 'out', failed)
            self.assertEqual(({'a', 'c'}, ['damaged']), ({n for n in found if ':' not in n}, list(failed.values())))
            self.assertRaisesRegex(ValueError, 'damaged', converter.atlas_catalog, files[1:2], self.top / 'out')

    def test_the_corpus_names_a_package_and_goes_on(self):
        @contextmanager
        def opened(path, decoder):
            if Path(path).stem == 'bad':
                raise ValueError('damaged')
            yield Path(path).stem, 0

        unread = {}
        with mock.patch.object(rui_corpus, 'open_native_package', opened), \
                mock.patch.object(rui_corpus, 'native_catalog', lambda package: {1: 'widget_' + package}):
            found = rui_corpus.widgets([Path('bad.rpak'), Path('good.rpak')], unread)
            self.assertEqual(({'widget_good'}, ['bad.rpak']), (found.keys(), list(unread)))
            rows = rui_corpus.convert_some(('bad.rpak', ['x', 'y'], '', None, {}))
        self.assertEqual([('x', ['package: ValueError: damaged'], {}), ('y', ['package: ValueError: damaged'], {})], rows)


if __name__ == '__main__':
    unittest.main()
