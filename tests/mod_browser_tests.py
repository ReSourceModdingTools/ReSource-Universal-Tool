"""Mods from a mod site: everything runs against a server on this PC. Usage: python tests/mod_browser_tests.py"""

import contextlib
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import base64
import io
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import unittest
from unittest import mock
import uuid
import warnings
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'modules/ModBrowser/scripts'))
import universal_mod_browser as browser  # noqa: E402
import rut_archive  # noqa: E402
import rut_compressed  # noqa: E402
import rut_secrets  # noqa: E402
import rut_web  # noqa: E402

redeploy = browser.redeploy
VDF = '"Mod"\n{{\n\t"name"\t"{0}"\n\t"id"\t"{0}"\n\t"author"\t"a"\n\t"description"\t"About {0}"\n\t"version"\t"{1}"\n}}\n'
TOKEN = 'tss_a-secret-token'


def png(width=256, height=256):
    chunk = lambda kind, data: struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))  # noqa: E731
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(bytes((width + 1) * height))) + chunk(b'IEND', b'')


def pack(files):
    out = io.BytesIO()
    with warnings.catch_warnings(), zipfile.ZipFile(out, 'w') as z:
        warnings.simplefilter('ignore')
        for name, data in files:
            z.writestr(name, data)
    return out.getvalue()


def package(name, version, files=(), needs=(), **more):
    manifest = {'name': name, 'version_number': version, 'website_url': '', 'description': f'About {name}', 'dependencies': list(needs), **more}
    return pack([('manifest.json', json.dumps(manifest)), ('icon.png', png()), ('README.md', f'# {name}'), *files])


class Site:
    """The parts of Thunderstore that RUT uses, on this PC."""

    def __init__(self):
        self.files, self.rows, self.seen, self.parts, self.fail = {}, {}, [], {}, {}
        self.result, self.looks, self.changed = None, 0, 'Fri, 01 Jan 2027 00:00:00 GMT'
        site = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def answer(self, code, data=b'', **headers):
                data = data if isinstance(data, bytes) else json.dumps(data).encode()
                self.send_response(code)
                for key, value in headers.items():
                    self.send_header(key.replace('_', '-'), value)
                self.send_header('Content-Length', str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def handle_all(self):
                body = self.rfile.read(int(self.headers.get('Content-Length') or 0))
                site.seen.append((self.command, self.path, dict(self.headers), body))
                site.reply(self, body)

            do_GET = do_POST = do_PUT = handle_all

        self.server = ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.url = f'http://127.0.0.1:{self.server.server_port}'
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def add(self, team, name, version, files=(), needs=(), listed=True, categories=('Mods',), **more):
        full = f'{team}-{name}-{version}'
        data = package(name, version, files, needs)
        self.files[f'/file/{full}'] = data
        version_row = {'name': name, 'full_name': full, 'description': f'About {name}', 'icon': f'{self.url}/icon/{full}', 'version_number': version, 'dependencies': list(needs),
                       'download_url': '', 'downloads': 3, 'date_created': version, 'website_url': '', 'is_active': True, 'file_size': len(data)}
        if listed:
            row = self.rows.setdefault(f'{team}-{name}', {
                'name': name, 'full_name': f'{team}-{name}', 'owner': team, 'package_url': 'p', 'date_created': version, 'date_updated': version, 'rating_score': 1,
                'is_pinned': False, 'is_deprecated': False, 'has_nsfw_content': False, 'categories': list(categories), 'versions': [], **more})
            row['versions'].insert(0, version_row)
        else:
            self.files[f'/api/experimental/package/{team}/{name}/{version}/'] = json.dumps({k: v for k, v in version_row.items() if k != 'file_size'}).encode()

    def reply(self, h, body):
        path = h.path
        if (fail := self.fail.get(path)):
            return h.answer(*fail.pop(0)) if len(fail) > 1 else h.answer(*fail[0])
        if '/usermedia/' in path or '/submission/' in path:
            if h.headers.get('Authorization') != f'Bearer {TOKEN}':
                return h.answer(401, {'detail': 'Invalid Service Account token'})
        if path == '/c/r5reloaded/api/v1/package/':
            if h.headers.get('If-Modified-Since') == self.changed:
                return h.answer(304)
            return h.answer(200, list(self.rows.values()), Last_Modified=self.changed)
        if path.startswith('/package/download/'):
            return h.answer(302, Location='/file/' + '-'.join(path.strip('/').split('/')[2:]))
        if path == '/api/experimental/community/r5reloaded/category/':
            return h.answer(200, {'pagination': {'next_link': None}, 'results': [{'name': 'Mods', 'slug': 'mods'}, {'name': 'Maps', 'slug': 'maps'}]})
        if path.endswith('/initiate-upload/'):
            self.size, step = json.loads(body)['file_size_bytes'], 100
            self.upload = str(uuid.uuid4())
            return h.answer(201, {'user_media': {'uuid': self.upload}, 'upload_urls': [
                {'part_number': n + 1, 'url': f'{self.url}/store/{n + 1}?signature=x', 'offset': o, 'length': min(step, self.size - o)}
                for n, o in enumerate(range(0, self.size, step))]})
        if path.startswith('/store/'):
            if base64.b64encode(hashlib.md5(body).digest()).decode() != h.headers.get('Content-MD5'):
                return h.answer(400)
            number = int(path.split('/')[2].split('?')[0])
            self.parts[number] = body
            return h.answer(200, ETag=f'"tag{number}"')
        if path.endswith('/finish-upload/'):
            assert json.loads(body)['parts'] == [{'ETag': f'"tag{n}"', 'PartNumber': n} for n in sorted(self.parts)]
            return h.answer(200, {})
        if path.endswith('/abort-upload/'):
            return h.answer(200, {})
        if path.endswith('/submit-async/'):
            self.form = json.loads(body)
            return h.answer(200, {'id': '7', 'status': 'PENDING', 'task_error': False})
        if path.endswith('/poll-async/7/'):
            self.looks += 1
            if self.looks < 3:
                return h.answer(200, {'id': '7', 'status': 'PENDING', 'task_error': False})
            return h.answer(200, self.result or {'id': '7', 'status': 'FINISHED', 'form_errors': None, 'task_error': False, 'result': {
                'available_communities': [{'community': {'identifier': 'r5reloaded'}, 'categories': [], 'url': 'https://site/p'}]}})
        if path in self.files:
            return h.answer(200, self.files[path])
        h.answer(404, {'detail': 'Not found.'})

    def count(self, text):
        return sum(text in path for _, path, _, _ in self.seen)


class Case(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.game, self.work = self.root / 'game', self.root / 'work'
        (self.game / 'platform/scripts').mkdir(parents=True)
        (self.game / 'mods').mkdir()
        self.work.mkdir()
        self.site = Site()
        self.addCleanup(self.site.server.server_close)
        self.addCleanup(self.site.server.shutdown)
        (self.root / 'profile.json').write_text(json.dumps({'service': self.site.url, 'submit_look_seconds': 0}))
        self.secrets = {}
        for patch in (mock.patch.object(redeploy, '_game_closed'), mock.patch.object(redeploy, 'refresh_voices', return_value=[]),
                      mock.patch.object(browser.rut_paths, 'WORKSPACE', self.work),
                      mock.patch.object(rut_secrets, 'read', self.secrets.get), mock.patch.object(rut_secrets, 'save', self.secrets.__setitem__),
                      mock.patch.object(rut_secrets, 'forget', lambda name: self.secrets.pop(name, None))):
            patch.start()
            self.addCleanup(patch.stop)

    def tearDown(self):
        self.assertEqual([], list(self.work.glob('archive-*')) + list(self.work.rglob('download-*')), 'the unpacked files must be gone')

    def run_worker(self, action, *args):
        out = io.StringIO()
        game = ['--game', str(self.game)] if action in ('list', 'install', 'installed', 'update', 'remove') else []
        with contextlib.redirect_stdout(out):
            code = browser.main(['--profile', str(self.root / 'profile.json'), action, *map(str, args), *game])
        answer = json.loads(out.getvalue())
        self.assertEqual(code == 0, answer['ok'])
        return answer

    def good(self, *args):
        answer = self.run_worker(*args)
        self.assertTrue(answer['ok'], answer)
        return answer

    def bad(self, *args):
        answer = self.run_worker(*args)
        self.assertFalse(answer['ok'], answer)
        return ' '.join(e if isinstance(e, str) else e['message'] for e in answer['errors'])

    def folders(self):
        return sorted(p.name for p in (self.game / 'mods').iterdir() if p.is_dir())

    def file(self, name, data):
        (self.root / name).write_bytes(data)
        return self.root / name

    def mod(self, name, version='1', *files):
        return [(f'{name}/mod.vdf', VDF.format(name, version)), *((f'{name}/{f}', f) for f in files)]


class Browse(Case):
    def test_sections_and_several_categories(self):
        self.site.add('A', 'Gun', '1.0.0', categories=('Weapon', 'Model'), rating_score=2)
        self.site.add('A', 'Town', '1.0.0', categories=('Map',), rating_score=9)
        self.site.add('A', 'All_Of_It', '1.0.0', categories=('Modpack', 'Map'))
        names = lambda *args: [r['name'] for r in self.good('list', '--sort', 'likes', *args)['packages']]  # noqa: E731
        self.assertEqual(['Town', 'Gun', 'All Of It'], names())
        self.assertEqual(['Town', 'Gun'], names('--section', 'mods'))
        self.assertEqual(['All Of It'], names('--section', 'Modpacks'))
        self.assertEqual(['Town', 'Gun'], names('--section', 'Mods', '--category', 'map', '--category', 'Weapon'))
        self.assertIn('Mods, Modpacks', self.bad('list', '--section', 'Other'))
        counts = self.good('list', '--section', 'Mods', '--search', 'gun')['counts']
        self.assertEqual({'all': 3, 'sections': {'Mods': 2, 'Modpacks': 1}, 'categories': {'Weapon': 1, 'Model': 1, 'Map': 2, 'Modpack': 1}}, counts)
        self.assertEqual(['Mods', 'Modpacks'], self.good('categories')['sections'])

    def test_pictures_are_loaded_once(self):
        for name in ('Good', 'Small', 'Gone'):
            self.site.add('A', name, '1.0.0', self.mod('Mod.' + name))
        self.site.files |= {'/icon/A-Good-1.0.0': png(), '/icon/A-Small-1.0.0': png(64, 64)}
        self.assertEqual([None] * 3, [r['picture'] for r in self.good('list')['packages']])
        rows = self.good('pictures', 'A-Good', 'A-Small', 'A-Gone')['pictures']
        self.assertEqual([png(), None, None], [r['picture'] and Path(r['picture']).read_bytes() for r in rows])
        self.assertIn('64x64', rows[1]['problem'])
        self.assertIn('404', rows[2]['problem'])
        self.good('pictures', 'A-Good')
        self.assertEqual(1, self.site.count('/icon/A-Good'))
        self.assertEqual(rows[0]['picture'], next(r['picture'] for r in self.good('list')['packages'] if r['name'] == 'Good'))
        written = Path(rows[0]['picture']).stat().st_mtime_ns
        self.good('install', 'A-Good')
        self.assertEqual(written, Path(rows[0]['picture']).stat().st_mtime_ns, 'the same picture is not written again while the window shows it')

    def test_every_version_with_its_changelog(self):
        log = '# Changelog\n## [1.1.0] - 2026-12-01\n### Fixed\n- a sound of 1.0.0\n```\n# no heading\n```\n## v1.0\nFirst\n## Thanks\nAll\n'
        path = '/api/experimental/package/A/Good/{}/changelog/'
        for version, text in (('1.0.0', None), ('1.1.0', log), ('1.2.0', log), ('1.3.0', '**1.3.0**\nNew\n\n**1.1.0**\nOld')):
            self.site.add('A', 'Good', version)
            self.site.files[path.format(version)] = json.dumps({'markdown': text}).encode()
        self.site.add('A', 'Good', '1.4.0')
        self.assertEqual([('1.4.0', '1.4.0', 3), ('1.3.0', '1.3.0', 3), ('1.2.0', '1.2.0', 3), ('1.1.0', '1.1.0', 3), ('1.0.0', '1.0.0', 3)],
                         [(r['version'], r['created'], r['downloads']) for r in self.good('versions', 'A-Good')['versions']])
        self.assertTrue(all(r['bytes'] > 100 for r in self.good('versions', 'A-Good')['versions']))
        self.assertEqual(0, self.site.count('/changelog/'), 'a changelog is loaded when it is opened')
        for version, changes, text in (('1.0.0', None, None), ('1.1.0', '### Fixed\n- a sound of 1.0.0\n```\n# no heading\n```', log), ('1.2.0', log, log),
                                       ('1.3.0', 'New', '**1.3.0**\nNew\n\n**1.1.0**\nOld'), ('1.4.0', None, None)):
            for _ in range(2):
                answer = self.good('changelog', 'A-Good-' + version)
                self.assertEqual((version, changes, text), (answer['version'], answer['changes'], answer['text']))
        self.assertEqual(5, self.site.count('/changelog/'), 'and then kept')
        self.assertEqual('First', browser._changes(log, '1.0.0'))
        self.assertIsNone(browser._changes('## 11.1.0\nx', '1.1.0'))
        self.assertIn('is not on', self.bad('changelog', 'A-Good-9.0.0'))
        self.assertIn('not in the community', self.bad('versions', 'A-None'))

    def test_an_installed_archive_keeps_its_picture(self):
        self.good('install', self.file('Team-Mine-1.0.0.zip', package('Mine', '1.0.0', self.mod('Mod.Mine'))), '--game', self.game)
        row, = self.good('installed', '--offline')['packages']
        self.assertEqual((png(), None), (Path(row['picture'] or 'none').read_bytes(), row['card']))

    def test_search_filters_and_the_kept_list(self):
        self.site.add('Team', 'Big_Map', '1.0.0', categories=('Map',))
        self.site.add('Team', 'Big_Map', '1.0.10', categories=('Map',))
        self.site.add('Other', 'Sound', '2.0.0')
        self.site.add('Other', 'Old', '1.0.0', is_deprecated=True)
        self.site.add('Other', 'Adult', '1.0.0', has_nsfw_content=True)
        rows = self.good('list', '--sort', 'name')['packages']
        self.assertEqual(['Team-Big_Map', 'Other-Sound'], [r['package'] for r in rows])
        self.assertEqual(('1.0.10', 6, None), (rows[0]['version'], rows[0]['downloads'], rows[0]['installed']))
        self.assertEqual(['Team-Big_Map'], [r['package'] for r in self.good('list', '--search', 'map BIG')['packages']])
        self.assertEqual(['Team-Big_Map'], [r['package'] for r in self.good('list', '--category', 'map')['packages']])
        self.assertEqual(4, len(self.good('list', '--adult', '--deprecated')['packages']))
        lists = [headers for _, path, headers, _ in self.site.seen if path.endswith('/v1/package/')]
        self.assertEqual([None] + [self.site.changed] * 3, [h.get('If-Modified-Since') for h in lists])
        self.assertTrue(all('Authorization' not in h and h['User-Agent'] == 'generic-client' for _, _, h, _ in self.site.seen))

    def test_a_server_that_asks_to_wait_and_one_that_is_gone(self):
        self.site.fail['/c/r5reloaded/api/v1/package/'] = [(429, b'', ), (404, {'detail': 'Not found.'})]
        self.assertIn('429: no reason given', self.bad('list'))
        self.assertIn('404: Not found.', self.bad('list'))
        waits = []
        with mock.patch.object(rut_web.time, 'sleep', waits.append), mock.patch.object(rut_web, '_wait', side_effect=[5, None]):
            self.site.fail['/c/r5reloaded/api/v1/package/'] = [(503, b''), (503, b'later')]
            self.assertIn('later', self.bad('list'))
        self.assertEqual([5], waits)
        self.site.server.shutdown()
        self.site.server.server_close()
        self.assertIn('could not be reached', self.bad('list'))

    def test_only_safe_addresses(self):
        for url in ('http://example.com/x', 'file:///C:/x', 'ftp://127.0.0.1/x'):
            with self.assertRaisesRegex(ValueError, 'Not a safe web address'):
                rut_web._checked(url)


class Install(Case):
    def test_a_package_with_what_it_needs(self):
        self.site.add('Lib', 'Base', '1.0.0', self.mod('Base', '1', 'a.txt'))
        self.site.add('Lib', 'Base', '1.2.0', self.mod('Base', '1.2', 'a.txt'))
        self.site.add('Far', 'Hidden', '0.1.0', [('mod.vdf', VDF.format('Hidden', '1'))], listed=False)
        self.site.add('Team', 'Main', '1.0.0', self.mod('Main'), ['Lib-Base-1.2.0', 'Far-Hidden-0.1.0'])
        self.site.add('Team', 'Pack', '1.0.0', (), ['Team-Main-1.0.0', 'Lib-Base-1.0.0'])
        answer = self.good('install', 'Team-Pack')
        self.assertEqual(['Lib-Base-1.2.0', 'Far-Hidden-0.1.0', 'Team-Main-1.0.0', 'Team-Pack-1.0.0'], [r['package'] for r in answer['installed']])
        self.assertEqual([[]] * 4, [r['missing'] for r in answer['installed']])
        self.assertEqual(['Base', 'Far-Hidden', 'Main'], self.folders())
        self.assertEqual([], [p.name for p in self.game.rglob('*') if p.name in ('manifest.json', 'icon.png', 'README.md')])
        have = {r['package']: r for r in self.good('installed')['packages']}
        self.assertEqual({'Lib-Base': '1.2.0', 'Far-Hidden': '0.1.0', 'Team-Main': '1.0.0'}, {k: r['version'] for k, r in have.items()})
        self.assertEqual([], list(self.work.rglob('*.zip')), 'the archives are gone after the install')

    def test_update_then_undo_in_redeploy(self):
        import universal_transactions

        kept = universal_transactions.keeping(True)
        kept.__enter__()
        self.addCleanup(kept.__exit__, None, None, None)
        self.site.add('Team', 'Main', '1.0.0', [*self.mod('Main', '1', 'old.txt'), *self.mod('Extra')])
        self.good('install', 'Team-Main')
        redeploy.set_enabled(self.game, 'Main', False)
        self.site.add('Team', 'Main', '1.0.1', self.mod('Main', '2', 'new.txt'))
        self.site.changed = 'Fri, 01 Jan 2027 01:00:00 GMT'
        self.assertTrue(self.good('installed')['packages'][0]['update'])
        self.good('update')
        self.assertEqual(['Main'], self.folders(), 'a mod the new version does not have goes')
        self.assertEqual(['mod.vdf', 'new.txt', 'resource-package-Team-Main.json'], sorted(p.name for p in (self.game / 'mods/Main').iterdir()))
        self.assertEqual('disabled', redeploy.scan(self.game)['mods'][0]['load_state'], 'an update keeps a mod off')
        self.assertEqual([], self.good('update')['installed'])
        for row in redeploy.history(self.game)['transactions'][:2]:
            redeploy.rollback(self.game, row['id'])
        self.assertEqual(['1.0.0'], [r['version'] for r in self.good('installed', '--offline')['packages']], 'the record went back with the files')

    def test_all_packages_of_an_install_are_merged_once(self):
        """Also when the last one fails, and when the merge does, each goes in by itself."""
        files = [self.file(f'{name}.zip', pack(self.mod(name))) for name in ('First', 'Second', 'Third')]
        files.append(self.file('Nothing.zip', pack([('readme.txt', 'x')])))
        whole, calls = redeploy.rebase_plan, []
        with mock.patch.object(redeploy, 'rebase_plan', side_effect=lambda *a: calls.append(1) or whole(*a)):
            self.assertIn('no mod', self.bad('install', *files))
        self.assertEqual((len(calls), self.folders()), (1, ['First', 'Second', 'Third']))

        def stops(game, *rest):
            if (game / 'mods/Fourth').is_dir():
                raise ValueError('its script cannot be merged')
            return whole(game, *rest)

        more = [self.file(f'{name}.zip', pack(self.mod(name))) for name in ('Fourth', 'Fifth')]
        with mock.patch.object(redeploy, 'rebase_plan', side_effect=stops):
            self.assertIn('Fourth.zip was not installed: its script cannot be merged', self.bad('install', *more))
        self.assertEqual((self.folders(), redeploy.due(self.game)), (['Fifth', 'First', 'Second', 'Third'], []))

    def test_a_failure_stops_only_what_needs_it(self):
        self.site.add('Lib', 'Base', '1.0.0', self.mod('Base'))
        self.site.add('Team', 'Main', '1.0.0', [('Main/mod.vdf', '"Mod"\n{\n\t"name"\t"x"\n}\n')], ['Lib-Base-1.0.0'])
        self.site.add('Team', 'Gone', '1.0.0', self.mod('Gone'))
        self.site.fail['/file/Team-Gone-1.0.0'] = [(404, b'')] * 9
        self.site.add('Team', 'OnGone', '1.0.0', self.mod('OnGone'), ['Team-Gone-1.0.0'])
        self.site.add('Team', 'Good', '1.0.0', self.mod('Good'))
        answer = self.run_worker('install', 'Team-Main', 'Team-OnGone', 'Team-Good')
        self.assertEqual(['Lib-Base-1.0.0', 'Team-Good-1.0.0'], [r['package'] for r in answer['installed']])
        self.assertEqual({'Team-Main-1.0.0', 'Team-Gone-1.0.0', 'Team-OnGone-1.0.0'}, set(answer['not_installed']))
        self.assertEqual('it needs Team-Gone-1.0.0', answer['not_installed']['Team-OnGone-1.0.0'])
        self.assertEqual((False, 3), (answer['ok'], len(answer['errors'])))
        self.assertEqual(['Base', 'Good'], self.folders())

    def test_packages_that_need_each_other_go_together(self):
        self.site.add('A', 'One', '1.0.0', [('One/mod.vdf', '"Mod"\n{\n\t"name"\t"x"\n}\n')], ['A-Two-1.0.0'])
        self.site.add('A', 'Two', '1.0.0', self.mod('Mod.Two'), ['A-One-1.0.0'])
        answer = self.run_worker('install', 'A-One')
        self.assertEqual(({'A-One-1.0.0', 'A-Two-1.0.0'}, []), (set(answer['not_installed']), answer['installed']))
        self.assertEqual([], self.folders())

    def test_an_update_that_fails_puts_the_old_version_back_without_backups(self):
        self.site.add('Team', 'Main', '1.0.0', [*self.mod('Main', '1', 'old.txt'), *self.mod('Other', '1')])
        self.good('install', 'Team-Main')
        self.site.add('Team', 'Main', '1.0.1', [*self.mod('Main', '2', 'new.txt'), ('mods/Zbad/mod.vdf', '"Mod"\n{\n\t"name"\t"x"\n}\n')])
        self.site.changed = 'Fri, 01 Jan 2027 01:00:00 GMT'
        self.bad('update')
        self.assertEqual((['Main', 'Other'], True), (self.folders(), (self.game / 'mods/Main/old.txt').is_file()))
        self.assertFalse((self.game / 'mods/Main/new.txt').exists())

    def test_packages_that_need_each_other(self):
        self.site.add('A', 'One', '1.0.0', self.mod('Mod.One'), ['A-Two-1.0.0'])
        self.site.add('A', 'Two', '1.0.0', self.mod('Mod.Two'), ['A-One-1.0.0'])
        self.good('install', 'A-One')
        self.assertEqual(['Mod.One', 'Mod.Two'], self.folders())

    def test_a_short_download_is_refused(self):
        self.site.add('Team', 'Main', '1.0.0', self.mod('Main'))
        self.site.files['/file/Team-Main-1.0.0'] = self.site.files['/file/Team-Main-1.0.0'][:-5]
        self.assertIn('not complete', self.bad('install', 'Team-Main'))
        self.site.fail['/file/Team-Main-1.0.0'] = [(500, b'')]
        self.assertIn('500', self.bad('install', 'Team-Main'))
        self.assertEqual([], self.folders())
        self.assertEqual(['packages.json'], [p.name for p in self.work.rglob('*') if p.is_file() and p.parent.name != 'scratch'], 'nothing of it is left')  # scratch: RUT's own list of temporary folders

    def test_an_older_version_can_be_installed(self):
        for version in ('1.0.0', '1.1.0'):
            self.site.add('Team', 'Main', version, self.mod('Main', version))
        self.good('install', 'Team-Main')
        self.good('install', 'Team-Main-1.0.0')
        self.assertEqual([('1.0.0', '1.1.0', True)], [(r['version'], r['newest'], r['update']) for r in self.good('installed')['packages']])

    def test_the_steps_the_window_shows(self):
        self.site.add('Team', 'Main', '1.0.0', self.mod('Main'))
        steps = []
        with mock.patch.object(browser.rut_job_log, 'step', lambda text, *more: steps.append(text.split()[0])):
            self.good('install', 'Team-Main')
        self.assertEqual(['Downloading', 'Unpacking', 'Installing'], [s for s in dict.fromkeys(steps) if s in ('Downloading', 'Unpacking', 'Installing')])

    def test_the_window_follows_every_step_and_picture(self):
        self.site.add('Team', 'Main', '1.0.0', self.mod('Main'))
        self.site.files['/icon/Team-Main-1.0.0'] = png()
        said = io.StringIO()
        with contextlib.redirect_stderr(said):
            self.good('install', 'Team-Main')
            self.good('pictures', 'Team-Main')
        lines = [line.split(' ', 1) for line in said.getvalue().splitlines() if line.startswith('mods-')]
        steps = [json.loads(text) for kind, text in lines if kind == 'mods-step']
        self.assertEqual(['Downloading', 'Unpacking', 'Installing'], list(dict.fromkeys(s['what'] for s in steps)))
        shown = [json.loads(text) for kind, text in lines if kind == 'mods-picture']
        self.assertEqual(['Team-Main'], [p['package'] for p in shown])
        self.assertTrue(Path(shown[0]['picture']).is_file())

    def test_a_plugin_is_asked_for_and_loaded_once(self):
        self.site.add('Team', 'Plug', '1.0.0', [('mods/Plug/mod.vdf', VDF.format('Plug', '1')), ('own.dll', 'MZ')])
        for answer in ('release', 'install'):
            question = self.run_worker('install', 'Team-Plug', '--ask-plugins')['question']
            self.assertEqual(('--plugins', 'Team-Plug-1.0.0', 'Team'), (question['option'], question['package'], question['team']))
            self.assertEqual([], self.folders())
            self.assertEqual(1, len(list(self.work.rglob('*.zip'))), 'the download waits for the answer')
            if answer == 'release':
                self.good('release')
                self.assertEqual([], list(self.work.rglob('*.zip')))
        before = self.site.count('/file/')
        self.assertEqual(['own.dll'], self.good('install', 'Team-Plug')['installed'][0]['left_out'])
        self.assertEqual(before, self.site.count('/file/'))
        self.assertEqual([], list(self.work.rglob('*.zip')))

    def test_mods_that_came_as_files_are_listed_too(self):
        (self.game / 'mods/Mine').mkdir()
        (self.game / 'mods/Mine/mod.vdf').write_text(VDF.format('Mine', '2'))
        rows = self.good('installed', '--offline')
        self.assertEqual(([], [(None, '2', 'Mine')]), (rows['packages'], [(r['package'], r['version'], r['mods'][0]['folder']) for r in rows['others']]))

    def test_names_that_are_not_there(self):
        self.assertIn('not in the community', self.bad('install', 'Team-Main'))
        self.assertIn('is not on 127.0.0.1', self.bad('install', 'Team-Main-1.0.0'))
        self.assertIn('Not a package', self.bad('install', 'Main'))
        self.assertIn('is not there', self.bad('install', self.root / 'none.zip'))

    def test_remove_asks_when_another_package_needs_it(self):
        self.site.add('Lib', 'Base', '1.0.0', self.mod('Base'))
        self.site.add('Team', 'Main', '1.0.0', self.mod('Main'), ['Lib-Base-1.0.0'])
        self.good('install', 'Team-Main')
        self.assertIn('Team-Main needs Lib-Base', self.bad('remove', 'Lib-Base'))
        self.good('remove', 'Lib-Base', 'Team-Main')
        self.assertEqual([], self.folders())
        self.assertIn('Not installed', self.bad('remove', 'Lib-Base'))

    def test_programs_and_game_files_wait_for_a_yes(self):
        (self.game / 'r5apex.exe').write_text('game')
        self.site.add('Team', 'Over', '1.0.0', [('mods/Over/mod.vdf', VDF.format('Over', '1')), ('version.dll', 'MZ'), ('r5apex.exe', 'bad')])
        answer = self.run_worker('install', 'Team-Over')
        self.assertEqual(('--game-files', ['r5apex.exe']), (answer['question']['option'], answer['question']['lines']))
        self.assertEqual([], self.folders())
        self.assertEqual(['version.dll'], self.good('install', 'Team-Over', '--game-files')['installed'][0]['left_out'])
        self.assertFalse((self.game / 'version.dll').exists())
        import universal_replug as replug

        with mock.patch.object(replug, 'install', return_value={'transaction': 't'}) as put, mock.patch.object(replug, 'rollback'):
            self.good('install', 'Team-Over', '--game-files', '--plugins')
        self.assertEqual(['version.dll'], [p.name for p in put.call_args.args[1]])

    def test_the_folder_the_paks_were_made_for(self):
        self.site.add('Team', 'Skin', '1.0.0', [('mod.vdf', VDF.format('Skin', '1')), ('paks/Win64/a.rpak', 'x')])
        with mock.patch.object(redeploy, 'rpak_info', return_value={'streams': [{'ref': 'mods/My.Skin/paks/Win64/a.starpak'}]}), \
                mock.patch.object(redeploy, 'install', side_effect=ValueError('stop')) as put, mock.patch.object(redeploy, 'install_plan', return_value={'collisions': []}):
            self.assertEqual('Team-Skin-1.0.0 was not installed: stop', self.bad('install', 'Team-Skin'))
        self.assertEqual('My.Skin', put.call_args.kwargs['folder'])


class Archives(Case):
    def tree(self):
        folder = self.root / 'src'
        (folder / 'Tést.Mod/scripts').mkdir(parents=True)
        (folder / 'Tést.Mod/mod.vdf').write_text(VDF.format('Test.Mod', '1'))
        (folder / 'Tést.Mod/scripts/ü 日.nut').write_text('x' * 5000)
        return folder

    def test_archives_of_every_kind_from_the_pc(self):
        folder = self.tree()
        for kind in ('7z', 'tar.gz', 'tar.xz', 'zip'):
            archive = self.root / f'pa ck.{kind}'
            if kind == '7z':
                subprocess.run([rut_compressed._reader(), '-a', '-cf', archive, '-C', folder, '.'], check=True, capture_output=True)
            else:
                shutil.make_archive(self.root / 'pa ck', {'tar.gz': 'gztar', 'tar.xz': 'xztar', 'zip': 'zip'}[kind], folder)
            archive = archive.rename(self.root / f'päck 日.{kind}')
            answer = self.good('install', archive)
            self.assertEqual(['Tést.Mod'], self.folders(), kind)
            self.assertEqual(5000, (self.game / 'mods/Tést.Mod/scripts/ü 日.nut').stat().st_size)
            self.assertEqual(archive.name, answer['installed'][0]['package'])
            redeploy.uninstall(self.game, ['Test.Mod'])
        self.good('install', folder / 'Tést.Mod')
        self.assertEqual(['Tést.Mod'], self.folders())

    def test_a_downloaded_package_from_the_pc_is_known_and_says_what_it_needs(self):
        data = package('Main', '1.0.0', self.mod('Main'), ['Lib-Base-1.0.0'])
        self.assertEqual(['Lib-Base-1.0.0'], self.good('install', self.file('Team-Main-1.0.0.zip', data))['installed'][0]['missing'])
        self.assertEqual(['Team-Main'], [r['package'] for r in self.good('installed')['packages']])
        self.good('install', self.file('renamed.zip', data))
        self.assertEqual(0, self.site.count('/file/'))

    def test_archives_that_are_refused(self):
        def tar(*members):
            out = io.BytesIO()
            with tarfile.open(fileobj=out, mode='w:gz', format=tarfile.PAX_FORMAT) as t:
                for name, kind, link in members:
                    row = tarfile.TarInfo(name)
                    row.type, row.linkname, row.size = kind, link, 0 if link else 3
                    t.addfile(row, None if link else io.BytesIO(b'abc'))
            return out.getvalue()

        file = tarfile.REGTYPE
        cases = {
            'up.zip': (pack([('../out.txt', 'x')]), 'outside'), 'drive.zip': (pack([('C:/out.txt', 'x')]), 'outside'),
            'root.zip': (pack([('/out.txt', 'x')]), 'outside'), 'twice.zip': (pack([('a/mod.vdf', 'x'), ('A/MOD.vdf', 'y')]), 'exists'),
            'up.tgz': (tar(('a/../../out.txt', file, '')), 'outside'), 'root.tgz': (tar(('/out.txt', file, '')), 'outside'),
            'drive.tgz': (tar(('C:/out.txt', file, '')), 'outside'), 'stream.tgz': (tar(('a.txt:b', file, '')), 'outside'),
            'link.tgz': (tar(('a', tarfile.SYMTYPE, '../..'), ('a/out.txt', file, '')), 'link'),
            'hard.tgz': (tar(('b', file, ''), ('a', tarfile.LNKTYPE, 'b')), 'link'),
            'text.7z': (b'not an archive', 'could not be unpacked'), 'cut.tgz': (tar(('a', file, ''))[:-20], 'could not be unpacked'),
            'empty.zip': (pack([('readme.txt', 'x')]), 'no mod and no plugin')}
        for name, (data, text) in cases.items():
            with self.subTest(name):
                self.assertIn(text, self.bad('install', self.file(name, data)))
        self.assertEqual([], [p for p in self.root.rglob('out.txt')])
        self.assertEqual([], self.folders())

    def test_an_archive_bigger_than_the_free_space(self):
        folder = self.tree()
        archive = self.root / 'a.7z'
        subprocess.run([rut_compressed._reader(), '-a', '-cf', archive, '-C', folder, '.'], check=True, capture_output=True)
        with mock.patch.object(rut_archive.shutil, 'disk_usage', return_value=mock.Mock(free=4000)):
            self.assertIn('are needed to unpack', self.bad('install', archive))


class Publish(Case):
    def made(self, **more):
        mod = self.root / 'My.Mod'
        (mod / 'scripts').mkdir(parents=True, exist_ok=True)
        (mod / 'mod.vdf').write_text(VDF.format('My.Mod', '1.2'))
        (mod / 'scripts/a.nut').write_text('print')
        (mod / 'resource-package-Team-Mine.json').write_text('{}')
        args = {'output': self.root / 'out.zip', 'icon': self.file('i.png', png()), 'readme': self.file('r.txt', b'# Hi'), **more}
        return self.run_worker('build', mod, *(x for k, v in args.items() for x in ('--' + k, v)))

    def test_build_and_publish(self):
        built = self.made()
        self.assertTrue(built['ok'], built)
        self.assertEqual(('My_Mod', '1.2.0'), (built['name'], built['version']))
        with zipfile.ZipFile(built['archive']) as z:
            self.assertEqual({'manifest.json', 'icon.png', 'README.md', 'My.Mod/mod.vdf', 'My.Mod/scripts/a.nut'}, set(z.namelist()))
        self.assertIn('No publish token', self.bad('publish', built['archive'], '--team', 'Team', '--category', 'mods'))
        self.assertFalse(self.good('publish', built['archive'], '--team', 'Team', '--dry-run')['published'])
        with mock.patch.object(sys, 'stdin', io.StringIO(TOKEN + '\n')):
            self.assertEqual({'ok': True, 'saved': True}, self.good('token', 'save'))
        logged = []
        with mock.patch.object(browser.rut_job_log, 'write', lambda mark, text, **more: logged.append(text)), \
                mock.patch.object(browser.rut_job_log, 'active', return_value=True):
            answer = self.good('publish', built['archive'], '--team', 'Team', '--category', 'mods')
        self.assertEqual((True, 'https://site/p'), (answer['published'], answer['page']))
        self.assertEqual(Path(built['archive']).read_bytes(), b''.join(self.site.parts[n] for n in sorted(self.site.parts)))
        self.assertEqual({'author_name': 'Team', 'communities': ['r5reloaded'], 'community_categories': {'r5reloaded': ['mods']},
                          'has_nsfw_content': False, 'upload_uuid': self.site.upload}, self.site.form)
        self.assertNotIn(TOKEN, json.dumps(answer) + ''.join(logged))
        self.assertTrue(all('Authorization' not in h for _, path, h, _ in self.site.seen if path.startswith('/store/')), 'the file server never gets the token')
        self.good('install', built['archive'])
        self.assertEqual(['My.Mod'], self.folders())

    def test_a_mod_folder_is_published_and_comes_back_the_same(self):
        self.made(output=self.root / 'x.zip')
        mod, held = self.root / 'My.Mod', {}
        (mod / 'resource-package-Team-Mine.json').unlink()
        (mod / 'CHANGELOG.md').write_text('## 1.2.0\nNew')
        self.secrets[browser._secret(browser.load_profile(self.root / 'profile.json'))] = TOKEN
        self.assertIn('Choose a picture', self.bad('publish', mod, '--team', 'Team'))
        self.assertTrue(self.good('publish', mod, '--team', 'Team', '--category', 'mods', '--icon', self.root / 'i.png')['published'])
        self.assertEqual([], list(self.work.glob('publish-*')))
        sent = self.file('sent.zip', b''.join(self.site.parts[n] for n in sorted(self.site.parts)))
        with zipfile.ZipFile(sent) as z:
            held = {name: z.read(name) for name in z.namelist() if '/' not in name}
        self.assertEqual((b'# My.Mod\n\nAbout My.Mod\n', b'## 1.2.0\nNew'), (held['README.md'], held['CHANGELOG.md'].replace(b'\r', b'')))
        self.good('install', sent)
        tree = lambda top: {p.relative_to(top).as_posix(): p.read_bytes() for p in top.rglob('*') if p.is_file()}  # noqa: E731
        self.assertEqual(tree(mod), tree(self.game / 'mods/My.Mod'))

    def test_the_form_of_the_window(self):
        self.made(output=self.root / 'x.zip')
        mod = self.root / 'My.Mod'
        (mod / 'CHANGELOG.md').write_text('## 1.2.0\nOld')
        about = self.good('about', mod)
        self.assertEqual(('My.Mod', '1.2.0'), (about['folder'], about['version']))
        self.assertGreater(about['bytes'], 0)
        out = self.root / 'own.zip'
        for text in ('-first', 'second'):
            self.good('build', mod, '--output', out, '--replace', f'--changes={text}', '--version=1.3.0', '--icon', self.root / 'i.png')
        with zipfile.ZipFile(out) as z:
            self.assertEqual('## 1.3.0\n\nsecond\n\n## 1.2.0\nOld', z.read('CHANGELOG.md').decode().replace('\r', '').strip())

    def test_a_picture_of_any_size_is_drawn_square(self):
        seen = []

        def host(command, **more):
            args = [str(c) for c in command]
            plan = json.loads(Path(args[args.index('--canvas-layout') + 1]).read_text()) if '--canvas-layout' in args else None
            seen.append((Path(args[2]).suffix, plan))
            (out := Path(args[args.index('--out') + 1])).mkdir()
            width, height = (plan['width'], plan['height']) if plan else (1500, 750)
            (out / 'picture.png').write_bytes(png(width, height))
            (out / 'picture.atlas.json').write_text(json.dumps({'images': [{'width': width, 'height': height}]}))
            return mock.Mock(returncode=0)

        with mock.patch.object(browser.subprocess, 'run', host):
            built = self.made(icon=self.file('big.jpg', b'a photo'))
        self.assertTrue(built['ok'], built)
        self.assertEqual([('.jpg', None), ('.jpg', {'width': 1024, 'height': 1024, 'layers': [[0, .25, 1, .5, 1]]}),
                          ('.png', {'width': 512, 'height': 512, 'layers': [[0, 0, 1, 1, 1]]}), ('.png', {'width': 256, 'height': 256, 'layers': [[0, 0, 1, 1, 1]]})], seen)
        with zipfile.ZipFile(built['archive']) as z:
            self.assertEqual(png(), z.read('icon.png'))
        with mock.patch.object(browser.subprocess, 'run', return_value=mock.Mock(returncode=1, stderr='no picture', stdout='')):
            self.assertIn('no picture', ' '.join(e['message'] for e in self.made(output=self.root / 'b.zip', icon=self.root / 'big.jpg')['errors']))
        self.assertFalse((self.root / 'b.zip').exists())

    def test_a_login_is_not_sent_on_to_another_address(self):
        self.site.fail['/moved'] = [(302, b'')]
        with self.assertRaises(rut_web.Refused):
            rut_web.Client('x', TOKEN).json(self.site.url + '/moved', login=True)

    def test_what_stops_a_publish(self):
        archive = self.made()['archive']
        self.secrets[browser._secret(browser.load_profile(self.root / 'profile.json'))] = TOKEN
        self.assertIn('no category cars', self.bad('publish', archive, '--team', 'Team', '--category', 'cars'))
        self.assertIn('not a team name', self.bad('publish', archive, '--team', 'Te am'))
        self.site.result = {'id': '7', 'status': 'FINISHED', 'form_errors': {'team': ['No rights in this team']}, 'task_error': False, 'result': None}
        self.assertEqual('team: No rights in this team', self.bad('publish', archive, '--team', 'Team'))
        self.site.fail['/store/2?signature=x'] = [(500, b'')]
        self.assertIn('500', self.bad('publish', archive, '--team', 'Team'))
        self.assertEqual(1, self.site.count('/abort-upload/'))
        self.site.add('Team', 'My_Mod', '1.2.0')
        self.site.changed = 'Fri, 01 Jan 2027 02:00:00 GMT'
        self.assertIn('already published', self.bad('publish', archive, '--team', 'Team'))

    def test_check_names_every_problem(self):
        good = [('manifest.json', json.dumps({'name': 'A', 'version_number': '1.0.0', 'website_url': '', 'description': '', 'dependencies': []})), ('icon.png', png()), ('README.md', 'x')]
        self.good('check', self.file('ok.zip', pack(good)))
        bad = json.dumps({'name': 'a b', 'version_number': '1.0', 'website_url': 5, 'description': 'x' * 251, 'dependencies': ['A-B', 'A-B-1.0.0', 'A-B-1.0.1']})
        text = self.bad('check', self.file('bad.zip', pack([('manifest.json', bad), ('icon.png', png(64, 64)), ('readme.md', b'x'), ('CHANGELOG.md', b'\xef\xbb\xbfx'), ('a/../b', 'x'), ('X', '1'), ('x', '2')])))
        for part in ('name "a b"', 'version_number "1.0"', 'website_url', '251', 'A-B is not a needed package', 'A-B is needed twice', '64x64, it must be 256x256',
                     'README.md is missing. readme.md is not the same', 'byte order mark', 'a/../b is not a safe', 'X is in the package twice'):
            self.assertIn(part, text)
        self.assertIn('other data before', self.bad('check', self.file('lead.zip', b'junk' + pack(good))))
        self.assertIn('cannot be read as a .zip', self.bad('check', self.file('no.zip', b'junk')))
        self.assertEqual(1, len(self.good('check', self.file('pak.zip', pack([*good, ('m/a.rpak', 'x')])))['notices']))

    def test_build_leaves_nothing_when_it_is_refused(self):
        self.assertIn('version_number', ' '.join(self.made(version='1.x')['errors']))
        self.assertFalse((self.root / 'out.zip').exists())


class Secrets(unittest.TestCase):
    def test_the_credential_manager(self):
        name = f'RUT test {uuid.uuid4()}'
        self.assertIsNone(rut_secrets.read(name))
        try:
            rut_secrets.save(name, 'geheim ü')
            self.assertEqual('geheim ü', rut_secrets.read(name))
        finally:
            self.assertTrue(rut_secrets.forget(name))
        self.assertFalse(rut_secrets.forget(name))


if __name__ == '__main__':
    unittest.main()
