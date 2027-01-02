"""Mods from Thunderstore and from compressed archives: browse, download, install, update, remove, check, build and publish.

mods list      [--search TEXT] [--section NAME] [--category NAME ...] [--sort updated|new|downloads|likes|name] [--adult] [--deprecated] [--game DIR]
mods categories                                              (and the sections)
mods pictures  TEAM-NAME[-VERSION] [...]                     (loads what the cards show)
mods readme    TEAM-NAME[-VERSION]
mods changelog TEAM-NAME[-VERSION]                           (what changed in that version)
mods versions  TEAM-NAME                                     (every version with date, downloads and size)
mods install   TEAM-NAME[-VERSION] | ARCHIVE | FOLDER [...]  [--game DIR] [--plugins] [--game-files] [--other-mods update|keep] [--take-over FOLDER]
mods installed [--game DIR] [--offline]
mods update    [TEAM-NAME ...] [--game DIR]                  (without names: every package that has an update)
mods remove    TEAM-NAME [...] [--game DIR] [--force]
mods check     ARCHIVE [--team TEAM]
mods build     MOD-FOLDER [...] --output FILE.zip [--icon FILE] [--readme FILE] [--changelog FILE] [--name] [--version] [--description] [--website] [--needs REF]
mods publish   MOD-FOLDER [...] | ARCHIVE --team TEAM [--category SLUG] [--adult] [--dry-run]     (a folder: also what build takes)
mods token     save | state | forget                         (save reads the token from stdin)

Which site and community: profiles/service.json, settings["modBrowser"], --profile. ReDeploy installs and removes the mods and
RePlug the plugins, so every change can be undone there. What a mod came from is a small file in its own folder
(profile "record"), so an undo, an update or a removal takes it along and it is never out of date.
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)

import argparse
import collections
import fnmatch
import json
import re
import shutil
import struct
import subprocess
import time
import traceback
import urllib.parse
import zipfile
import zlib

import rut_compressed
import rut_job_log
import rut_scratch
import rut_secrets
import rut_web
import universal_mod_archives as archives
import universal_redeploy as redeploy
from universal_transactions import until_released

PROFILE_FILE = Path(__file__).resolve().parents[1] / 'profiles/service.json'
SETTINGS_KEY = 'modBrowser'
RECORD_SCHEMA = 'rut-installed-package-v1'
SORTS = {
    'updated': lambda p: p['updated'], 'new': lambda p: p['created'], 'downloads': lambda p: p['downloads'],
    'likes': lambda p: p['likes'], 'name': lambda p: p['name'].casefold()}
PNG = b'\x89PNG\r\n\x1a\n'


def load_profile(path=None):
    data = json.loads(PROFILE_FILE.read_text(encoding='utf-8-sig'))
    import universal_worker

    data = redeploy._merge(data, universal_worker.settings().get(SETTINGS_KEY))
    return redeploy._merge(data, json.loads(Path(path).read_text(encoding='utf-8-sig'))) if path else data


def _number(version):
    return tuple(map(int, version.split('.')))


def _step(what, name, total=None, done=0, unit=''):
    """The job begins this part. The log gets it, and so does the window that started the worker: 1 line of standard error."""
    rut_job_log.step(f'{what} {name}' + (f', {unit}' if unit else ''), total, done)
    print('mods-step', json.dumps({'what': what, 'name': str(name), 'done': done, 'total': total, 'unit': unit}), file=sys.stderr, flush=True)


class Progress:
    """Bytes of a transfer as whole megabytes, told only when that number changes."""

    def __init__(self, what, name, total=None):
        self.what, self.name, self.total, self.shown = what, name, total, -1

    def __call__(self, done, total=None):
        total = total or self.total
        if (now := done // 1_000_000) != self.shown:
            self.shown = now
            _step(self.what, self.name, None if total is None else max(1, -(-total // 1_000_000)), now, 'MB')


class Ref:
    """TEAM-NAME or TEAM-NAME-VERSION. Only the team can have a dash in it."""

    def __init__(self, team, name, version=None):
        self.team, self.name, self.version = team, name, version

    @classmethod
    def parse(cls, text, rules):
        found = re.fullmatch(rf'(?P<team>[a-zA-Z0-9_-]+)-(?P<name>{rules["name"]})(?:-(?P<version>{rules["version"]}))?', text)
        if not found:
            raise ValueError(f'Not a package: {text}. It is written Team-Package or Team-Package-1.2.3')
        return cls(*found.group('team', 'name', 'version'))

    @property
    def package(self):
        return f'{self.team}-{self.name}'

    def __str__(self):
        return self.package + (f'-{self.version}' if self.version else '')


class Service:
    """1 community of a site."""

    def __init__(self, profile, token=None):
        self.profile, self.rules = profile, profile['package']
        self.site, self.community = profile['service'].rstrip('/'), profile['community']
        self.web = rut_web.Client(profile['agent'], token)
        self.folder = rut_paths.WORKSPACE / 'cache' / 'mods' / re.sub(r'[^\w.-]', '_', urllib.parse.urlsplit(self.site).netloc)
        self.waiting = self.folder / 'waiting'  # downloads of an install that asked something; the answer starts it again
        self._index = None

    def release(self):
        """Delete the downloads an install left behind for the answer to its question."""
        shutil.rmtree(self.waiting, ignore_errors=True)

    def url(self, route, **names):
        return self.site + self.profile['routes'][route].format(**{key: urllib.parse.quote(str(value), safe='') for key, value in {'community': self.community, **names}.items()})

    def ref(self, text):
        return Ref.parse(text, self.rules)

    # -------------------------------------------------------- find

    def packages(self, offline=False):
        """Every package of the community. The list on disk is only loaded again when it changed on the site."""
        if self._index is not None:
            return self._index
        file = self.folder / re.sub(r'[^\w.-]', '_', self.community) / 'packages.json'
        try:
            saved = json.loads(file.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            saved = None
        if not offline:
            answer = self.web.newer(self.url('packages'), saved and saved['changed'])
            if answer:
                saved = {'changed': answer[1], 'packages': json.loads(answer[0])}
                file.parent.mkdir(parents=True, exist_ok=True)
                with rut_scratch.TemporaryDirectory(prefix='list-', dir=file.parent) as work:
                    (new := Path(work) / 'packages.json').write_text(json.dumps(saved), encoding='utf-8')
                    rut_scratch.replace(new, file)
        self._index = {}
        for row in (saved or {}).get('packages', ()):
            versions = sorted((v for v in row['versions'] if v.get('is_active', True)), key=lambda v: _number(v['version_number']), reverse=True)
            if versions:
                self._index[row['full_name'].casefold()] = {**row, 'versions': versions}
        return self._index

    def card(self, row):
        """What a card of the package shows. picture is the file on this PC, None until pictures() loaded it."""
        newest = row['versions'][0]
        picture = self.picture_file(newest['full_name'])
        return {'package': row['full_name'], 'name': row['name'].replace('_', ' '), 'team': row['owner'], 'version': newest['version_number'],
                'description': newest['description'], 'picture': str(picture) if picture.is_file() else None, 'page': row['package_url'],
                'categories': row['categories'], 'downloads': sum(v['downloads'] for v in row['versions']), 'likes': row['rating_score'],
                'pinned': row['is_pinned'], 'deprecated': row['is_deprecated'], 'adult': row['has_nsfw_content'], 'bytes': newest['file_size'],
                'created': row['date_created'], 'updated': row['date_updated'], 'needs': newest['dependencies'],
                'versions': [v['version_number'] for v in row['versions']]}

    def search(self, text='', categories=(), sort='updated', adult=False, deprecated=False, section=None):
        """(cards, counts): the cards that have all words, 1 of the categories and the section, pinned ones first.
        counts: how many mods each section and category has, whatever is searched."""
        words, rows = text.casefold().split(), []
        counts = {'all': 0, 'sections': {s['name']: 0 for s in self.profile['sections']}, 'categories': collections.Counter()}
        wanted = {c.casefold() for c in categories}
        rule = next((s for s in self.profile['sections'] if s['name'].casefold() == section.casefold()), None) if section else {}
        if rule is None:
            raise ValueError(f'There is no section {section}. There is: ' + ', '.join(s['name'] for s in self.profile['sections']))

        def fits(rule, has):
            return {c.casefold() for c in rule.get('with', ())} <= has and not has & {c.casefold() for c in rule.get('without', ())}
        for row in self.packages().values():
            newest = row['versions'][0]
            if (row['is_deprecated'] and not deprecated) or (row['has_nsfw_content'] and not adult):
                continue
            has = {c.casefold() for c in row['categories']}
            counts['all'] += 1
            counts['categories'].update(row['categories'])
            sections = [s['name'] for s in self.profile['sections'] if fits(s, has)]
            for name in sections:
                counts['sections'][name] += 1
            if (wanted and not wanted & has) or not fits(rule, has):
                continue
            where = ' '.join((row['name'].replace('_', ' '), row['name'], row['owner'], newest['description'])).casefold()
            if all(word in where for word in words):
                rows.append({**self.card(row), 'sections': sections, 'find': where})
        rows.sort(key=SORTS[sort], reverse=sort != 'name')
        return sorted(rows, key=lambda p: not p['pinned']), counts

    def picture_file(self, full_name):
        return self.folder / 'pictures' / f'{self.ref(full_name)}.png'

    def keep_picture(self, full_name, source):
        """Put a picture with the packages' pictures. Gives what is wrong with it, None when it is there now."""
        file = self.picture_file(full_name)
        if problem := _icon_problem(file.name, source.read_bytes(), self.rules):
            return problem
        if file.is_file() and file.read_bytes() == source.read_bytes():
            return None  # the window shows this file: writing it again makes it load again, and fail while it is replaced
        file.parent.mkdir(parents=True, exist_ok=True)
        with rut_scratch.TemporaryDirectory(prefix='picture-', dir=file.parent) as work:
            rut_scratch.replace(shutil.copyfile(source, Path(work) / file.name), file)
        return None

    def pictures(self, refs):
        """The pictures of these packages, loaded once for each version. A picture that fails leaves the others alone."""
        out = []
        for ref in refs:
            row = self.version(ref)
            file, problem = self.picture_file(row['full_name']), None
            if not file.is_file():
                try:
                    with rut_scratch.TemporaryDirectory(prefix='picture-', dir=rut_paths.WORKSPACE) as work:
                        self.web.download(row['icon'], new := Path(work) / 'new', None)
                        problem = self.keep_picture(row['full_name'], new)
                except (OSError, ValueError, rut_web.Refused) as exc:
                    problem = str(exc)
            out.append({'package': ref.package, 'picture': None if problem else str(file), 'problem': problem})
            print('mods-picture', json.dumps(out[-1]), file=sys.stderr, flush=True)  # each one shows as soon as it is there
        return out

    def categories(self):
        rows, url = [], self.url('categories')
        while url:
            answer = self.web.json(url)
            rows += answer['results']
            url = (answer.get('pagination') or {}).get('next_link')
        return [{'name': r['name'], 'slug': r['slug']} for r in rows]

    def version(self, ref):
        """The site's row of this version, the newest when ref has none. Also finds packages of other communities."""
        row = self.packages().get(ref.package.casefold())
        if row and not ref.version:
            return row['versions'][0]
        found = next((v for v in row['versions'] if v['version_number'] == ref.version), None) if row else None
        if found:
            return found
        if not ref.version:
            raise ValueError(f'{ref} is not in the community {self.community}')
        try:
            return self.web.json(self.url('version', team=ref.team, name=ref.name, version=ref.version))
        except rut_web.Refused as exc:
            raise ValueError(f'{ref} is not on {urllib.parse.urlsplit(self.site).hostname}') if exc.code == 404 else exc from exc

    def readme(self, ref):
        ref = self.ref(self.version(ref)['full_name'])
        return self.web.json(self.url('readme', team=ref.team, name=ref.name, version=ref.version)).get('markdown') or ''

    def changelog(self, ref):
        """What changed in a version. The site is asked once: a published version never changes.

        text: the whole changelog, None when the version has none. changes: the part about this version, the whole text when
        no heading names the version."""
        if not ref.version:
            ref = self.ref(self.version(ref)['full_name'])
        file = self.folder / 'changelogs' / f'{ref}.json'
        try:
            text = json.loads(file.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            try:
                text = self.web.json(self.url('changelog', team=ref.team, name=ref.name, version=ref.version)).get('markdown') or None
            except rut_web.Refused as exc:
                if exc.code != 404:
                    raise
                self.version(ref)  # a version that is not there is an error, one without a changelog is not
                text = None
            file.parent.mkdir(parents=True, exist_ok=True)
            with rut_scratch.TemporaryDirectory(prefix='changelog-', dir=file.parent) as work:
                (new := Path(work) / file.name).write_text(json.dumps(text), encoding='utf-8')
                rut_scratch.replace(new, file)
        return {'version': ref.version, 'text': text, 'changes': text and (_changes(text, ref.version) or text)}

    def versions(self, ref):
        """Every version of a package, newest first."""
        row = self.packages().get(ref.package.casefold())
        if not row:
            raise ValueError(f'{ref.package} is not in the community {self.community}')
        return [{'version': v['version_number'], 'created': v['date_created'], 'downloads': v['downloads'], 'bytes': v['file_size'],
                 'needs': v['dependencies']} for v in row['versions']]

    def order(self, refs, have=None):
        """The versions to install for refs and everything they need, needed ones first.

        have: installed versions by package. A needed package stays when it is new enough. A package that is asked for twice comes in
        the highest version asked for."""
        have, want, rows, waiting = have or {}, {}, {}, []
        for ref in refs:
            waiting.append((self.ref(self.version(ref)['full_name']), True))
        while waiting:
            ref, asked = waiting.pop(0)
            key = ref.package.casefold()
            if not asked and key in have and _number(have[key]) >= _number(ref.version):
                continue
            if key in want and _number(want[key].version) >= _number(ref.version):
                continue
            want[key], rows[key] = ref, self.version(ref)
            waiting += [(self.ref(text), False) for text in rows[key]['dependencies']]
        out, seen = [], set()

        def add(key):
            if key in seen or key not in want:
                return
            seen.add(key)  # before what it needs: 2 packages can need each other
            for text in rows[key]['dependencies']:
                add(self.ref(text).package.casefold())
            out.append((want[key], rows[key]))

        for key in list(want):
            add(key)
        needed, waiting = set(), [ref.package.casefold() for ref in refs]
        while waiting:  # what only a replaced lower version needed is left out
            key = waiting.pop()
            if key in want and key not in needed:
                needed.add(key)
                waiting += [self.ref(text).package.casefold() for text in rows[key]['dependencies']]
        return [(ref, row) for ref, row in out if ref.package.casefold() in needed]

    # -------------------------------------------------------- download

    def download(self, ref, row, folder):
        """The archive of this version, in a folder of the caller."""
        size, file = row.get('file_size'), Path(folder) / f'{ref}.zip'
        if (kept := self.waiting / file.name).is_file():
            rut_scratch.replace(kept, file)
            return file
        with rut_job_log.item('download', str(ref)) as item:
            done = self.web.download(self.url('download', team=ref.team, name=ref.name, version=ref.version), file, Progress('Downloading', ref.name, size))
            if (size is not None and done != size) or not zipfile.is_zipfile(file):
                raise ValueError(f'The download of {ref} is not complete or not a package')
            item.note(f'{done} bytes')
        return file

    # -------------------------------------------------------- publish

    def publish(self, archive, team, categories=(), adult=False, dry_run=False):
        archive = Path(archive)
        found = check(archive, self.rules, team, self.profile['notices'])
        known = {c['slug'] for c in self.categories()}
        found['errors'] += [f'The community has no category {name}. It has: ' + ', '.join(sorted(known)) for name in categories if name not in known]
        out = {**found, 'ok': not found['errors'], 'community': self.community, 'team': team, 'categories': list(categories), 'published': False}
        if not out['ok']:
            return out
        ref = Ref(team, found['name'], found['version'])
        row = self.packages().get(ref.package.casefold())
        if row and ref.version in {v['version_number'] for v in row['versions']}:
            return {**out, 'ok': False, 'errors': [f'{ref} is already published. A published version cannot change: give this one a higher version number']}
        if row and _number(ref.version) < _number(row['versions'][0]['version_number']):
            out['notices'].append(f'The site shows {row["versions"][0]["version_number"]} as the newest version, not {ref.version}.')
        if dry_run:
            return out
        with rut_job_log.item('publish', str(ref)):
            size = archive.stat().st_size
            begun = self.web.json(self.url('upload_begin'), {'filename': archive.name, 'file_size_bytes': size}, login=True)
            upload = begun['user_media']['uuid']
            try:
                parts, progress = [], Progress('Uploading', ref.name, size)
                with archive.open('rb') as file:
                    for part in sorted(begun['upload_urls'], key=lambda p: p['part_number']):
                        tag = self.web.upload(part['url'], file, part['offset'], part['length'], progress)
                        if not tag:
                            raise ValueError('The file server did not confirm a part of the upload')
                        parts.append({'ETag': tag, 'PartNumber': part['part_number']})
                self.web.json(self.url('upload_finish', upload=upload), {'parts': parts}, login=True)
            except BaseException:
                try:
                    self.web.json(self.url('upload_abort', upload=upload), {}, login=True)
                except (OSError, ValueError) as exc:
                    rut_job_log.warn(f'The unfinished upload stays on the site until it runs out: {exc}')
                raise
            _step('Checking', ref.name)
            state = self.web.json(self.url('submit'), {
                'author_name': team, 'communities': [self.community], 'community_categories': {self.community: list(categories)},
                'has_nsfw_content': adult, 'upload_uuid': upload}, login=True)
            while state['status'] != 'FINISHED':
                time.sleep(self.profile['submit_look_seconds'])
                state = self.web.json(self.url('submitted', id=state['id']), login=True)
            if state.get('form_errors') or state.get('task_error') or not state.get('result'):
                return {**out, 'ok': False, 'errors': [rut_web._plain(state.get('form_errors') or 'The site could not process the package. Try again later')]}
        pages = {c['community']['identifier']: c['url'] for c in state['result']['available_communities']}
        return {**out, 'published': True, 'page': pages.get(self.community)}


def _changes(text, version):
    """The part of a changelog under the heading of this version, None when no heading names it."""
    def number(found):
        return tuple(([int(n) for n in found.split('.')] + [0, 0])[:max(3, found.count('.') + 1)])

    out, level, fenced = None, 0, False
    for line in text.splitlines():
        if line.lstrip().startswith(('```', '~~~')):
            fenced = not fenced
        heading = None if fenced else re.match(r' {0,3}(#{1,6})\s+(.*)', line)
        named = re.match(r'[\W_]*(?:version|release|update|v)?[\W_]*(\d+(?:\.\d+)+)', heading[2], re.I) if heading else \
            None if fenced else re.fullmatch(r'[\W_]*(?:version\s+|v)?(\d+(?:\.\d+)+)[\W_]*', line, re.I)  # **1.2.0** on a line of its own
        if named:
            if number(named[1]) == number(version):
                out, level = [] if out is None else out, len(heading[1]) if heading else 7
                continue
            level = 0
        elif heading and len(heading[1]) <= level:
            level = 0
        if level:
            out.append(line)
    return None if out is None else '\n'.join(out).strip()


# ---------------------------------------------------------------- packages on disk


def _manifest(data):
    value = json.loads(data.decode('utf-8'))
    if not isinstance(value, dict):
        raise ValueError('it is not a JSON object')
    return value


def _text_problem(name, data, rules):
    if data.startswith(b'\xef\xbb\xbf'):
        return f'{name} starts with a byte order mark. Save it as UTF-8 without BOM'
    try:
        text = data.decode('utf-8')
    except UnicodeDecodeError:
        return f'{name} is not UTF-8 text'
    return f'{name} has {len(text)} characters, {rules["text_characters"]} is the most' if len(text) > rules['text_characters'] else None


def _icon_problem(name, data, rules):
    if data[:8] != PNG or data[12:16] != b'IHDR' or len(data) < 24:
        return f'{name} is not a PNG picture'
    size = list(struct.unpack('>II', data[16:24]))
    if size != rules['icon_size']:
        return f'{name} is {size[0]}x{size[1]}, it must be {rules["icon_size"][0]}x{rules["icon_size"][1]}'
    return f'{name} is bigger than {rules["icon_bytes"]} bytes' if len(data) > rules['icon_bytes'] else None


def _manifest_problems(data, rules, team=None):
    out = []

    def text(key, longest, pattern=None):
        value = data.get(key)
        if not isinstance(value, str):
            out.append(f'{rules["manifest"]} needs {key} as text')
        elif len(value) > longest or (pattern and not re.fullmatch(pattern, value, re.ASCII)):
            out.append(f'{rules["manifest"]}: {key} "{value}" is not allowed. ' + {
                'name': f'Use letters, digits and _, up to {longest}', 'version_number': 'Write it as 1.2.3',
                'description': f'It can have {longest} characters, it has {len(value)}'}[key])

    text('name', rules['name_characters'], rules['name'])
    text('version_number', rules['name_characters'], rules['version'])
    text('description', rules['description_characters'])
    site = data.get('website_url')
    if not isinstance(site, str) or (site and urllib.parse.urlsplit(site).scheme not in ('http', 'https')):
        out.append(f'{rules["manifest"]} needs website_url. It can be empty or a web address')
    needs, seen = data.get('dependencies'), set()
    if not isinstance(needs, list) or len(needs) > rules['dependencies']:
        return [*out, f'{rules["manifest"]} needs dependencies, a list with up to {rules["dependencies"]} packages']
    for need in needs:
        try:
            ref = Ref.parse(str(need), rules)
        except ValueError:
            ref = None
        if not ref or not ref.version:
            out.append(f'{need} is not a needed package with version. It is written Team-Package-1.2.3')
        elif ref.package.casefold() in seen:
            out.append(f'{ref.package} is needed twice')
        elif team and ref.package.casefold() == f'{team}-{data.get("name")}'.casefold():
            out.append('The package needs itself')
        else:
            seen.add(ref.package.casefold())
    return out


def check(archive, rules, team=None, notices=()):
    """What the site would refuse, and what the user should know, before anything is uploaded."""
    archive, errors = Path(archive), []
    out = {'archive': str(archive), 'name': None, 'version': None, 'files': 0, 'bytes': archive.stat().st_size, 'errors': errors, 'notices': []}
    if team is not None and not re.fullmatch(rules['team'], team):
        errors.append(f'{team} is not a team name')
    try:
        with zipfile.ZipFile(archive) as z:
            rows = z.infolist()
            names = [r.filename for r in rows]
            out['files'] = sum(not r.is_dir() for r in rows)
            folded = [n.casefold() for n in names]
            errors += [f'{n} is in the package twice' for n in sorted({n for n in names if folded.count(n.casefold()) > 1})] if len(set(folded)) != len(folded) else []
            errors += [f'{n} is not a safe file name' for n in names if n.startswith(('/', '\\')) or ':' in n or {'..', '.', ''} & set(re.split(r'[\\/]', n.rstrip('/')))]
            if (bad := z.testzip()) is not None:
                errors.append(f'{bad} is damaged')
            with archive.open('rb') as file:
                start = file.read(4)
            if rows and start != b'PK\x03\x04':
                errors.append('There is other data before the start of the zip')
            for key, needed in (('manifest', True), ('icon', True), ('readme', True), ('changelog', False)):
                name = rules[key]
                if name not in names:
                    if needed:
                        near = next((n for n in names if n.casefold() == name.casefold() or n.casefold().endswith('/' + name.casefold())), None)
                        errors.append(f'{name} is missing' + (f'. {near} is not the same: it must be at the top of the package with exactly this name' if near else ''))
                    continue
                data = z.read(name)
                if key == 'manifest':
                    try:
                        manifest = _manifest(data)
                    except ValueError as exc:
                        errors.append(f'{name} cannot be read: {exc}')
                        continue
                    errors += _manifest_problems(manifest, rules, team)
                    out.update(name=manifest.get('name'), version=manifest.get('version_number'), description=manifest.get('description'), needs=manifest.get('dependencies'))
                elif problem := (_icon_problem if key == 'icon' else _text_problem)(name, data, rules):
                    errors.append(problem)
    except (zipfile.BadZipFile, zlib.error, EOFError, RuntimeError) as exc:
        errors.append(f'{archive.name} cannot be read as a .zip: {exc}')
        names = []
    out['notices'] = [n['text'] for n in notices if any(fnmatch.fnmatch(name.casefold(), pattern) for name in names for pattern in n['files'])]
    return out


def _square(picture, side, work):
    """A picture as a PNG of side by side pixels, with all of it in view. ReDesign's sheet maker reads and draws it."""
    source = Path(work) / ('picture' + Path(picture).suffix)
    shutil.copyfile(picture, source)

    def draw(step, width, height, layout=None):
        out, more = Path(work) / f'step{step}', []
        if layout:
            (plan := Path(work) / f'step{step}.json').write_text(json.dumps({'width': width, 'height': height, 'layers': [layout]}), encoding='utf-8')
            more = ['--canvas-layout', plan, '--width', str(width), '--height', str(height)]
        run = subprocess.run([rut_paths.HOST, 'atlas', source, '--out', out, '--name', 'picture', '--mode', 'ui', '--padding', '0', '--extrusion', '0', '--max-size', '16384', *more],
                             capture_output=True, text=True, encoding='utf-8', errors='replace', creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if run.returncode:
            raise ValueError(f'The picture {Path(picture).name} cannot be used: ' + ((run.stderr or run.stdout).strip() or f'error {run.returncode}'))
        return out / 'picture.png', json.loads((out / 'picture.atlas.json').read_text(encoding='utf-8'))['images'][0]

    _, size = draw(0, None, None)
    longest = max(size['width'], size['height'])
    wide, high = size['width'] / longest, size['height'] / longest
    now, layout = side, [(1 - wide) / 2, (1 - high) / 2, wide, high, 1]
    while now * 2 <= longest:
        now *= 2
    step = 1
    while True:  # half the size each time: every pixel of the picture counts
        source, _ = draw(step, now, now, layout)
        if now == side:
            return source
        now, step, layout = now // 2, step + 1, [0, 0, 1, 1, 1]


def _fields(mod):
    if not (mod / redeploy.SETTINGS_FILE).is_file():
        raise ValueError(f'{mod} is not a mod folder: it has no {redeploy.SETTINGS_FILE}')
    return redeploy._settings(mod)[0]


def _name(text):
    return re.sub(r'[^a-zA-Z0-9_]+', '_', text).strip('_')


def _version(fields):
    digits = re.findall(r'\d+', fields.get('version', ''))[:3]  # a mod may count 1.2, a package needs 3 numbers
    return '.'.join((digits + ['0'] * 3)[:3]) if digits else ''


def about(profile, mod):
    """What a package of this mod folder would say, for the form of the window."""
    mod, rules = Path(mod).resolve(), profile['package']
    fields, files = _fields(mod), [p for p in redeploy._tree(mod)]
    icon = mod / rules['icon']
    return {'ok': True, 'mod': str(mod), 'folder': mod.name, 'name': fields.get('name', '') or mod.name, 'version': _version(fields), 'description': fields.get('description', ''),
            'icon': str(icon) if icon.is_file() else None, 'bytes': sum(p.stat().st_size for p in files)}


def build(profile, sources, output, *, icon=None, readme=None, name=None, version=None, description=None, website='', changelog=None, changes=None, needs=(), replace=False):
    """A package from mod folders. What is not given comes from the first mod: its settings and the files about it in its folder.
    changes: what is new in this version, written above the changelog."""
    rules, output, sources = profile['package'], Path(output), [Path(s).resolve() for s in sources]
    if output.exists() and not replace:
        raise ValueError(f'{output} is already there')
    for source in reversed(sources):
        fields = _fields(source)
    version = _version(fields) if version is None else version
    manifest = {
        'name': _name(name or fields.get('name', '')), 'version_number': version,
        'website_url': website, 'description': fields.get('description', '') if description is None else description, 'dependencies': list(needs)}
    files = [(source.name + '/' + p.relative_to(source).as_posix(), p) for source in sources for p in redeploy._tree(source) if not (p.parent == source and p.match(_records(profile)))]
    given = {key: Path(value) if value else sources[0] / rules[key] for key, value in (('icon', icon), ('readme', readme), ('changelog', changelog))}
    if not given['icon'].is_file():
        raise ValueError('Choose a picture first')
    texts = {rules[key]: given[key].read_bytes().removeprefix(b'\xef\xbb\xbf') for key in ('readme', 'changelog') if given[key].is_file() or (readme if key == 'readme' else changelog)}
    if changes:
        old = texts.get(rules['changelog'], b'').decode('utf-8')
        texts[rules['changelog']] = f'## {version}\n\n{changes.strip()}\n'.encode() + (f'\n{old}'.encode() if old else b'')
    texts.setdefault(rules['readme'], f'# {fields.get("name") or manifest["name"]}\n\n{manifest["description"]}\n'.encode())
    output.parent.mkdir(parents=True, exist_ok=True)
    with rut_scratch.TemporaryDirectory(prefix='package-', dir=output.parent) as work:
        new, picture = Path(work) / output.name, given['icon']
        if _icon_problem(picture.name, picture.read_bytes(), rules):
            (drawn := Path(work) / 'picture').mkdir()
            picture = _square(picture, rules['icon_size'][0], drawn)
        files.append((rules['icon'], picture))
        _step('Compressing', manifest['name'], len(files), unit='files')
        with zipfile.ZipFile(new, 'x', zipfile.ZIP_DEFLATED) as z:
            z.writestr(rules['manifest'], json.dumps(manifest, indent=4, ensure_ascii=False))
            for inside, data in texts.items():
                z.writestr(inside, data)
            for inside, path in files:
                with rut_job_log.item('file', inside, counted=True):
                    z.write(path, inside)
        out = check(new, rules, notices=profile['notices'])
        if not out['errors']:
            (rut_scratch.replace if replace else rut_scratch.publish)(new, output)
    return {**out, 'ok': not out['errors'], 'archive': str(output) if not out['errors'] else None}


# ---------------------------------------------------------------- install


def _record(folder, profile):
    try:
        data = json.loads(next(Path(folder).glob(_records(profile))).read_text(encoding='utf-8'))
        return data if data['schema'] == RECORD_SCHEMA and data['package'] and _number(data['version']) else None
    except (OSError, ValueError, KeyError, TypeError, StopIteration):
        return None


def _records(profile):
    # The name of the package is in the file name: the game and ReDeploy see all mods as 1 folder, where the same name twice is a conflict.
    return profile['record'].format(package='*')


def installed(game, profile):
    """The installed packages: {package, version, needs, mods}, from the records in the mod folders."""
    out = {}
    for mod in redeploy.scan(game)['mods']:
        if row := _record(mod['path'], profile):
            package = out.setdefault(row['package'].casefold(), {**{k: row.get(k) for k in ('package', 'version', 'service', 'community', 'needs')}, 'mods': []})
            package['mods'].append({'folder': mod['folder'], 'id': mod['id'], 'name': mod['name'], 'state': mod['load_state']})
    return out


def _package_of(root, archive, service, ref):
    """(ref, needed packages) of an unpacked package. A file the user has counts as the package its name and manifest agree on."""
    try:
        manifest = _manifest((root / service.rules['manifest']).read_bytes())
        needs = [str(n) for n in manifest.get('dependencies') or ()]
    except (OSError, ValueError):
        return ref, []
    if not ref:
        try:
            named = service.ref(archive.stem)
            if (named.name, named.version) == (manifest.get('name'), manifest.get('version_number')):
                ref = named
        except ValueError:
            pass
    return ref, needs


class Question(ValueError):
    """An install that waits for the user's word. value: what the window asks."""

    def __init__(self, text, value):
        super().__init__(text)
        self.value = value


def _own_folder(mod):
    """The folder name the paks of a mod were made for, or None. They read their streamed data by the path in the game."""
    named = {parts[1] for pak in mod.rglob('*.rpak') for row in redeploy.rpak_info(pak).get('streams', ())
             if len(parts := row['ref'].split('/')) > 2 and parts[0].casefold() == redeploy.MODS_DIR.casefold()}
    return named.pop() if len(named) == 1 else None


def _install_one(game, service, source, ref, options, plugins_too, game_files, ask_plugins=False):
    """Install all mods, and with plugins_too the plugins, of 1 archive or folder. Gives its answer; done has what can be undone."""
    import universal_replug as replug

    source, done = Path(source), []
    row = {'package': str(ref) if ref else source.name, 'mods': [], 'plugins': [], 'left_out': [], 'missing': [], 'warnings': [], 'conflicts': []}
    with rut_scratch.TemporaryDirectory(prefix='archive-', dir=rut_paths.WORKSPACE) as work:
        try:
            top = source
            if source.is_file():
                top = Path(work) / ((ref.package if ref else source.stem).strip(' .') or 'mod')
                _step('Unpacking', ref.name if ref else source.name)
                rut_compressed.extract(source, top)
            _step('Installing', ref.name if ref else source.name)
            ref, needs = _package_of(top, source, service, ref)
            row['package'] = str(ref) if ref else source.name
            found = redeploy._mod_sources(top)
            if source.is_file() and ref:  # files about the package are not files of the game
                if (icon := top / service.rules['icon']).is_file() and (problem := service.keep_picture(str(ref), icon)):
                    row['warnings'].append({'message': problem})
                for key in ('manifest', 'icon', 'readme', 'changelog'):
                    (top / service.rules[key]).unlink(missing_ok=True)
            plugins = archives.plugin_files(top, [p.parent for p in top.rglob(redeploy.SETTINGS_FILE)])
            if not found and not plugins and not needs:
                raise ValueError(f'{source.name} has no mod and no plugin in it. A mod has a {redeploy.SETTINGS_FILE}, a plugin is a .dll file')
            if plugins and ask_plugins and not plugins_too:
                raise Question(f'{row["package"]} has a plugin in it', {
                    'option': '--plugins', 'package': row['package'], 'team': ref.team if ref else None, 'lines': [p.name for p in plugins],
                    'head': 'This mod has a plugin in it', 'ask': 'A plugin is a program that runs inside the game. Install it only when you trust ' + (f'{ref.team}.' if ref else 'where it is from.')})
            have, before = installed(game, service.profile), set()
            if ref:
                before = {m['id'] for m in have.get(ref.package.casefold(), {}).get('mods', ())}
                if source.is_file():
                    data = {'schema': RECORD_SCHEMA, 'package': ref.package, 'version': ref.version, 'service': service.site, 'community': service.community, 'needs': needs}
                    for settings in top.rglob(redeploy.SETTINGS_FILE):
                        (settings.parent / service.profile['record'].format(package=ref.package)).write_text(json.dumps(data, indent=2), encoding='utf-8')
            if plugins and plugins_too:
                with until_released():  # until the package is in
                    answer = replug.install(game, plugins)
                done.append((replug.rollback, replug.HISTORY, answer['transaction']))
                row['plugins'] = [p.name for p in plugins]
            else:
                row['left_out'] = [p.name for p in plugins]
            if source.is_file():
                for path in plugins:  # a mod folder of the game never takes a program along unseen
                    path.unlink()
            for mod in found:
                more = {'folder': _own_folder(mod) or redeploy._installed_folder(game, mod)} if (mod / redeploy.SETTINGS_FILE).is_file() else {}
                over = [c['path'] for c in redeploy.install_plan(game, mod, replace=True, take_over=options.get('take_over') or (), **more)['collisions']
                        if c['kind'] == 'file' and not c['blocking']]
                if over and not game_files:
                    raise Question(f'{row["package"]} replaces files of the game: ' + ', '.join(over), {
                        'option': '--game-files', 'lines': over, 'head': f'{row["package"]} replaces these files of the game:',
                        'ask': 'Replace them?' + UNDO * redeploy.keeps_backups()})
                with until_released():
                    answer = redeploy.install(game, mod, replace=True, enable='keep', **more, **options)
                if not answer['ok']:
                    raise ValueError('. '.join(e['message'] for e in answer['errors']))
                done.append((redeploy.rollback, redeploy.BACKUPS, answer['transaction']))
                row['mods'] += [{'id': m['id'], 'folder': m['folder'], 'state': m['load_state']} for m in answer['mods']]
                row['warnings'] += answer['warnings']
                row['conflicts'] += answer['conflicts']
            gone = before - {m['id'] for m in row['mods']}
            if gone:  # mods the new version of the package no longer has
                with until_released():
                    done.append((redeploy.rollback, redeploy.BACKUPS, redeploy.uninstall(game, sorted(gone))['transaction']))
            if row['mods']:
                have = installed(game, service.profile)
            row['missing'] = [n for n in needs if not _have(have, n, service)]
        except BaseException as error:
            if left := undo(game, done):
                raise RuntimeError('. '.join([str(error), *left])) from error
            raise
    return row, done


def _have(have, text, service):
    try:
        ref = service.ref(text)
    except ValueError:
        return False
    row = have.get(ref.package.casefold())
    return bool(row and ref.version and _number(row['version']) >= _number(ref.version))


def undo(game, done):
    """Undo these changes, the last one first. Gives the causes of those that stay."""
    left = []
    for back, _, transaction in reversed(done):
        try:
            back(game, transaction)
        except (ValueError, OSError, RuntimeError) as error:
            left.append(f'The change {transaction} could not be undone: {error}')
    return left


def _cause(error):
    """What went wrong, for the answer. A kind of error that is not expected here also goes into the log with its place."""
    if not isinstance(error, (ValueError, OSError, RuntimeError)):
        traceback.print_exception(error)
    return str(error) or type(error).__name__


def install(game, service, wanted, *, plugins=False, game_files=False, ask_plugins=False, **options):
    """Install packages of the site with everything they need, and archives or folders of the user. Each is in as a whole or not at all.
    One that fails stops only those that need it; errors and not_installed name them. A question puts everything back until it is answered."""
    local, refs = [], []
    for text in wanted:
        path = Path(text)
        if path.exists():
            local.append((path.resolve(), None))
        elif re.search(r'[\\/]', text):
            raise ValueError(f'{text} is not there')
        else:
            refs.append(service.ref(text))
    have = {key: row['version'] for key, row in installed(game, service.profile).items()}
    order = service.order(refs, have) if refs else []
    if refs:
        redeploy._game_closed(game)  # known before a long download
    key_of = lambda ref: ref.package.casefold()  # noqa: E731
    there = lambda ref: key_of(ref) in have and _number(have[key_of(ref)]) >= _number(ref.version)  # noqa: E731
    needs = {key_of(ref): {key_of(need) for need in map(service.ref, row['dependencies']) if not there(need)} for ref, row in order}
    names = {key_of(ref): str(ref) for ref, _ in order}
    rows, steps, lost = {}, {}, {}  # lost: {package or file: why it is not installed}

    def failed(key, name, error):
        lost[key] = (name, _cause(error))
        print(f'Warning: {name} was not installed: {lost[key][1]}', file=sys.stderr, flush=True)
        while hit := next(((k, n) for k in names if k not in lost for n in needs[k] if n in lost), None):
            other, need = hit
            lost[other] = (names[other], f'it needs {names[need]}')
            rows.pop(other, None)  # 2 packages can need each other, so this one can be in already
            if left := undo(game, steps.pop(other, [])):
                lost[other] = (names[other], '. '.join([lost[other][1], *left]))
            print(f'Warning: {names[other]} was not installed: {lost[other][1]}', file=sys.stderr, flush=True)

    def undo_all():
        for text in undo(game, [step for done in steps.values() for step in done]):
            print('Warning: ' + text, file=sys.stderr, flush=True)
        steps.clear()

    def put(group, due):
        """Install these, then merge the scripts of all once. When that fails, each goes in by itself, so only the one that stops it stays out."""
        inside = []
        for source, ref in group:
            key, name = key_of(ref) if ref else str(source), str(ref or source.name)
            if key in lost:
                continue
            try:
                with rut_job_log.item('install', name):
                    rows[key], steps[key] = _install_one(game, service, source, ref, options, plugins, game_files, ask_plugins)
                inside.append((key, name, source, ref))
            except Exception as error:
                if isinstance(getattr(error, 'value', None), dict):
                    raise
                failed(key, name, error)
        try:
            value = due.settle()
        except (ValueError, OSError, RuntimeError) as error:
            inside = [row for row in inside if row[0] in rows]
            left = [text for key, *_ in reversed(inside) for text in undo(game, steps.pop(key, []))]
            for key, *_ in inside:
                rows.pop(key)
            if len(inside) < 2 or left:
                for key, name, *_ in inside:
                    failed(key, name, ValueError('. '.join([str(error), *left])))
                if not inside:
                    raise
                return
            for _, _, source, ref in inside:
                put([(source, ref)], due)
            return
        if inside and (last := rows.get(inside[-1][0])):
            last['warnings'] += value['warnings']

    with rut_scratch.TemporaryDirectory(prefix='download-', dir=rut_paths.WORKSPACE) as work:
        jobs = []  # all are there before the first one goes in
        for ref, row in order:
            if key_of(ref) not in lost:
                try:
                    jobs.append((service.download(ref, row, work), ref))
                except Exception as error:
                    failed(key_of(ref), str(ref), error)
        loaded = list(jobs)
        try:
            with redeploy.batch(game) as due:
                try:
                    put(jobs + local, due)
                except BaseException:
                    undo_all()  # in the batch, so that the work on the whole game is done once for it
                    raise
        except BaseException as exc:
            if isinstance(getattr(exc, 'value', None), dict):  # it asked; the answer starts the install again
                service.waiting.mkdir(parents=True, exist_ok=True)
                for source, ref in loaded:
                    rut_scratch.replace(source, service.waiting / source.name)
            raise
    for _, store, transaction in (step for done in steps.values() for step in done):
        try:
            store.release(game, transaction)
        except (ValueError, OSError) as error:
            print(f'Warning: the backup of the change {transaction} stays: {error}', file=sys.stderr, flush=True)
    service.release()
    have = installed(game, service.profile)
    for row in rows.values():
        row['missing'] = [n for n in row['missing'] if not _have(have, n, service)]
        # A package without mods, such as a list of others, leaves nothing to find again.
        row['missing'] = [n for n in row['missing'] if key_of(service.ref(n)) not in rows]
    errors = [{'message': f'{name} was not installed: {why}'} for name, why in lost.values()]
    return {'ok': not errors, 'installed': list(rows.values()), **({'errors': errors, 'not_installed': dict(lost.values())} if errors else {})}


def updates(game, service, offline=False):
    index, rows = service.packages(offline), []
    for key, row in installed(game, service.profile).items():
        known = index.get(key) if (row['service'], row['community']) == (service.site, service.community) else None
        newest = known['versions'][0]['version_number'] if known else None
        picture = service.picture_file(f'{row["package"]}-{row["version"]}')
        rows.append({**row, 'card': service.card(known) if known else None, 'picture': str(picture) if picture.is_file() else None, 'newest': newest, 'update': bool(newest and _number(newest) > _number(row['version'])), 'deprecated': bool(known and known['is_deprecated'])})
    return rows

UNDO = ' Undo in the history of ReDeploy puts them back.'  # only true while backups are kept


def remove(game, service, names, force=False):
    have = installed(game, service.profile)
    refs = [service.ref(name) for name in names]
    if missing := [str(r) for r in refs if r.package.casefold() not in have]:
        raise ValueError('Not installed: ' + ', '.join(missing))
    going = {r.package.casefold() for r in refs}
    needed = [f'{row["package"]} needs {service.ref(need).package}' for key, row in have.items() if key not in going
              for need in row['needs'] or () if service.ref(need).package.casefold() in going]
    if needed and not force:
        return {'ok': False, 'errors': [{'message': text} for text in needed], 'question': {
            'option': '--force', 'lines': needed, 'head': 'Other packages need this:', 'ask': 'Remove it anyway?' + UNDO * redeploy.keeps_backups()}}
    answer = redeploy.uninstall(game, [m['id'] for key in going for m in have[key]['mods']])
    return {**answer, 'packages': [have[key]['package'] for key in going]}


# ---------------------------------------------------------------- token


def _secret(profile):
    """1 token for each site, so a token never goes to another one."""
    return f'ReSource Universal Tool, publish token for {profile["service"].rstrip("/")}'


def token(profile, action, source=None):
    name = _secret(profile)
    if action == 'save':
        value = (source or sys.stdin).readline().strip()
        if not value or re.search(r'\s', value):
            raise ValueError('That is not a token')
        rut_secrets.save(name, value)
    elif action == 'forget':
        rut_secrets.forget(name)
    return {'ok': True, 'saved': rut_secrets.read(name) is not None}


# ---------------------------------------------------------------- CLI


def parser():
    top = argparse.ArgumentParser(prog='mods', description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    top.add_argument('--profile')
    sub = top.add_subparsers(dest='action', required=True)
    # Each text says whether the command changes the game or only reports.
    texts = {
        'list': 'show the mods of the online catalog; changes nothing',
        'categories': 'show the categories and sections of the catalog',
        'pictures': 'fetch pictures of mods into RUT\'s own cache',
        'readme': 'show the description of a package',
        'changelog': 'show what changed in a package',
        'versions': 'show the versions of a package',
        'install': 'WRITES into the game: download packages and install them',
        'installed': 'show the installed mods and which have an update; changes nothing in the game',
        'update': 'WRITES into the game: install the newest version of installed mods',
        'remove': 'WRITES into the game: remove installed mods',
        'check': 'check a package file before it is uploaded',
        'build': 'make a package file from mods',
        'publish': 'UPLOADS a package to the online catalog; --dry-run only checks it',
        'token': 'save, show the state of, or forget the upload token',
        'about': 'show what a mod folder says about itself',
        'release': 'delete the downloads that an unfinished install left in RUT\'s own folder',
    }
    add = {name: sub.add_parser(name, help=text, description=text[0].upper() + text[1:] + '.') for name, text in texts.items()}
    for name in ('list', 'install', 'installed', 'update', 'remove'):
        add[name].add_argument('--game')
    p = add['list']
    p.add_argument('--search', default='')
    p.add_argument('--category', action='append', default=[])
    p.add_argument('--section')
    p.add_argument('--sort', choices=SORTS, default='updated')
    p.add_argument('--adult', action='store_true')
    p.add_argument('--deprecated', action='store_true')
    for name in ('readme', 'changelog', 'versions'):
        add[name].add_argument('package')
    add['pictures'].add_argument('wanted', nargs='+')
    for name in ('install', 'remove'):
        add[name].add_argument('wanted', nargs='+')
    add['update'].add_argument('wanted', nargs='*')
    for name in ('install', 'update'):
        add[name].add_argument('--plugins', action='store_true', help='also install the plugins (.dll) of the packages')
        add[name].add_argument('--ask-plugins', action='store_true', help='stop with a question when a package has a plugin and --plugins is not given')
        add[name].add_argument('--game-files', action='store_true', help='a package may replace files of the game; RUT backs them up')
        add[name].add_argument('--other-mods', choices=('update', 'keep'))
        add[name].add_argument('--take-over', action='append', default=[])
    add['installed'].add_argument('--offline', action='store_true')
    add['remove'].add_argument('--force', action='store_true')
    add['about'].add_argument('mod')
    add['check'].add_argument('archive')
    add['check'].add_argument('--team')
    add['build'].add_argument('--output', required=True)
    add['build'].add_argument('--replace', action='store_true', help='an archive that is already there is replaced')
    for name in ('build', 'publish'):
        p = add[name]
        p.add_argument('mods', nargs='+')
        for key in ('icon', 'readme', 'name', 'version', 'description', 'changelog', 'changes'):
            p.add_argument('--' + key)
        p.add_argument('--website', default='')
        p.add_argument('--needs', action='append', default=[])
    p = add['publish']
    p.add_argument('--team', required=True)
    p.add_argument('--category', action='append', default=[])
    p.add_argument('--adult', action='store_true')
    p.add_argument('--dry-run', action='store_true')
    add['token'].add_argument('what', choices=('save', 'state', 'forget'))
    return top


def run(opts):
    profile = load_profile(opts.profile)
    action = opts.action
    if action == 'token':
        return token(profile, opts.what)
    if action == 'check':
        found = check(opts.archive, profile['package'], opts.team, profile['notices'])
        return {**found, 'ok': not found['errors']}
    redeploy.configure(use_settings=True)
    if action == 'about':
        return about(profile, opts.mod)
    if action in ('build', 'publish'):
        given = {key: getattr(opts, key) for key in ('icon', 'readme', 'name', 'version', 'description', 'website', 'changelog', 'changes', 'needs')}
    if action == 'build':
        return build(profile, opts.mods, opts.output, replace=opts.replace, **given)
    service = Service(profile, rut_secrets.read(_secret(profile)) if action == 'publish' and not opts.dry_run else None)
    if action == 'publish':
        rest = (opts.team, opts.category, opts.adult, opts.dry_run)
        if len(opts.mods) == 1 and Path(opts.mods[0]).is_file():
            return service.publish(opts.mods[0], *rest)
        with rut_scratch.TemporaryDirectory(prefix='publish-', dir=rut_paths.WORKSPACE) as work:
            built = build(profile, opts.mods, Path(work) / 'package.zip', **given)
            return {**(service.publish(built['archive'], *rest) if built['ok'] else {**built, 'published': False}), 'archive': None}
    if action == 'release':
        service.release()
        return {'ok': True}
    if action == 'categories':
        return {'ok': True, 'categories': service.categories(), 'sections': [s['name'] for s in profile['sections']]}
    if action == 'pictures':
        return {'ok': True, 'pictures': service.pictures([service.ref(w) for w in opts.wanted])}
    if action == 'readme':
        return {'ok': True, 'readme': service.readme(service.ref(opts.package))}
    if action == 'changelog':
        return {'ok': True, **service.changelog(service.ref(opts.package))}
    if action == 'versions':
        return {'ok': True, 'versions': service.versions(service.ref(opts.package))}
    if action == 'list':
        rows, counts = service.search(opts.search, opts.category, opts.sort, opts.adult, opts.deprecated, opts.section)
        try:
            have = installed(redeploy.game_root(opts.game), profile)
        except ValueError:
            if opts.game:
                raise
            have = {}  # browsing works without a game
        for row in rows:
            row['installed'] = have.get(row['package'].casefold(), {}).get('version')
        return {'ok': True, 'community': service.community, 'community_name': profile['community_name'], 'counts': counts, 'packages': rows}
    game = redeploy.game_root(opts.game)
    if action == 'installed':
        packages = updates(game, service, opts.offline)
        ours = {m['folder'] for row in packages for m in row['mods']}
        others = [{'package': None, 'version': m['version'], 'team': m['author'], 'description': m['description'], 'mods': [{'folder': m['folder'], 'id': m['id'], 'name': m['name'], 'state': m['load_state']}]}
                  for m in redeploy.scan(game)['mods'] if m['folder'] not in ours]
        return {'ok': True, 'packages': packages, 'others': others}
    if action == 'remove':
        return remove(game, service, opts.wanted, opts.force)
    more = {'plugins': opts.plugins, 'ask_plugins': opts.ask_plugins, 'game_files': opts.game_files, 'other_mods': opts.other_mods, 'take_over': opts.take_over}
    if action == 'install':
        return install(game, service, opts.wanted, **more)
    chosen = {service.ref(name).package.casefold() for name in opts.wanted}
    rows = [row for row in updates(game, service) if (row['package'].casefold() in chosen if chosen else row['update'])]
    if missing := chosen - {row['package'].casefold() for row in rows}:
        raise ValueError('Not installed: ' + ', '.join(sorted(missing)))
    due = [row['package'] for row in rows if row['update']]
    return install(game, service, due, **more) if due else {'ok': True, 'installed': []}


def main(args):
    opts = parser().parse_args(args)
    try:
        result = run(opts)
    except (ValueError, OSError, RuntimeError) as exc:
        result = redeploy.failed(exc)
    print(json.dumps(result, ensure_ascii=True))
    return 0 if result.get('ok') else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
