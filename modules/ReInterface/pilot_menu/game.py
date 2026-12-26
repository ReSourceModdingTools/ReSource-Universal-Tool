"""Read what the menu needs from the user's Titanfall 2 install: tables, texts, scripts and package paths."""

import csv
from pathlib import Path
import re

import universal_tf2port as tf2port
from weapon_config import scalar_settings
from weapons.source_files import SourceFiles

from .kv import descendants, parse


def typed(kind, value):
    if kind == 'bool':
        return value.casefold() in ('1', 'true')
    return int(value) if kind == 'int' else float(value) if kind == 'float' else value


def decode(data):
    """Text of a source file. Language files can be UTF-16; scripts hold stray Windows-1252 characters."""
    if data[:2] in (b'\xff\xfe', b'\xfe\xff'):
        text = data.decode('utf-16')
    else:
        try:
            text = data.decode('utf-8-sig')
        except UnicodeDecodeError:
            text = data.decode('cp1252', 'replace')
    return text.replace('\r\n', '\n')


class Game:
    def __init__(self, tools, source, work):
        self.tools, self.source, self.work = tools, source, Path(work)
        self.files = SourceFiles(tools, source, self.work / 'files')
        self.patch = re.compile(source.data['patch_suffix'])
        self._folders, self._configs, self._words = {}, {}, None

    def rank(self, package):
        match = self.patch.search(Path(package).stem)
        return int(match[1]) if match else 0

    def newest(self, packages):
        """The package with the highest patch number: it holds the newest copy of all its assets."""
        return max(map(Path, packages), key=lambda p: (self.rank(p), str(p).casefold()))

    def package(self, stem, suffix='.rpak'):
        """The newest package of a family, for example ui -> ui(11).rpak."""
        found = [
            p
            for content in self.source.data['content']
            for p in (self.source.root / content).rglob('*' + suffix)
            if self.patch.sub('', p.stem) == stem
        ]
        if not found:
            raise ValueError(f'{stem}{suffix} is not in this {self.source.data["label"]} install')
        return self.newest(found)

    def table(self, name):
        """The rows of datatable/<name>.rpak."""
        guid = tf2port.name_guid(f'datatable/{name}.rpak')
        holders = self.source.holders({guid})[guid]
        if not holders:
            raise ValueError(f'The table {name} is not in this {self.source.data["label"]} install')
        folder = self.work / 'tables' / name
        if not any(folder.rglob('*.csv')):
            self.tools._json(['export', self.newest(holders), '--guid', guid, '--no-auto-dependencies', '--out', folder])
        path = next(folder.rglob('*.csv'))
        with path.open(encoding='utf-8-sig', newline='') as file:
            rows = list(csv.DictReader(file))
        # The export keeps the column types as its last row.
        types = rows.pop()
        return [{k: typed(types[k], v) for k, v in row.items()} for row in rows]

    def folder(self, start):
        """{route: path} of every loose file whose route starts with start."""
        if start not in self._folders:
            names = [n for n in self.files.names if n.startswith(start)]
            self._folders[start] = self.files.unpack(names)
        return self._folders[start]

    def text(self, route):
        route = route.casefold()
        return decode(self.files.unpack([route])[route].read_bytes())

    def config(self, name):
        """(text, scalar values) of a weapon config, or ('', {}) when the game has none."""
        if name not in self._configs:
            path = self.folder('scripts/weapons/').get(f'scripts/weapons/{name}.txt')
            text = decode(path.read_bytes()) if path else ''
            self._configs[name] = text, scalar_settings(text) if text else {}
        return self._configs[name]

    def languages(self):
        """{language: {key in lower case: text}} of every language in the install."""
        if self._words is None:
            self._words = {}
            for route in sorted(self.files.names):
                if named := re.fullmatch(r'resource/[^/]*_([a-z]+)\.txt', route):
                    nodes = descendants(parse(self.text(route)))
                    self._words.setdefault(named[1], {}).update({n.key.casefold(): n.value for n in nodes if n.value is not None})
        return self._words

    def words(self, value):
        """The English text of a #KEY; other text comes back as it is."""
        if not value.startswith('#'):
            return value
        text = self.languages().get('english', {}).get(value[1:].casefold())
        return value if text is None else text.replace('\\n', '\n')
