"""A map of every installed mod and plugin: what it is, what it needs and what could go. Changes nothing in the game.

The facts come from the readers of ReDeploy (mods, conflicts), RePlug (plugins) and the bundled mods (descriptions, needs).
What no file says comes from data: foundation/profiles/redeploy/installed-map.json, and notes.json in the output folder for
this game folder's own mods. A mod that no data knows is listed with what its content says and marked as unclear.
"""

from collections import defaultdict
from fnmatch import fnmatchcase
import filecmp
import html
import json
import os
from pathlib import Path
import re
import sys
import time

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / 'foundation/scripts'), str(ROOT / 'modules/ReAudition/audio_authoring')]
import universal_bundled_mods as bundled  # noqa: E402
import universal_redeploy as redeploy  # noqa: E402
import universal_replug as replug  # noqa: E402

DATA = ROOT / 'foundation/profiles/redeploy/installed-map.json'
PAGE = ROOT / 'foundation/profiles/redeploy/installed-map.html'
NOTES = 'notes.json'
LEVELS = {'sure': 'The game never reads it', 'likely': 'Probably', 'ask': 'Check first'}


def _read(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def _tree(path):
    """(files, bytes, problem) of a folder that may be closed to us."""
    files, problem = [], []
    for base, _, names in os.walk(path, onerror=lambda e: problem.append(e.strerror or str(e))):
        files += [Path(base, n) for n in names]
    return files, sum(f.stat().st_size for f in files), problem[0] if problem else None


def _sentences(text, count=2):
    parts = re.split(r'(?<=[.!?])\s+(?=[A-Z0-9])', (text or '').strip())
    return ' '.join(parts[:count]), ' '.join(parts[count:])


class Map:
    def __init__(self, game, notes=None):
        self.game, self.data, self.warnings = Path(game), _read(DATA), []
        self.notes = {'mods': {}, 'plugins': {}}
        if notes and Path(notes).is_file():
            self.notes.update(_read(notes))
        self.items, self.by = [], {}
        self.scan = redeploy.scan(self.game, files=True)
        self._mods()
        self._plugins()
        users = defaultdict(int)
        for item in self.items:
            for bank in item['banks']:
                users[bank] += 1
        for item in self.items:
            item['sound_note'] = 'sound, shared with other mods' if any(users[b] > 1 for b in item['banks']) else 'sound'
        self._needs()
        self._conflicts()
        self._leftovers()
        self._count()

    # ---- what data says

    def _said(self, kind, *names):
        """What the shipped data and then the notes say about an item; the notes win."""
        said = {}
        for source in (self.data, self.notes):
            rows = {k.casefold(): v for k, v in source.get(kind, {}).items()}
            for name in names:
                said.update(rows.get(name.casefold(), {}))
        return said

    def _text(self, text):
        for old, new in self.data['text']:
            text = text.replace(old, new)
        return text

    def _add(self, item, *names):
        self.items.append(item)
        for name in names:
            self.by.setdefault(name.casefold(), item)

    def _content(self, files):
        """What the files of a mod are, in words, and the group that fits them best."""
        words, group = [], None
        for rule in self.data['content']:
            hits = {f['path'] for f in files for p in rule['files'] if fnmatchcase(f['path'].casefold(), p.casefold())}
            if not hits:
                continue
            group = group or rule.get('group')
            names = sorted({Path(h).stem for h in hits})
            words.append(f'{len(hits)} {rule["one"] if len(hits) == 1 else rule["many"]}' + (f' ({", ".join(names[:3])})' if rule.get('list') else ''))
        return ', '.join(words) or ('1 settings file only' if len(files) < 2 else f'{len(files)} files'), group

    def _sounds(self, mod):
        """The banks a mod registers, their size in the sound folder and a few names of their sounds."""
        banks = [b for f in mod['files'] if fnmatchcase(f['path'].casefold(), 'scripts/audio/banks*.rson')
                 for b in redeploy._bank_list(Path(mod['path']) / f['path'])]
        folder, size, events = self.game / redeploy.SOUNDS['dir'], 0, []
        for bank in dict.fromkeys(banks):
            size += sum(f.stat().st_size for f in folder.glob(bank + '*') if re.fullmatch(re.escape(bank) + r'(_[a-z]+)?(_patch_\d+)?\.\w+', f.name))
            path = folder / (bank + redeploy.SOUNDS['bank_suffix'])
            try:
                import bank_states
                events += sorted(bank_states.event_names(path)) if path.is_file() else []
            except Exception as error:  # a bank of another format must not stop the map
                self.warnings.append(f'The sounds in {path.name} could not be read: {error}')
        return list(dict.fromkeys(banks)), size, events

    # ---- mods

    def _mods(self):
        entries, _ = bundled.catalog()
        self.bundled = entries
        self.part_of = {name.casefold(): key for key, entry in entries.items() for name in entry['mods']}
        receipts = bundled._receipt(self.game)
        packs = {row['id']: row for row in self.scan['packs']}
        for mod in self.scan['mods']:
            said = self._said('mods', mod['folder'], mod['id'])
            key = self.part_of.get(mod['id'].casefold()) or self.part_of.get(mod['folder'].casefold())
            entry = entries.get(key)
            content, guess = self._content(mod['files'])
            banks, sound_bytes, events = self._sounds(mod)
            own = (mod['description'] or '').strip()
            own = own if len(own.split()) > 3 else ''
            source = said.get('about') or (entry['about'] if entry and len(entry['mods']) == 1 else None) or own
            about, more = _sentences(self._text(source))
            unclear = said.get('unclear')
            if not source:
                about = f'Its files do not say what it is for. It holds {content}.'
                unclear = unclear or 'No description in the mod or in the data of RUT.'
            elif not said.get('about') and not entry:
                unclear = unclear or 'Only the description written in the mod itself is known.'
            if banks and events:
                content += f'. {len(events)} sounds, such as {", ".join(events[:3])}'
            origin = said.get('origin') or (('Made by RUT, from your own game files' if entry['sources'] else 'Made by RUT') if entry else None) \
                or self.data['authors'].get(mod['author']) or (f'Another author: {mod["author"]}' if mod['author'] else 'No author given')
            if (Path(mod['path']) / 'manifest.json').is_file() and not said.get('origin') and not entry:
                origin += ', packed for Thunderstore'
            if key in receipts:
                origin += ', put in by ReDeploy'
            if pack := packs.get(mod.get('pack')):
                origin += f', a part of {pack["label"]}'
            self._add(dict(
                kind='mod', key='mod:' + mod['folder'], name=mod['name'], label=said.get('label', ''), place='mods/' + mod['folder'],
                state={'enabled': 'on', 'disabled': 'off'}.get(mod['load_state'], 'skipped'), version=mod['version'] or '', about=about,
                more=' '.join(filter(None, (self._text(said.get('more', '')), more))), content=content, origin=origin, unclear=unclear,
                group=said.get('group') or self.data['bundled_groups'].get(key) or guess or 'other', bytes=mod['ownership']['bytes'],
                sound_bytes=sound_bytes, banks=banks, go=said.get('go'), bundled=key, said=said, id=mod['id'], path=mod['path'], scan=mod,
                listed=mod['status_listed']), mod['id'], mod['folder'])

    # ---- plugins

    def _plugins(self):
        answer = replug.listing(self.game)
        self.warnings += answer.get('warnings', [])
        layout = replug.Layout(self.game)
        infos = {Path(f).name.casefold(): i for i in answer['bundled'] for f in i['files']}
        self.plugin_files = {i['id']: [Path(f).name for f in i['files']] for i in answer['bundled']}
        loads = {p['path'].casefold(): p for p in answer['plugins']}
        text = layout.listing_text()
        order = {name.casefold(): n for n, name in enumerate(layout.active(), 1)}
        self.plugin_folders = sorted({layout.managed, layout.folder, layout.direct})
        files = sorted({f for folder in self.plugin_folders if folder.is_dir() for f in folder.rglob('*.dll')},
                       key=lambda f: (order.get(f.name.casefold(), 0 if layout.is_loader(f.name) else 999), f.name.casefold()))
        for path in files:
            place = path.relative_to(self.game).as_posix()
            row, info = loads.get(place.casefold()), infos.get(path.name.casefold(), {})
            said = self._said('plugins', path.name)
            about, more = _sentences(self._text(said.get('about') or info.get('about', '')))
            on = bool(row) or layout.is_loader(path.name) or (layout.direct == path.parent and not layout.is_loader(path.name))
            if layout.is_loader(path.name):
                where = 'The game loads it itself; it loads all the others.'
            elif path.name.casefold() in order:
                where = f'Number {order[path.name.casefold()]} in the plugin list.'
            elif layout.is_nested(path.name):
                where = 'Loaded by another plugin.'
            elif re.search(r'^\s*#\s*' + re.escape(path.name) + r'\s*$', text, re.M | re.I):
                where = 'Switched off in the plugin list.'
            else:
                where = 'In the folder, but not in the plugin list.'
            owner = {'rut': ', put in by RePlug', 'installer': ', put in by the older plugin installer'}.get((row or {}).get('owner'), '')
            key = next((k for k, e in self.bundled.items() if info.get('id') in e['plugins'] and len(e['plugins']) == 1), None)
            self._add(dict(
                kind='plugin', key='plugin:' + path.name, name=path.name, label=self._text(info.get('label') or said.get('label', '')), place=place,
                state='on' if on else 'off', version='', date=time.strftime('%Y-%m-%d', time.localtime(path.stat().st_mtime)),
                about=about or 'Nothing says what it does: RUT has no description of this file.', more=more, content=where,
                origin=(said.get('origin') or ('Made by RUT' if info else 'Unknown')) + owner,
                unclear=said.get('unclear') or (None if about else 'No description of this file anywhere.'),
                group=said.get('group') or self.data['plugin_groups'].get(path.name) or self.data['bundled_groups'].get(key)
                or self.data['plugin_default_group' if info else 'unknown_group'],
                bytes=path.stat().st_size, sound_bytes=0, banks=[], go=said.get('go'), bundled=None, said=said, id=info.get('id', ''), path=str(path), listed=True,
                changed=bool(row and row['state'] == 'changed'), mates=layout.needs(path.name)), path.name)
        for item in [i for i in self.items if i['kind'] == 'plugin']:  # what needs a plugin inside a pack needs the pack
            for part in infos.get(item['name'].casefold(), {}).get('parts', ()):
                self.by.setdefault(part['file'].casefold(), item)

    # ---- what needs what

    def _provides(self, key):
        entry = self.bundled[key]
        return [m for m in entry['mods']] + [f for p in entry['plugins'] for f in self.plugin_files.get(p, [p])]

    def _needs(self):
        needs = defaultdict(dict)

        def need(item, name, why):
            other = self.by.get(name.casefold())
            if other is not item:
                needs[item['key']].setdefault(other['key'] if other else 'missing:' + name, why)

        pairs = defaultdict(list)  # mod folder -> plugins that bring it
        for info in replug.bundled_plugins()[0]:
            for row in _plugin_data(info['id']):
                found = re.match(re.escape(redeploy.MODS_DIR) + r'/([^/]+)/', row, re.I)
                if found:
                    pairs[found[1].casefold()] += [Path(f).name for f in info['files']]
        for item in self.items:
            for name in [*item['said'].get('needs', ()), *item['said'].get('plugins', ())]:
                need(item, name, 'notes')
            if item['kind'] == 'plugin':
                for name in item['mates']:
                    need(item, name, 'plugin')
                # A plugin that is a bundled entry of its own brings the needs of that entry.
                for key, entry in self.bundled.items():
                    if item['id'] and item['id'] in entry['plugins'] and not entry['mods'] and len(entry['plugins']) == 1:
                        for other in entry['needs']:
                            for name in self._provides(other):
                                need(item, name, 'bundled')
                continue
            for name in pairs.get(item['scan']['folder'].casefold(), ()):
                need(item, name, 'plugin')
            for name in item['scan']['depends_on']:
                need(item, name, 'scan')
            asked = Path(item['path']) / 'resource_requirements.json'
            if asked.is_file():
                try:
                    for row in _read(asked).get('plugins', ()):
                        need(item, row['file'], 'requirements')
                except (ValueError, KeyError) as error:
                    self.warnings.append(f'{item["place"]}: resource_requirements.json could not be read: {error}')
            if item['bundled']:
                entry = self.bundled[item['bundled']]
                for name in [f for p in entry['plugins'] for f in self.plugin_files.get(p, [p])]:
                    need(item, name, 'bundled')
                for other in entry['needs']:
                    for name in self._provides(other):
                        need(item, name, 'bundled')
        names = {i['key']: i for i in self.items}
        for item in self.items:
            item['needs'] = list(needs[item['key']])
            item['needed_by'] = [k for k, v in needs.items() if item['key'] in v]
            item['broken'] = [n for n in item['needs'] if item['state'] == 'on' and (n not in names or names[n]['state'] != 'on')]
        self.names = names

    def _conflicts(self):
        """Files that several mods have, by the same set of mods, the winner and what it means."""
        groups = {}
        for row in self.scan['conflicts']:
            if row['kind'] == 'duplicate_id':
                continue
            state = 'merged' if row['severity'] == 'info' else 'notes' if row['kind'] == 'shadowed_file' and not row['decide'] \
                else 'settled' if row['settled'] else 'open'
            group = groups.setdefault((state, tuple(row['mods']), row['winner']), dict(state=state, mods=row['mods'], winner=row['winner'], files=[]))
            group['files'].append(row['key'])
        self.shared = sorted(groups.values(), key=lambda g: (['open', 'settled', 'merged', 'notes'].index(g['state']), -len(g['files'])))

    # ---- what could go

    def _leftovers(self):
        rules, self.go = self.data['leftovers'], []
        for item in self.items:
            if item['state'] == 'skipped':
                twin = next((c['winner'] for c in self.scan['conflicts'] if c['kind'] == 'duplicate_id' and item['scan']['folder'] in c['mods']
                             and c['winner'] != item['scan']['folder']), None) if item['scan']['valid'] else None
                self.go.append(dict(kind='mod', level='sure' if twin else 'ask', name=item['name'], place=item['place'], bytes=item['bytes'], state='skipped', key=item['key'], files=[],
                                    why=f'It has the same id as mods/{twin}, and the game loads only the first of them.' if twin else f'The game skips it: {item["scan"].get("skip_reason") or "no reason given"}. It may only need a repair.'))
            elif item['go']:
                self.go.append(dict(kind=item['kind'], level=item['go']['level'], name=item['name'], place=item['place'], bytes=item['bytes'],
                                    why=item['go']['why'], state=item['state'], key=item['key'], files=[]))
        mods = self.game / redeploy.MODS_DIR
        used = self._tops()
        self.folders, self.loose = [], []
        listed, _ = redeploy._status_list(self.game)
        for entry in sorted(os.scandir(mods), key=lambda e: e.name.casefold()) if mods.is_dir() else ():
            if not entry.is_dir():
                self.loose.append(entry.name)
                continue
            if entry.name in used:
                continue
            files, size, problem = _tree(entry.path)
            kinds = defaultdict(int)
            for f in files:
                kinds[f.suffix or f.name] += 1
            holds = ', '.join(f'{n} {k}' for k, n in sorted(kinds.items(), key=lambda kv: -kv[1])[:4])
            why = f'The game cannot use it: no {redeploy.SETTINGS_FILE} in it. ' + (f'It holds {holds}.' if files else 'It is empty.')
            if problem:
                why = f'It cannot be read: {problem}. Your account may not open it, so what is inside is unknown.'
            twins = [i for i in self.items if i['kind'] == 'mod' and entry.name.casefold() in (i['name'].casefold(), i['scan']['folder'].casefold().removesuffix('_mod'))]
            if twins and not problem:
                why += f' The mod made from it is {twins[0]["place"]}.'
            row = dict(kind='folder', level='ask' if problem or any(f.suffix in ('.bsp', '.rmap') for f in files) else 'sure', name=entry.name, place='mods/' + entry.name,
                       bytes=size, why=why, state='no mod', key='', files=[], listed=entry.name.casefold() in listed)
            self.folders.append(row)
        series = defaultdict(list)  # folders that differ only in their number are 1 entry
        for row in self.folders:
            series[re.sub(r'\d+', '#', row['name']), row['level'], row['why']].append(row)
        for rows in series.values():
            size = sum(r['bytes'] for r in rows)
            self.go.append(rows[0] if len(rows) == 1 else {**rows[0], 'name': f'{len(rows)} folders like {rows[0]["name"]}', 'bytes': size, 'files': [
                dict(path=r['place'], bytes=r['bytes'], current=True, same=False) for r in rows]})
        known = {i['id'].casefold() for i in self.items if i['kind'] == 'mod'} | {f['name'].casefold() for f in self.folders}
        self.ghosts = sorted(k for k in listed if k not in known)
        groups, seen = {}, set()
        for place in rules['places']:
            base = self.game / place['folder']
            if not base.is_dir():
                continue
            walk = (Path(b, n) for b, _, names in os.walk(base) for n in names) if place['deep'] else (Path(e.path) for e in os.scandir(base) if e.is_file())
            for path in walk:
                rule = next((r for r in rules['names'] if fnmatchcase(path.name.casefold(), r)), None)
                rel = path.relative_to(self.game)
                if not rule or path in seen or (rel.parts[0] == redeploy.MODS_DIR and len(rel.parts) > 1 and rel.parts[1] in {f['name'] for f in self.folders}):
                    continue
                seen.add(path)
                current = _current(path)
                same = bool(current) and current.stat().st_size == path.stat().st_size and filecmp.cmp(current, path, shallow=False)
                top = '/'.join(rel.parts[:2]) if rel.parts[0] == redeploy.MODS_DIR and len(rel.parts) > 2 else rel.parent.as_posix()
                groups.setdefault(top, []).append(dict(path=rel.as_posix(), bytes=path.stat().st_size, current=current.name if current else None, same=same, original=bool(place.get('game_files')) and not same))
        for top, files in sorted(groups.items()):
            here = sum(bool(f['current']) for f in files)
            same = sum(f['same'] for f in files)
            why = f'The names say backup. The file they were made from is in place for {here} of {len(files)}' + (f', and {same} have exactly the same content as that file.' if same else '.')
            original = any(f['original'] for f in files)
            if original:
                why += ' The others can be the only copy of an original game file, so keep them until the game files are checked.' if same else ' They can be the only copies of original game files, so keep them until the game files are checked.'
            self.go.append(dict(kind='backup', level='likely' if here == len(files) and not original else 'ask', name=f'{len(files)} backup file{"s" * (len(files) > 1)}',
                                place='game folder' if top == '.' else top, bytes=sum(f['bytes'] for f in files), why=why, state='backup', key='',
                                files=sorted(files, key=lambda f: f['path'])))

    def _tops(self):
        """The folders right in mods that the mods are in. That of a part is the folder of its pack."""
        packs = {row['id']: row['folder'] for row in self.scan['packs']}
        return {packs.get(mod.get('pack')) or Path(mod['folder']).parts[0] for mod in self.scan['mods']}

    def _count(self):
        """What is on the disk, counted apart from the readers, beside what the page lists."""
        mods = self.game / redeploy.MODS_DIR
        folders = sum(e.is_dir() for e in os.scandir(mods)) if mods.is_dir() else 0
        dlls = len({str(Path(b, n)) for folder in self.plugin_folders for b, _, names in os.walk(folder) for n in names if n.casefold().endswith('.dll')})
        rows = [i for i in self.items if i['kind'] == 'mod']
        plugins = [i for i in self.items if i['kind'] == 'plugin']
        tops = self._tops()
        self.counts = dict(
            mods=len(rows), mods_on=sum(i['state'] == 'on' for i in rows), mods_off=sum(i['state'] == 'off' for i in rows),
            mods_skipped=sum(i['state'] == 'skipped' for i in rows), plugins=len(plugins), plugins_on=sum(i['state'] == 'on' for i in plugins),
            plugins_off=sum(i['state'] != 'on' for i in plugins), unclear=sum(bool(i['unclear']) for i in self.items), other_folders=len(self.folders),
            disk_folders=folders, listed_folders=len(tops) + len(self.folders), disk_plugins=dlls, loose_files=len(self.loose),
            mod_bytes=sum(i['bytes'] for i in rows), go=len(self.go), go_bytes=sum(g['bytes'] for g in self.go))
        self.complete = folders == self.counts['listed_folders'] and dlls == len(plugins)


def _plugin_data(ident):
    """Where the data files of a bundled plugin go in the game."""
    try:
        return [row['to'] for row in _read(replug.BUNDLED / ident / replug.INFO).get('data', ()) if 'to' in row]
    except (OSError, ValueError):
        return []


def _current(path):
    """The file a backup was made from: the same name without the ending, or the same name up to a dot with any ending a plugin or pak has."""
    parts = path.name.split('.')
    for end in range(len(parts) - 1, 0, -1):
        stem = '.'.join(parts[:end])
        for name in (stem, stem + '.dll'):
            if (path.parent / name).is_file():
                return path.parent / name
    return None


# ---------------------------------------------------------------- output

def size_text(count):
    for unit, step in (('GB', 1 << 30), ('MB', 1 << 20), ('KB', 1 << 10)):
        if count >= step:
            return f'{count / step:.1f} {unit}'
    return f'{count} bytes'


def _esc(text):
    return html.escape(str(text), quote=True)


def _layers(found):
    """Column of each item that has a connection: 0 needs nothing, otherwise 1 past the furthest thing it needs."""
    linked = {i['key'] for i in found.items if i['needs'] or i['needed_by']}
    column = {}

    def depth(key, path=()):
        if key in column:
            return column[key]
        if key in path:
            return 0  # 2 mods that need each other
        known = [n for n in found.names[key]['needs'] if n in found.names]
        column[key] = 1 + max((depth(n, (*path, key)) for n in known), default=-1)
        return column[key]

    for key in linked:
        depth(key)
    return column


def _reach(found, key):
    """Everything an item needs, also through others."""
    seen, todo = set(), [n for n in found.names[key]['needs'] if n in found.names]
    while todo:
        name = todo.pop()
        if name not in seen:
            seen.add(name)
            todo += [n for n in found.names[name]['needs'] if n in found.names]
    return seen


def graph(found):
    """The connections as an SVG: columns from left to right, a cable from what is needed to what needs it."""
    column = _layers(found)
    if not column:
        return '', 0
    order = {g['id']: n for n, g in enumerate(found.data['groups'])}
    color = {g['id']: g['color'] for g in found.data['groups']}
    columns = defaultdict(list)
    for key, depth in column.items():
        columns[depth].append(key)
    edges = []
    for key in column:
        direct = [n for n in found.names[key]['needs'] if n in found.names]
        for name in direct:
            if not any(name in _reach(found, other) for other in direct if other != name):
                edges.append((name, key))
    row = {}
    for depth in sorted(columns):
        columns[depth].sort(key=lambda k: (order[found.names[k]['group']], found.names[k]['name'].casefold()))
        row.update({k: n / max(1, len(columns[depth])) for n, k in enumerate(columns[depth])})
    near = defaultdict(list)
    for a, b in edges:
        near[a].append(b)
        near[b].append(a)
    for _ in range(12):  # short cables: each item moves towards the middle of its neighbours
        for depth in sorted(columns):
            columns[depth].sort(key=lambda k: sum(row[n] for n in near[k]) / len(near[k]) if near[k] else row[k])
            row.update({k: (n + .5) / len(columns[depth]) for n, k in enumerate(columns[depth])})
    wide, gap, high, step = 246, 92, 26, 33
    tall = max(map(len, columns.values())) * step
    at = {}
    for depth, keys in columns.items():
        space = min(tall / len(keys), step * 1.8)
        top = (tall - space * len(keys)) / 2
        at.update({k: (depth * (wide + gap), top + (n + .5) * space - high / 2 + 4) for n, k in enumerate(keys)})
    out = []
    for a, b in edges:
        (x1, y1), (x2, y2) = at[a], at[b]
        x1, y1, y2 = x1 + wide, y1 + high / 2, y2 + high / 2
        off = '' if found.names[b]['state'] == 'on' else ' off'
        out.append(f'<path class="cable{off}" data-a="{_esc(a)}" data-b="{_esc(b)}" d="M{x1:.0f} {y1:.0f}C{x1 + gap * .6:.0f} {y1:.0f} {x2 - gap * .6:.0f} {y2:.0f} {x2:.0f} {y2:.0f}"/>')
    for key, (x, y) in at.items():
        item = found.names[key]
        text = (item['label'] if item['kind'] == 'plugin' and item['label'] else item['name'])
        text = text if len(text) < 32 else text[:30] + '...'
        plug = f'<path class="pin" d="M{x + wide - 14:.0f} {y + 8:.0f}h7v10h-7z"/>' if item['kind'] == 'plugin' else ''
        out.append(f'<g class="node {item["state"]} {item["kind"]}" data-key="{_esc(key)}" tabindex="0"><rect class="box" x="{x:.0f}" y="{y:.0f}" width="{wide}" height="{high}"/>'
                   f'<rect x="{x:.0f}" y="{y:.0f}" width="5" height="{high}" fill="{color[item["group"]]}"/>{plug}<text x="{x + 13:.0f}" y="{y + 18:.0f}">{_esc(text)}</text></g>')
    width = (max(columns) + 1) * (wide + gap) - gap
    return f'<svg viewBox="-2 0 {width + 4} {tall + 10:.0f}" role="img" aria-label="Connections">{"".join(out)}</svg>', len(edges)


def _named(found, key):
    item = found.names.get(key)
    if not item:
        return key.split(':', 1)[1] + ' (not installed)'
    text = item['label'] if item['kind'] == 'plugin' and item['label'] else item['name']
    return text + (' (plugin)' if item['kind'] == 'plugin' else '') + ('' if item['state'] == 'on' else ' (off)')


def _shares(found, item):
    """Lines about the files an item has in common with others, without the notes the game never reads."""
    lines, merged, mates = [], 0, {}
    if item['kind'] == 'mod':
        folder = item['scan']['folder']
        for row in found.shared:
            if folder not in row['mods'] or row['state'] == 'notes' or (row['state'] == 'merged' and folder == row['winner']):
                continue
            n = len(row['files'])
            if row['state'] == 'merged':
                merged += n
                mates.update(dict.fromkeys(m for m in row['mods'] if m not in (folder, row['winner'])))
                continue
            lines.append(f'{n} file{"s" * (n > 1)} also in {", ".join(m for m in row["mods"] if m != folder)}; '
                         + ('this mod wins' if row['winner'] == folder else f'{row["winner"]} wins'))
    if merged:
        lines.append(f'{merged} file{"s" * (merged > 1)} combined by ReDeploy' + (f' with those of {", ".join(mates)}' if mates else ''))
    return lines


SHARED = {'open': 'Only 1 of them counts', 'settled': 'You chose the winner', 'merged': 'ReDeploy combined the changes, so all of them count',
          'notes': 'Lists and notes of the tools. No effect in the game'}


def write_page(found):
    data, c = found.data, found.counts
    picture, cables = graph(found)
    lone = [i for i in found.items if not i['needs'] and not i['needed_by']]
    rows = []
    for group in data['groups']:
        items = sorted((i for i in found.items if i['group'] == group['id']), key=lambda i: (i['kind'] != 'plugin', i['name'].casefold()))
        if not items:
            continue
        on = sum(i['state'] == 'on' for i in items)
        rows.append(f'<section class="group" style="--c:{group["color"]}"><h2>{_esc(group["label"])}<small>{len(items)} installed, {on} on</small></h2>')
        for i in items:
            title = i['label'] if i['kind'] == 'plugin' and i['label'] else i['name']
            under = i['place'] + (f'  ({i["label"]})' if i['kind'] == 'mod' and i['label'] and i['label'] != i['name'] else '')
            links = []
            for head, keys in (('Needs', i['needs']), ('Needed by', i['needed_by'])):
                if keys:
                    links.append(f'<p class="links"><b>{head}</b> ' + ', '.join(f'<a data-go="{_esc(k)}">{_esc(_named(found, k))}</a>' for k in keys) + '</p>')
            links += [f'<p class="links"><b>Same files</b> {_esc(t)}</p>' for t in _shares(found, i)]
            if i['broken']:
                links.append('<p class="links bad"><b>Missing</b> ' + _esc(', '.join(_named(found, k) for k in i['broken'])) + '</p>')
            extra = [f'<p>{_esc(i["more"])}</p>' if i['more'] else '', f'<p class="links"><b>Inside</b> {_esc(i["content"])}</p>']
            if i['unclear']:
                extra.append(f'<p class="links warn"><b>Unclear</b> {_esc(i["unclear"])}</p>')
            if i['kind'] == 'mod' and not i['listed']:
                extra.append('<p class="links"><b>List</b> Not in mods.vdf. The game treats such a mod as on.</p>')
            if i.get('changed'):
                extra.append('<p class="links"><b>File</b> Newer than the one the plugin installer put in.</p>')
            version = i['version'] or (f'file of {i["date"]}' if i['kind'] == 'plugin' else 'none')
            size = size_text(i['bytes']) + (f'<br><small>+ {size_text(i["sound_bytes"])} {i["sound_note"]}</small>' if i['sound_bytes'] else '')
            flags = ('<i class="tag go">could go</i>' if i['go'] or i['state'] == 'skipped' else '') + ('<i class="tag un">unclear</i>' if i['unclear'] else '')
            rows.append(
                f'<article class="item {i["state"]}" data-key="{_esc(i["key"])}" data-state="{i["state"]}" data-kind="{i["kind"]}" data-flags="{"go " if i["go"] or i["state"] == "skipped" else ""}{"unclear" if i["unclear"] else ""}">'
                f'<div class="sq" title="{i["state"]}"></div><div class="name"><b>{_esc(title)}</b><code>{_esc(under)}</code><span>{i["kind"]}, {i["state"]}</span>{flags}</div>'
                f'<div class="what"><p>{_esc(i["about"])}</p>{"".join(links)}<div class="extra">{"".join(extra)}</div></div>'
                f'<div class="meta"><span>{_esc(i["origin"])}</span></div><div class="num">{_esc(version)}</div><div class="num">{size}</div></article>')
        rows.append('</section>')
    shared = []
    for row in found.shared:
        n = len(row['files'])
        shared.append(f'<details class="row {row["state"]}"><summary><span>{_esc(", ".join(m for m in row["mods"] if m != row["winner"]))}</span><b>{_esc(row["winner"])}</b>'
                      f'<span>{n} file{"s" * (n > 1)}</span><em>{SHARED[row["state"]]}</em></summary><code>{"<br>".join(map(_esc, row["files"]))}</code></details>')
    go = []
    for level, head in LEVELS.items():
        mine = sorted((g for g in found.go if g['level'] == level), key=lambda g: -g['bytes'])
        if not mine:
            continue
        go.append(f'<h3>{head}<small>{len(mine)} entries, {size_text(sum(g["bytes"] for g in mine))}</small></h3>')
        for g in mine:
            files = ''.join(f'{_esc(f["path"])}  {size_text(f["bytes"])}' + ('  same as the file in use' if f['same'] else '' if f['current'] else '  no file in use found') + '<br>' for f in g['files'])
            link = f' data-go="{_esc(g["key"])}"' if g['key'] else ''
            go.append(f'<details class="row"{" " if files else " data-flat"}><summary><b{link}>{_esc(g["name"])}</b><code>{_esc(g["place"])}</code><span>{_esc(g["state"])}</span>'
                      f'<span>{size_text(g["bytes"])}</span><em>{_esc(g["why"])}</em></summary>' + (f'<code>{files}</code>' if files else '') + '</details>')
    check = (f'Folders in mods: {c["disk_folders"]} on the disk, {c["listed_folders"]} on this page ({c["mods"]} mods and {c["other_folders"]} folders that are no mod). '
             f'Plugin files: {c["disk_plugins"]} on the disk, {c["plugins"]} on this page. ' + ('Nothing is missing.' if found.complete else 'These numbers differ, so something is missing here.')
             + f' Loose files in mods: {c["loose_files"]} ({", ".join(found.loose)}).')
    for pack in found.scan['packs']:
        check += f' {pack["label"]} is 1 mod, mods/{pack["folder"]}, made of ' + ', '.join(p['folder'] + ('' if p['on'] else ' (off)') for p in pack['parts']) + '.'
    if found.ghosts:
        check += f' mods.vdf also names {len(found.ghosts)} that no longer exist: {", ".join(found.ghosts)}.'
    info = {i['key']: dict(n=i['label'] if i['kind'] == 'plugin' and i['label'] else i['name'], a=i['about'], s=i['state'], k=i['kind'],
                           needs=[_named(found, k) for k in i['needs']], by=[_named(found, k) for k in i['needed_by']]) for i in found.items}
    fill = {
        'date': time.strftime('%Y-%m-%d %H:%M'), 'mods': c['mods'], 'mods_on': c['mods_on'], 'mods_off': c['mods_off'], 'mods_skipped': c['mods_skipped'],
        'plugins': c['plugins'], 'plugins_on': c['plugins_on'], 'plugins_off': c['plugins_off'], 'size': size_text(c['mod_bytes']), 'unclear': c['unclear'],
        'go_count': c['go'], 'go_size': size_text(c['go_bytes']), 'graph': picture, 'cables': cables, 'lone': len(lone),
        'legend': ''.join(f'<span><i style="background:{g["color"]}"></i>{_esc(g["label"])}</span>' for g in data['groups'] if any(i['group'] == g['id'] for i in found.items)),
        'groups': ''.join(rows), 'shared': ''.join(shared), 'go': ''.join(go), 'check': _esc(check),
        'warnings': ''.join(f'<p>{_esc(w)}</p>' for w in found.warnings), 'info': json.dumps(info, ensure_ascii=False).replace('</', '<\\/')}
    return re.sub(r'\{\{(\w+)\}\}', lambda m: str(fill[m[1]]), PAGE.read_text(encoding='utf-8'))


def write_text(found):
    c, out = found.counts, ['# Installed mods and plugins', '']
    out += [f'Made {time.strftime("%Y-%m-%d %H:%M")} by `universal_worker.py redeploy map`.', '',
            f'- Mods: {c["mods"]} ({c["mods_on"]} on, {c["mods_off"]} off, {c["mods_skipped"]} skipped), {size_text(c["mod_bytes"])}',
            f'- Plugins: {c["plugins"]} ({c["plugins_on"]} on, {c["plugins_off"]} off)', f'- Unclear: {c["unclear"]}',
            f'- On the disk: {c["disk_folders"]} folders in mods and {c["disk_plugins"]} plugin files. On this page: {c["listed_folders"]} and {c["plugins"]}.',
            f'- Loose files in mods: {c["loose_files"]} ({", ".join(found.loose)})', '']
    for group in found.data['groups']:
        items = sorted((i for i in found.items if i['group'] == group['id']), key=lambda i: (i['kind'] != 'plugin', i['name'].casefold()))
        if not items:
            continue
        out += [f'## {group["label"]}', '']
        for i in items:
            out += [f'### {i["name"]}', '', i['about'], '']
            if i['more']:
                out += [i['more'], '']
            version = i['version'] or (f'file of {i["date"]}' if i['kind'] == 'plugin' else 'none')
            out.append(f'- {i["kind"]}, {i["state"]}, version {version}, {size_text(i["bytes"])}' + (f' and {size_text(i["sound_bytes"])} of {i["sound_note"]}' if i['sound_bytes'] else ''))
            out.append(f'- Where: `{i["place"]}`')
            out.append(f'- From: {i["origin"]}')
            out.append(f'- Inside: {i["content"]}')
            for head, keys in (('Needs', i['needs']), ('Needed by', i['needed_by']), ('Missing', i['broken'])):
                if keys:
                    out.append(f'- {head}: {", ".join(_named(found, k) for k in keys)}')
            out += [f'- Same files: {t}' for t in _shares(found, i)]
            if i['unclear']:
                out.append(f'- Unclear: {i["unclear"]}')
            out.append('')
    out += ['## Mods that have the same files', '']
    out += [f'- {", ".join(r["mods"])}: {len(r["files"])} file{"s" * (len(r["files"]) > 1)}, {r["winner"]} wins. {SHARED[r["state"]]}.' for r in found.shared]
    out += ['', '## Could probably go', '', 'Only a list. Nothing was removed or switched off.', '']
    for level, head in LEVELS.items():
        mine = sorted((g for g in found.go if g['level'] == level), key=lambda g: -g['bytes'])
        if mine:
            out += [f'### {head}', '']
            for g in mine:
                out.append(f'- {g["name"]}, `{g["place"]}`, {g["state"]}, {size_text(g["bytes"])}: {g["why"]}')
                out += [f'  - `{f["path"]}` {size_text(f["bytes"])}' + (', same as the file in use' if f['same'] else '') for f in g['files']]
            out.append('')
    return '\n'.join(out).rstrip() + '\n'


def make(game, output, notes=None):
    """Write index.html and installed-map.md into output and answer with the counts."""
    output = Path(output)
    if output.resolve().is_relative_to(Path(game).resolve()):
        raise ValueError('Choose an output folder outside the game folder')
    found = Map(game, notes or output / NOTES)
    page, text = write_page(found), write_text(found)
    output.mkdir(parents=True, exist_ok=True)
    (output / 'index.html').write_text(page, encoding='utf-8', newline='\n')
    (output / 'installed-map.md').write_text(text, encoding='utf-8', newline='\n')
    return {'ok': True, 'page': str(output / 'index.html'), 'text': str(output / 'installed-map.md'), 'complete': found.complete, 'counts': found.counts,
            'unclear': [i['name'] for i in found.items if i['unclear']], 'missing': {i['name']: i['broken'] for i in found.items if i['broken']},
            'could_go': [dict(name=g['name'], place=g['place'], level=g['level'], bytes=g['bytes']) for g in found.go], 'warnings': found.warnings}
