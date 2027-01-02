"""RePlug: native SDK plugins of an installed game. List, install, remove, and undo either.

plugins list     --game DIR
plugins install  --game DIR PLUGIN.dll [PLUGIN.dll ...]   (prerequisites first; a .zip with plugins works too)
plugins remove   --game DIR NAME.dll [NAME.dll ...]
plugins history  --game DIR
plugins rollback --game DIR --transaction ID
plugins voices   --game DIR NAME.dll [--source DIR]
plugins build    --game DIR NAME.dll [--sdk-source DIR] [--msvc-root DIR] [--windows-sdk-root DIR]   (compiles only)
plugins settings --game DIR NAME.dll KEY=NUMBER [KEY=NUMBER ...]
plugins parts    --game DIR PACK.dll PART=on|off [PART=on|off ...]

Where plugins live, how they are listed and what they must export comes from the game profile
(foundation/runtime_diagnostics/game-profiles.json). Its components say which plugins go in a subfolder and are loaded
by another plugin, which go first in the list.
A plugins/<name>/plugin.json with "binaries" (a folder of RUT) offers its DLLs for install. Its "data" lists the other
files the plugin needs in the game, each {"from": file of RUT, "to": path in the game}; they go in and out with the
first DLL of the plugin. "beside": name instead of "to" puts the file next to that DLL. "make": Python file of RUT
instead of "from" makes the file from the user's own games: its make() returns the bytes, or None when the game it reads
is not there (the plugin installs without).
The plugin loader RUT comes with installs like any plugin. DLLs already in the folder the SDK reads move to the loader's
folder and list in the same change, and a lone one moves back when the loader is removed. A loader from elsewhere stays.
Changes need the game closed and are journaled (universal_transactions.py). <game>/.resource-universal-plugins holds the
journals, the record of what RUT installed and the file each plugin replaced, so a plugin can be removed at any time.

A plugin.json with "parts" is a pack: 1 DLL with the plugins it names inside (foundation/plugin_pack.hpp). It brings the
data files and voices of its parts. Installing it takes out the DLLs its parts are on their own, and those that
"replaces" names, in the same change: the pack takes the place of the first in the list, and a part that was switched
off stays off (plugin_parts.txt beside the DLL). What RUT did not put in comes back when the pack is removed.

A plugin.json with "voices" (a voice line rules file of RUT) speaks with lines ported from the user's own Titanfall 2
(miles_voice_lines.py). They go in after its DLLs and come out with them. Without Titanfall 2 the plugin still installs
and stays silent; "voices" adds the lines later, --source naming a Titanfall 2 folder RUT did not find by itself.
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_scratch  # noqa: E402
import target_games  # noqa: E402


import argparse
import copy
import functools
import contextlib
import json
import os
from pathlib import Path, PureWindowsPath
import importlib.util
import subprocess
import sys
import uuid

from rut_pack import Packed, pack
import universal_mod_packs as packs
from universal_transactions import BACKUP_HELP, Store, asked, sha256 as _sha

ROOT = Path(__file__).resolve().parents[3]
STATE = '.resource-universal-plugins'
SCHEMA = 'resource-universal-plugins-v1'
PROFILES = (Path(__file__).resolve().parents[3] / 'foundation/runtime_diagnostics/game-profiles.json')
BUNDLED = ROOT / 'plugins'
INFO, INFO_FORMAT = 'plugin.json', 'resource-plugin-info-v1'
PART_STATES = 'plugin_parts.txt'  # beside the plugins: "on NAME" or "off NAME" for the parts of packs


HISTORY = Store(f'{STATE}/history', 'plugins-', 'resource-universal-plugins-transaction-v1')


class Refused(ValueError):
    """A change RUT does not make: what happened to which plugin, and why."""

    def __init__(self, plugin, outcome, reason, needs=None):
        """needs: the option of a folder only the user can name."""
        self.title, self.reason, self.plugin, self.needs = f'{plugin} {outcome}', reason, plugin, needs
        super().__init__(f'{self.title}. {reason}')


UNFIT, KEPT_OUT, KEPT_IN = 'does not fit', 'was not installed', 'was not removed'
UNBUILT, UNSET = 'was not built', 'keeps its settings'


class Layout:
    """The plugin folders of one installed game."""

    def __init__(self, game, loader_comes=False):
        """loader_comes: as it is once the plugin loader is in."""
        self.root = Path(game).expanduser().absolute()
        profiles = json.loads(PROFILES.read_text(encoding='utf-8'))
        profile = next((g for g in profiles['games'].values() if (self.root / g['executable']).is_file()), None)
        if profile is None:
            raise ValueError(f'No game RUT knows is installed in {self.root}')
        if not profile.get('pluginDir'):
            raise ValueError('The game profile does not say where plugins live')
        self.game = profile
        self.exports = profile.get('pluginExports') or []
        self.managed = managed = self.root / profile['pluginDir']
        loader = profile.get('pluginLoader')
        self.direct = self.root / loader['dir'] if loader else managed
        self.loader = self.direct / loader['file'] if loader else None
        self.loads_one = bool(loader and loader.get('loadsOne'))
        # Without the loader DLL the listing is never read, so plugins go in the folder the SDK itself loads.
        self.listed = bool(profile.get('pluginListing') and self.loader and (loader_comes or self.loader.is_file()))
        self.folder = managed if self.listed else self.direct
        self.listing = managed / profile['pluginListing'] if self.listed else None
        rows = {k: v for k, v in profiles.get('components', {}).items() if isinstance(v, dict) and v.get('installPath')}
        self.components = {_dll_name(row['installPath']): (key, row) for key, row in rows.items()}
        self.component_files = {key: Path(row['installPath']).name for key, row in rows.items()}
        # {DLL of a pack: its parts}
        self.packs = {_dll_name(i['files'][0]): i['parts'] for i in bundled_plugins()[0] if i.get('parts')}

    def known(self, name):
        """What the profiles say about this plugin and, for a pack, about its parts: [(component, row)]."""
        names = [name, *(part['file'] for part in self.packs.get(name.lower(), []))]
        return [self.components[n.lower()] for n in names if n.lower() in self.components]

    def fits(self, name):
        """A plugin the profiles know goes only in the games that name it; any other one is not RUT's to judge."""
        return all(key in self.game.get('components', []) for key, _ in self.known(name))

    def part_states(self):
        """{part without .dll: on} as plugin_parts.txt beside the plugins says."""
        path, result = self.folder / PART_STATES, {}
        for line in path.read_text(encoding='utf-8-sig').splitlines() if path.is_file() else []:
            words = line.split('#')[0].split(None, 1)
            if len(words) == 2 and words[0] in ('on', 'off'):
                result[_part_name(words[1])] = words[0] == 'on'
        return result

    def file(self, name):
        """The DLL in the game that has this plugin: its own, or the pack it is in."""
        own = self.target(name)
        return own if own.is_file() else self.target(self.carrier(name) or name)

    def carrier(self, name):
        """The pack in the game that has this plugin inside and runs it, or None."""
        states = None
        for pack_name, parts in self.packs.items():
            part = next((p for p in parts if p['file'].lower() == name.lower()), None)
            if part and self.loads(pack_name):
                states = self.part_states() if states is None else states
                if states.get(_part_name(name), part['on']):
                    return pack_name
        return None

    def is_loader(self, name):
        return self.loader is not None and name.lower() == self.loader.name.lower()

    def lists(self, name):
        """The plugin loader reads this name from its list."""
        return self.listed and not self.is_nested(name) and not self.is_loader(name)

    def lists_first(self, name):
        return any(row.get('listFirst') for _, row in self.known(name))

    def target(self, name):
        if self.is_loader(name):
            return self.loader
        known = self.components.get(name.lower())
        return self.folder / (known[1]['installPath'] if known else name)

    def is_nested(self, name):
        """Loaded by another plugin, so neither the SDK nor the list knows it."""
        known = self.components.get(name.lower())
        return known is not None and not known[1].get('listed')

    def nested(self):
        return [self.target(name) for name in self.components if self.is_nested(name) and self.fits(name)]

    def needs(self, name):
        inside = {part['file'].lower() for part in self.packs.get(name.lower(), [])}
        found = (self.component_files[key] for _, row in self.known(name) for key in row.get('needs', []))
        return [file for file in dict.fromkeys(found) if file.lower() not in inside]

    def loads(self, name):
        if not self.target(name).is_file():
            return self.carrier(name) is not None
        return not self.lists(name) or name.lower() in {line.lower() for line in self.active()}

    def rel(self, path):
        return path.relative_to(self.root).as_posix()

    def direct_plugins(self):
        return sorted(p.name for p in self.direct.glob('*.dll')) if self.direct.is_dir() else []

    def listing_text(self):
        if not self.listing or not self.listing.is_file():
            return ''
        return self.listing.read_bytes().decode('utf-8')

    def active(self):
        lines = (line.strip() for line in self.listing_text().lstrip('\ufeff').splitlines())
        return [line for line in lines if line and not line.startswith('#')]


def read_info(path):
    """The label, description and DLL names a plugin folder gives of itself. Read once for each state of the file and of its parts."""
    path = Path(path)

    def stamps(path):
        stat = path.stat()
        try:
            parts = [entry['plugin'] for entry in json.loads(path.read_text(encoding='utf-8-sig')).get('parts', [])]
            return ((str(path), stat.st_size, stat.st_mtime_ns), *(row for name in parts for row in stamps(path.parent.parent / name / path.name)))
        except (ValueError, TypeError, KeyError, AttributeError):
            return ((str(path), stat.st_size, stat.st_mtime_ns),)  # the reader below says what is wrong with it
    return copy.deepcopy(_read_info(path, stamps(path)))


@functools.lru_cache(256)
def _read_info(path, _stamps):
    try:
        value = json.loads(path.read_text(encoding='utf-8-sig'))
    except ValueError as error:
        raise ValueError(f'{path} is not valid JSON: {error}') from error
    if not isinstance(value, dict) or value.get('format') != INFO_FORMAT:
        raise ValueError(f'{path} is not in the format {INFO_FORMAT}')
    for key in ('label', 'about'):
        if not isinstance(value.get(key), str) or not value[key].strip():
            raise ValueError(f'{path} has no {key}')
    files = value.get('files')
    if not isinstance(files, list) or not all(isinstance(f, str) and f.lower().endswith('.dll') for f in files):
        raise ValueError(f'{path} does not list its DLL files')
    binaries = value.get('binaries')
    if binaries is not None and not (isinstance(binaries, str) and (ROOT / binaries).resolve().is_relative_to(ROOT)):
        raise ValueError(f'{path} has a binaries folder that is not inside RUT')
    voices = value.get('voices')
    if voices is not None and not (
        isinstance(voices, str) and files and (ROOT / voices).resolve().is_relative_to(ROOT)
    ):
        raise ValueError(f'{path} needs a DLL and a voice rules file that is inside RUT')
    replaces = value.get('replaces', [])
    if not isinstance(replaces, list) or not all(isinstance(f, str) and f == PureWindowsPath(f).name for f in replaces):
        raise ValueError(f'{path} does not list the DLL names it replaces')
    parts, data = [], _read_data(path, value)
    for entry in value.get('parts', []):
        part = read_info(path.parent.parent / entry['plugin'] / path.name)
        if len(part['files']) != 1 or not files:
            raise ValueError(f"{path} has the part {entry['plugin']}, and the two are not 1 DLL each")
        data += [dict(d, part=part['label']) for d in part['data']]
        row = dict(id=entry['plugin'], label=part['label'], file=part['files'][0], on=entry.get('on', True))
        parts.append(dict(row, voices=part['voices']))
    return dict(
        label=value['label'],
        about=value['about'],
        files=files,
        binaries=binaries,
        voices=voices,
        data=data,
        parts=parts,
        replaces=replaces,
    )


def _part_name(name):
    """A part as plugin_parts.txt names it: its own DLL, with or without the ending."""
    name = _dll_name(name.strip())
    return name[:-4] if name.endswith('.dll') else name


def _voice_rules(info):
    """The voice rules of a plugin and its parts."""
    rows = [info.get('voices'), *(part['voices'] for part in info.get('parts', []))]
    return list(dict.fromkeys(rules for rules in rows if rules))


def _read_data(path, value):
    data = value.get('data', [])
    if not isinstance(data, list) or not all(
        isinstance(d, dict)
        and all(
            len(given := [d[k] for k in pair if k in d]) == 1 and isinstance(given[0], str) and given[0].strip()
            for pair in (('from', 'make'), ('to', 'beside'))
        )
        for d in data
    ):
        raise ValueError(f'{path} does not give "from" or "make", and "to" or "beside", for each data file')
    if data and not value['files']:
        raise ValueError(f'{path} has data files but no DLL to install them with')
    targets, result = set(), []
    for entry in data:
        source, given = entry.get('from', entry.get('make')), entry.get('to', entry.get('beside'))
        if not (ROOT / source).resolve().is_relative_to(ROOT):
            raise ValueError(f'{path} has a data file that is not inside RUT: {source}')
        to = PureWindowsPath(given)
        if to.anchor or '..' in to.parts or not to.parts or to.parts[0].lower() == STATE:
            raise ValueError(f'{path} has a data file that does not go in the game folder: {given}')
        if to in targets:
            raise ValueError(f'{path} names the data file {given} twice')
        targets.add(to)
        result.append(dict(source=ROOT / source, to=to.as_posix(), make='make' in entry, beside='beside' in entry))
    return result


def bundled_plugins():
    """What the plugins that come with RUT say about themselves, and why any of them could not be read."""
    plugins, problems = [], []
    for path in sorted(BUNDLED.glob('*/' + INFO)):
        try:
            plugins.append(dict(id=path.parent.name, **read_info(path)))
        except (OSError, ValueError) as error:
            problems.append(f'A plugin description could not be read: {error}')
    return sorted(plugins, key=lambda p: p['label'].lower()), problems


def _built(files, folder):
    return {_dll_name(f): ROOT / folder / f for f in files if (ROOT / folder / f).is_file()} if folder else {}


def _diagnostics():
    """The build and settings of the plugins whose source comes with RUT."""
    if str(ROOT) not in sys.path:
        sys.path.append(str(ROOT))
    from foundation.runtime_diagnostics import runtime_diagnostics

    return runtime_diagnostics


def _component(name):
    """(tool, component) of a plugin RUT compiles from source, or (tool, None)."""
    tool = _diagnostics()
    return tool, next((key for key, row in tool.COMPONENTS.items() if row[2].lower() == _dll_name(name)), None)


def _can_build(files, folder):
    """RUT has the source of every DLL and compiles it to the folder the plugin is installed from."""
    if not files or not folder:
        return False
    for name in files:
        tool, key = _component(name)
        if not key or (ROOT / folder).resolve() != tool.ROOT / 'build':
            return False
        source, main_file, _ = tool.COMPONENTS[key]
        if not any((f / main_file).is_file() for f in tool.rut_paths.folders(source)):
            return False
    return True


def build(game, names, folders):
    """Compile plugins that come with RUT as source. The game is not changed."""
    from plugin_scaffold import Refused as NoSdk, find_sdk

    layout, built = Layout(game), []
    for name in names:
        info = next((i for i in bundled_plugins()[0] if _dll_name(name) in map(_dll_name, i['files'])), None)
        if not info or not _can_build([name], info['binaries']):
            raise Refused(name, UNBUILT, 'RUT has no source for it.')
        tool, key = _component(name)
        asked = {k: folders.get(k) for k in ('sdk_source', 'msvc_root', 'windows_sdk_root')}
        try:
            asked['sdk_source'] = find_sdk(asked['sdk_source'] or tool.config().get('sdk_source'), layout.root)
            with contextlib.redirect_stdout(sys.stderr):
                tool.build(argparse.Namespace(component=key, out=None, windows_sdk_version=None, **asked))
        except NoSdk as error:
            raise Refused(info['label'], UNBUILT, error.row['reason'], 'sdk-source') from error
        except (ValueError, OSError, RuntimeError) as error:
            raise Refused(info['label'], UNBUILT, str(error), getattr(error, 'needs', None)) from error
        tool.configure(asked)
        built.append(dict(name=name, label=info['label']))
    return dict(ok=True, built=built)


def _settings_of(layout, name):
    """The settings a plugin keeps in the game, named and bounded by the profile; None when it has none."""
    known = layout.components.get(name.lower())
    if not known or not known[1].get('settings'):
        return None
    key, row = known
    _, values = _diagnostics().read_settings(layout.root, key)
    out = []
    for setting, (low, high) in row['settings'].items():
        label = row.get('settingLabels', {}).get(setting, setting)
        choices = label['choices'] if isinstance(label, dict) else []
        if isinstance(values.get(setting), int):
            out.append(dict(key=setting, label=label['label'] if choices else label, choices=choices,
                            low=low, high=high, value=int(values[setting])))
    return out


def set_settings(game, name, assignments):
    layout = Layout(game)
    if _settings_of(layout, name) is None:
        raise Refused(name, UNSET, 'It has no settings file.')
    if _running(layout.root):
        raise Refused(name, UNSET, 'The game is running and writes its own settings when it closes. Close it first.')
    tool = _diagnostics()
    game_id = next(k for k, g in tool.GAMES.items() if g['executable'] == layout.game['executable'])
    component = layout.components[name.lower()][0]
    with contextlib.redirect_stdout(sys.stderr):
        tool.settings(argparse.Namespace(game=game_id, game_root=layout.root, component=component, values=assignments))
    return dict(ok=True, settings=_settings_of(layout, name))


def _foreign_loader(layout):
    """There is a plugin loader that neither RUT nor the standalone installer put in."""
    if not layout.loader or not layout.loader.is_file() or layout.loader.name.lower() in _receipt(layout):
        return False
    return layout.rel(layout.loader).lower() not in _installer_files(layout)


def _offer(layout, bundled):
    """Give each plugin that comes with RUT the DLLs to install for it, prerequisites first; none when it cannot be."""
    built = {}
    for info in bundled:
        folder = info.pop('binaries')
        found = _built(info['files'], folder)
        info['not_built'] = bool(folder) and len(found) < len(info['files'])
        info['can_build'] = _can_build(info['files'], folder)
        built.update(found)

    def collect(name, into, asked=()):
        """Add the DLL and what it needs. False when one of them is not there or not for this game."""
        key = _dll_name(name)
        if key in asked or not layout.fits(name) or key not in built:
            return False
        for need in layout.needs(name):
            if not layout.loads(need) and not collect(need, into, (*asked, key)):
                return False
        if str(built[key]) not in into:
            into.append(str(built[key]))
        return True

    for info in bundled:
        sources = []
        have_data = all(d['source'].is_file() for d in info.pop('data', []) if 'part' not in d)
        whole = have_data and bool(info['files']) and all([collect(f, sources) for f in info['files']])
        info['sources'] = sources if whole else []
        if any(layout.is_loader(f) for f in info['files']) and _foreign_loader(layout):
            info['sources'] = []
    # A plugin inside a pack that can be installed comes with that pack: who asks for it gets the pack.
    for info in bundled:
        held = next((b for b in bundled if info.get('id') in [p['id'] for p in b.get('parts', [])] and b['sources']), None)
        if held:
            info.update(pack=held['files'][0], sources=list(held['sources']), not_built=False, can_build=False)


def _dll_name(name):
    return name.replace('\\', '/').rsplit('/', 1)[-1].lower()


def _receipt(layout):
    path = layout.root / STATE / 'installed.json'
    if not path.is_file():
        return {}
    value = json.loads(path.read_text(encoding='utf-8'))
    if value.get('schema') != SCHEMA:
        raise ValueError('The plugin install record is not one RUT can read: ' + str(path))
    for plugin in value['plugins'].values():
        plugin.setdefault('data', [])  # records from before plugins had data files
        for row in (plugin, *plugin['data']):
            if row['original'] and Path(row['original']['file']).name != row['original']['file']:
                raise ValueError('The plugin install record names an unsafe backup: ' + str(path))
    return value['plugins']


def _installer_record(layout):
    """The record of the standalone plugin installer: its path and content."""
    record = layout.root / '.resource-plugin-installer/installed.json'
    return record, json.loads(record.read_text(encoding='utf-8-sig')) if record.is_file() else {}


def _installer_key(row):
    return row['Target'].replace('\\', '/').lower()


def _installer_files(layout):
    """Files of the standalone plugin installer by lower-case path: the hash it installed, when recorded."""
    return {_installer_key(f): f.get('InstalledHash') for f in _installer_record(layout)[1].get('Files', [])}


def _update_installer(layout, txn, taken, moved):
    """RUT owns what it installs over: the standalone installer forgets those files and follows the moved ones."""
    record, value = _installer_record(layout)
    files = [f for f in value.get('Files', []) if _installer_key(f) not in taken]
    files = [dict(f, Target=moved.get(_installer_key(f), f['Target'])) for f in files]
    if files != value.get('Files', []):
        body = json.dumps(dict(value, Files=files), indent=2, ensure_ascii=False) + '\n'
        txn.change(layout.rel(record), body.encode('utf-8'), edited=True)


def _use(*folders):
    """Tools of other modules import their own siblings by name, so their folders go on the path."""
    for folder in folders:
        path = str(ROOT / folder)
        if path not in sys.path:
            sys.path.append(path)


def _check_plugin(layout, source):
    # The PE export reader ReAudition checks Miles with.
    _use('modules/ReAudition/audio_authoring')
    from miles_s3_mod import _pe_image

    if source.suffix.lower() != '.dll' or not source.is_file():
        raise Refused(source.name, UNFIT, 'It is not a DLL file.')
    try:
        exports, _ = _pe_image(source)
        with source.open('rb') as stream:
            stream.seek(0x3C)
            stream.seek(int.from_bytes(stream.read(4), 'little') + 4)
            if stream.read(2) != b'\x64\x86':  # IMAGE_FILE_MACHINE_AMD64
                raise ValueError('it is built for another processor type')
    except Exception as error:
        raise Refused(source.name, UNFIT, f'It is not a 64-bit Windows DLL: {error}') from error
    missing = [name for name in layout.exports if name not in exports]
    if missing:
        raise Refused(source.name, UNFIT, 'It does not export ' + ', '.join(missing) + '.')
    if not layout.fits(source.name):
        raise Refused(source.name, UNFIT, f"It is not made for {layout.game['label']}.")
    # A DLL that shares its name with one of the game's or the SDK's own is not a plugin.
    for folder in {layout.root, *layout.direct.parents} - set(layout.root.parents):
        if (folder / source.name).is_file():
            raise Refused(source.name, KEPT_OUT, 'It is a file of the game or its SDK; RUT does not replace those.')
    if layout.is_loader(source.name):
        if _foreign_loader(layout):
            raise Refused(source.name, KEPT_OUT, 'The game already has a plugin loader from elsewhere; RUT keeps that one.')
        info = _bundled(source.name)
        own = _built(info['files'], info['binaries']).get(source.name.lower()) if info else None
        if own is None or _sha(own) != _sha(source):
            raise Refused(source.name, KEPT_OUT, 'It is not the plugin loader that comes with RUT.')


def _write_receipt(txn, plugins):
    body = json.dumps(dict(schema=SCHEMA, plugins=plugins), indent=2, ensure_ascii=False) + '\n'
    txn.change(f'{STATE}/installed.json', body.encode('utf-8') if plugins else None, edited=True)


def _write_listing(layout, txn, add=(), drop=(), swap=None):
    """Add or drop active lines; comments, order and every other line stay as they are. What the profile lists first
    goes above every other plugin. swap: {old name: names that take its place}. A list left with nothing in it is
    deleted."""
    text = layout.listing_text()
    mark, body = ('\ufeff', text[1:]) if text.startswith('\ufeff') else ('', text)
    ending = '\r\n' if '\r\n' in text else '\n'
    first = [name for name in add if layout.lists_first(name)]
    gone = {name.lower() for name in (*drop, *first)}
    lines = []
    came = {line.strip().lower() for line in body.splitlines()} - set(swap or {})
    for line in body.splitlines(keepends=True):
        name = line.strip().lower()
        if name in (swap or {}):
            new = [n for n in swap[name] if n.lower() not in came | gone]
            came |= {n.lower() for n in new}
            lines += [n + ending for n in new]
        elif name not in gone:
            lines.append(line)
    if add and lines and not lines[-1].endswith('\n'):
        lines[-1] += ending
    active = (at for at, line in enumerate(lines) if line.strip() and not line.strip().startswith('#'))
    top = next(active, len(lines))
    lines[top:top] = [name + ending for name in first]
    lines += [name + ending for name in add if name not in first]
    body = mark + ''.join(lines) if lines else ''
    if body != text:
        txn.change(layout.rel(layout.listing), body.encode('utf-8') if body else None, edited=True)


def _files_with(folder, names):
    """The plugins of a folder with what goes with them: files named after one, and the DLLs in subfolders."""
    if not folder.is_dir():
        return []
    stems = tuple(Path(name).stem.lower() + '.' for name in names)
    own = [p for p in folder.iterdir() if p.is_file() and p.name.lower().startswith(stems)] if stems else []
    return own + [p for p in folder.rglob('*.dll') if p.parent != folder and p.is_file()]


def _moves(layout, names, source, target):
    """{file: its new place} to load these plugins from the other plugin folder."""
    packed = [name for name in names if name.lower() in layout.packs]
    inside = [part['file'] for name in packed for part in layout.packs[name.lower()]]
    names = [*names, *inside, *([PART_STATES] if packed else [])]
    result = {path: target / path.relative_to(source) for path in _files_with(source, names)} if names else {}
    for path, new in result.items():
        if new.is_file() and _sha(new) != _sha(path):
            raise Refused(path.name, KEPT_OUT, f'{layout.rel(target)} already has a different file of that name.')
    return result


def _move(layout, txn, moves, owned, listed):
    """Move plugin files and what RUT recorded about them. Returns {old path: new path}."""
    moves = {path: new for path, new in moves.items() if path.is_file()}  # some may leave in this change
    for path, new in moves.items():
        if not new.is_file():
            txn.change(layout.rel(new), source=path)
        txn.change(layout.rel(path), edited=True)
    paths = {layout.rel(path).lower(): layout.rel(new) for path, new in moves.items()}
    for plugin in owned.values():
        if plugin['path'].lower() in paths:
            # What it replaced was loaded too, so its line stays when RUT's file goes.
            plugin['listed'] = listed and not layout.is_nested(plugin['name']) and not plugin['original']
        for row in (plugin, *plugin['data']):
            row['path'] = paths.get(row['path'].lower(), row['path'])
    return paths


def _running(root):
    """Whether a program of the game folder runs. Raises RuntimeError when Windows does not tell."""
    from universal_map_delivery_run import _game_closed as closed

    if os.name != 'nt':
        raise RuntimeError('RUT can check for a running game on Windows only')
    try:
        closed(root)
    except ValueError:
        return True
    except subprocess.SubprocessError as error:
        raise RuntimeError(f'Could not establish whether the game is closed: {error}') from error
    return False


def _game_closed(game):
    from universal_map_delivery_run import GameRunning

    if _running(game):
        raise GameRunning('The game is running. Close it to install, remove or roll back plugins.')


def _bundled(name):
    """What RUT says about the plugin whose first DLL this is, or None."""
    for info in bundled_plugins()[0]:
        if info['files'] and _dll_name(info['files'][0]) == name.lower():
            return info
    return None


def _data_files(layout, name):
    """The data files RUT has for the plugin this DLL belongs to; they go with the first DLL it lists."""
    info = _bundled(name)
    folder = layout.rel(layout.target(name).parent)
    rows = [dict(d, to=f"{folder}/{d['to']}" if d['beside'] else d['to']) for d in info['data']] if info else []
    held = packs.inside(packs.mods_folder(layout.root))  # a pack that was copied from another game holds these mods already
    return [row for row in rows if not any(Path(layout.root, row['to']).is_relative_to(packs.mods_folder(layout.root) / part) for part in held)]


def _make_data(name, data, work):
    """Run what makes data files. Without a result the plugin goes in without the file, or keeps the one it has."""
    notes = []
    for entry in data:
        # The other parts of a pack do not wait for a file of 1 of them.
        if 'part' in entry and not entry['source'].is_file():
            missing = entry['source'].relative_to(ROOT).as_posix()
            notes.append(dict(plugin=entry['part'], detail=f"It was installed without {entry['to']}: RUT does not have {missing}."))
            entry['source'] = None
            continue
        if not entry['make']:
            continue
        script, entry['source'] = entry['source'], None
        try:
            spec = importlib.util.spec_from_file_location('rut_plugin_data_' + script.stem, script)
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            with contextlib.redirect_stdout(sys.stderr):
                body = module.make()
            detail = getattr(module, 'WITHOUT', '')
        except Exception as error:  # the user's own game files may be damaged; the plugin works without them
            body, detail = None, str(error)
        if body is None:
            notes.append(dict(plugin=name, detail=f"{Path(entry['to']).name} was not made. {detail}".strip()))
        else:
            entry['source'] = Path(work) / uuid.uuid4().hex
            entry['source'].write_bytes(body)
    return notes


def _voice_tool():
    _use('modules/ReAudition/audio_authoring', 'modules/RePort/porting')
    import miles_voice_lines
    import port_sounds

    return miles_voice_lines, port_sounds


def _voice_source(source=None):
    """The Titanfall 2 voice bank in the folder given, or else of an installed game; None when there is none."""
    root, bank = _voice_tool()[1].source_install([source] if source else [])
    if source and bank is not None:
        given = Path(source).resolve()
        if root not in (given, *given.parents):
            return None  # the search went on to another install
    return bank


def _voices_present(root, rules):
    tool = _voice_tool()[0]
    return packs.real(root, tool.load_rules(ROOT / rules)['install']['manifest']).is_file()


def _add_voices(root, rules, source=None, ahead=None):
    """Port the lines into the game. Says what happened and never raises: a plugin without voices still works."""
    try:
        tool = _voice_tool()[0]
        bank = _voice_source(source)
        if bank is None:
            where = 'No Titanfall 2 voice lines are in that folder.' if source else 'Titanfall 2 was not found.'
            kept = _voices_present(root, rules)
            detail = 'The voices added earlier stay.' if kept else 'The plugin works, its characters stay silent.'
            return dict(status='kept' if kept else 'no-source', detail=f'{where} {detail}')
        with contextlib.redirect_stdout(sys.stderr):  # the result of this program is what it prints
            made = ahead.voices(ROOT / rules, bank) if ahead else None
            result = tool.install(made, ROOT / rules, game=root) if made else tool.deliver(rules_path=ROOT / rules, bank=bank, game=root)
        if result['status'] != 'installed':
            return dict(status='failed', detail=result['status'])
        return dict(status='installed', detail=f"{result['eventsPacked']} voice lines from Titanfall 2 were added.")
    except Exception as error:  # whatever goes wrong here, the plugin change before it stands
        return dict(status='failed', detail=f'The voice lines were not added: {error}')


def _remove_voices(root, rules):
    try:
        if not _voices_present(root, rules):
            return None
        with contextlib.redirect_stdout(sys.stderr):
            _voice_tool()[0].uninstall(ROOT / rules, root)
        return dict(status='removed', detail='The voice lines were removed.')
    except Exception as error:
        return dict(status='failed', detail=f'The voice lines were not removed: {error}')


def voices_misfit(root):
    """Whether a voice bank in the game has its plays as another build of the game reads them (bank_states.misfit()):
    it was made before RUT wrote banks for the build they are placed in, or the game's build changed under it."""
    root = Path(root)
    tool = _voice_tool()[0]
    import bank_states
    import mod_banks

    ship = root / mod_banks.SHIP
    own = bank_states.game_layout(ship) if ship.is_dir() else None
    for info in bundled_plugins()[0]:
        for rules in _voice_rules(info):
            manifest = packs.real(root, tool.load_rules(ROOT / rules)['install']['manifest'])
            if not manifest.is_file():
                continue
            for name in json.loads(manifest.read_text(encoding='utf-8')).get('banks', ()):
                if (bank := ship / f'{name}.mbnk').is_file() and bank_states.is_authored(bank) and bank_states.misfit(bank, own):
                    return True
    return False


def voices_to_make(root, brought=(), again=True):
    """[(label of the plugin, rules)] of the voices that refresh_voices() makes."""
    named = {rules: info['label'] for info in bundled_plugins()[0] for rules in _voice_rules(info)}
    return [(label, rules) for rules, label in named.items() if rules in brought or again and _voices_present(root, rules)]


def refresh_voices(root, brought=(), again=True, ahead=None):
    """Make the voices that are in the game again, for a changed sound project. Who installed the plugin does not matter.
    brought: rules of voices that come in now. again: also make those that are there. ahead: merge_ahead.Ahead with voices made before."""
    root = Path(root)
    return [dict(plugin=label, **done) for label, rules in voices_to_make(root, brought, again) if (done := _add_voices(root, rules, ahead=ahead))]


def _sync_voices(root, before, after):
    """Voices follow their plugin: add them for one that came in, take them out for one that left."""
    infos = {key: _bundled(key) for key in before | after}
    had, have = (
        {rules: infos[key]['label'] for key in keys if infos[key] for rules in _voice_rules(infos[key])}
        for keys in (before, after)
    )
    results, here = [], packs._redeploy().open_batch(root)
    for rules in sorted(had.keys() ^ have.keys()):
        if here:
            here.note_voices(rules, rules in have)
            if rules in have:
                continue  # made once at the end, for the sound project as the mods of the batch leave it
        done = _add_voices(root, rules) if rules in have else _remove_voices(root, rules)
        if done:
            results.append(dict(plugin=have.get(rules) or had[rules], **done))
    return results


@packs.on_parts
def voices(game, names, source=None):
    """Add the voices of installed plugins, or add them again."""
    layout = Layout(game)
    owned = _receipt(layout)
    chosen = []
    for name in names:
        info = _bundled(name)
        if not info or not _voice_rules(info):
            raise ValueError(f'{name} has no voices.')
        if name.lower() not in owned:
            raise ValueError(f'Install {name} first.')
        chosen.append(info)
    _game_closed(layout.root)
    results = [
        dict(plugin=i['label'], **_add_voices(layout.root, rules, source)) for i in chosen for rules in _voice_rules(i)
    ]
    return dict(ok=True, voices=results, restart_required=True)


class _Leaving:
    """The DLLs that go because a pack with the same plugins inside comes: {lower-case name: its receipt row or None}."""

    def __init__(self, layout, source, owned):
        info = _bundled(source.name) or {}
        self.parts = info.get('parts', [])
        names = [*(part['file'] for part in self.parts), *info.get('replaces', [])]
        self.listed = {name.lower() for name in layout.active()} if layout.listed else None
        self.rows, self.paths, self.nested = {}, {}, set()
        for name in names:
            key, row = name.lower(), owned.get(name.lower())
            path = layout.root / row['path'] if row else layout.target(name)
            if row or path.is_file() or key in (self.listed or ()):
                self.rows[key], self.paths[key] = row, path
            if layout.is_nested(name) and all(layout.loads(other) for other in layout.needs(name)):
                self.nested.add(key)
            if row and path.is_file() and _sha(path) != row['sha256']:
                raise Refused(name, KEPT_IN, 'It was changed after RUT installed it; restore that file first.')
            if row and (problem := _backup_problem(layout, row)):
                raise Refused(name, KEPT_IN, problem)

    def was_on(self, key):
        # A nested plugin is not in the list: it was on when the plugins that load it were.
        return self.paths[key].is_file() and (self.listed is None or key in self.listed or key in self.nested)

    def states(self):
        """{part: on} for the parts that were there on their own."""
        return {_part_name(key): self.was_on(key) for part in self.parts if (key := part['file'].lower()) in self.rows}

    def data(self):
        return [data for row in self.rows.values() if row for data in row['data']]

    def take_out(self, layout, txn):
        """Delete them. Returns what has to come back when the pack is removed: the files RUT did not put in."""
        kept = []
        for key, path in self.paths.items():
            row, back, on = self.rows[key], None, self.was_on(key)
            if row:
                back = row['original']
            elif path.is_file():
                back = _keep(layout, txn, path)
            if path.is_file():
                txn.change(layout.rel(path), edited=not row)
            if back:
                name = row['name'] if row else path.name
                kept.append(dict(name=name, path=layout.rel(path), original=back, listed=on and key not in self.nested))
        return kept


def _write_states(layout, txn, parts, states):
    """Write these parts as on or off in plugin_parts.txt; None takes the line out, and every other line stays. A part
    gets a line only when it is not what its pack does without one."""
    path = layout.folder / PART_STATES
    text = path.read_text(encoding='utf-8-sig') if path.is_file() else ''
    usual = {_part_name(part['file']): (part['on'], _part_stem(part['file'])) for part in parts}
    lines = []
    for line in text.splitlines():
        words = line.split('#')[0].split(None, 1)
        if len(words) != 2 or _part_name(words[1]) not in states:
            lines.append(line)
    lines += [
        f"{'on' if on else 'off'} {usual[name][1]}" for name, on in states.items() if on is not None and on != usual[name][0]
    ]
    body = ''.join(line + '\n' for line in lines)
    if body != text:
        txn.change(layout.rel(path), body.encode('utf-8') if body else None, edited=True)


def _part_stem(name):
    return name[:-4] if name.lower().endswith('.dll') else name


def set_parts(game, name, assignments):
    """Switch parts of an installed pack on or off."""
    layout = Layout(game)
    parts = layout.packs.get(name.lower())
    if not parts or not layout.target(name).is_file():
        raise Refused(name, UNSET, 'It is not a plugin with parts that is in the game.')
    known, states = {_part_name(part['file']): part for part in parts}, {}
    for text in assignments:
        part, _, value = text.partition('=')
        if _part_name(part) not in known or value.lower() not in ('on', 'off'):
            raise Refused(name, UNSET, f'{text} is not PART=on or PART=off. Its parts: ' + ', '.join(known) + '.')
        states[_part_name(part)] = value.lower() == 'on'
    now = {_part_name(part['name']): part['on'] for part in _parts_of(layout, name)}
    states = {part: on for part, on in states.items() if now[part] != on}
    if not states:
        return dict(ok=True, parts=_parts_of(layout, name), transaction=None, restart_required=False)
    _game_closed(layout.root)
    with HISTORY.begin(layout.root, 'parts', f"{name}: {', '.join(assignments)}") as txn:
        _write_states(layout, txn, parts, states)
    return dict(ok=True, parts=_parts_of(layout, name), transaction=txn.id, restart_required=True)


def _parts_of(layout, name):
    """The parts of a pack with whether each is on, for the list; None for any other plugin."""
    parts = layout.packs.get(name.lower())
    if not parts:
        return None
    states = layout.part_states()
    return [
        dict(name=part['file'], label=part['label'], on=states.get(_part_name(part['file']), part['on'])) for part in parts
    ]


def _hand_over(layout, names, data, owned):
    """What moves from the record of 1 plugin of this change to that of another, because a part left its pack and is a
    plugin of its own now: {lower-case name: (its data rows, the file that was in the place of its DLL or None)}."""
    places = {layout.rel(layout.target(name)).lower(): name for name in names}
    wants = {entry['to'].lower(): name for name in names for entry in data[name]}
    rows, originals = {name: [] for name in names}, {}
    for name in names:
        if not (row := owned.get(name)):
            continue
        stays = []
        for entry in row['data']:
            taker = wants.get(entry['path'].lower(), name)
            (stays if taker == name else rows[taker]).append(entry)
        row['data'] = stays
        for entry in row.get('replaced', []):
            if (taker := places.get(entry['path'].lower(), name)) != name:
                originals[taker] = entry['original']
        if 'replaced' in row:
            row['replaced'] = [e for e in row['replaced'] if places.get(e['path'].lower(), name) == name]
    return {name: (rows[name], originals.get(name)) for name in names}


def _check_data(layout, name, data, owned, leaving, handed=()):
    """Refuse when a data file is not there to install, or its place holds something RUT may not replace."""
    key = name.lower()
    others = {
        row['path'].lower()
        for other, plugin in owned.items()
        for row in (plugin, *plugin['data'])
        if other != key and other not in leaving.rows
    }
    recorded = {row['path'].lower(): row for row in [*handed, *leaving.data(), *owned.get(key, {}).get('data', [])]}
    wanted = {entry['to'].lower(): entry for entry in data}
    for path, entry in wanted.items():
        if entry['source'] and not entry['source'].is_file():
            raise Refused(name, KEPT_OUT, f"RUT does not have its file {entry['source'].relative_to(ROOT).as_posix()}.")
        if path in others:
            raise Refused(name, KEPT_OUT, f"{entry['to']} belongs to another plugin.")
        if (layout.root / entry['to']).is_dir():
            raise Refused(name, KEPT_OUT, f"{entry['to']} is a folder in the game.")
    for path, row in recorded.items():
        target = layout.root / row['path']
        source = wanted[path]['source'] if path in wanted else None
        same = (row['sha256'], _sha(source)) if source else (row['sha256'],)
        if target.is_file() and _sha(target) not in same:
            raise Refused(
                name, KEPT_OUT, f"{row['path']} was changed after RUT installed it; restore that file first."
            )
        if path not in wanted and (problem := _backup_problem(layout, row)):
            raise Refused(name, KEPT_OUT, problem)


def _keep(layout, txn, target):
    """Keep a compressed copy of a file RUT did not install, for the day the plugin in its place is removed."""
    digest = _sha(target)
    with rut_scratch.TemporaryDirectory(prefix='plugins-', dir=rut_paths.WORKSPACE) as work:
        copy = pack(target, Path(work) / uuid.uuid4().hex, digest, os.cpu_count()).path
        txn.change(f"{STATE}/original/{copy.name}", source=copy)
        return dict(sha256=digest, file=copy.name)


def _put(layout, txn, target, source, row):
    """Install a file. What it replaces is kept once: when RUT has no record of the file yet."""
    original = row['original'] if row else None
    if not row and target.is_file():
        original = _keep(layout, txn, target)
    txn.change(layout.rel(target), source=source, edited=not row)
    return original


def _put_data(layout, txn, data, rows):
    recorded = {row['path'].lower(): row for row in rows}
    result = []
    for entry in data:
        target, row = layout.root / entry['to'], recorded.pop(entry['to'].lower(), None)
        if entry['source'] is None:  # it could not be made this time
            result += [row] if row else []
            continue
        original = _put(layout, txn, target, entry['source'], row)
        result.append(dict(path=entry['to'], sha256=_sha(target), original=original))
    for row in recorded.values():  # an earlier version of the plugin had these
        _take_out(layout, txn, row)
    return result


def _take_out(layout, txn, row):
    """Delete an installed file, or put back the one it replaced."""
    if row['original']:
        backup = _original(layout, row)
        txn.change(row['path'], source=backup)
        txn.change(layout.rel(getattr(backup, 'path', backup)))
    else:
        txn.change(row['path'])


@packs.on_parts
def install(game, sources):
    layout = Layout(game)
    sources = [Path(s).expanduser().resolve() for s in sources]
    names = [s.name.lower() for s in sources]
    if len(set(names)) != len(names):
        raise ValueError('The same plugin name is given twice')
    for source in sources:
        _check_plugin(layout, source)
    before = layout
    if any(layout.is_loader(name) for name in names):
        layout = Layout(game, loader_comes=True)
    with rut_scratch.TemporaryDirectory(prefix='plugins-', dir=rut_paths.WORKSPACE) as work:
        return _install(before, layout, sources, work)


def _install(before, layout, sources, work):
    names = [s.name.lower() for s in sources]
    owned = _receipt(layout)
    direct = [n for n in layout.direct_plugins() if not layout.is_loader(n)] if layout.listed and not before.listed else []
    moves = _moves(layout, direct, layout.direct, layout.managed)
    claimed, data, leaving = set(), {}, {}  # claimed: what the plugins of this change put in the game
    for source in sources:
        key, target = source.name.lower(), layout.target(source.name)
        for need in layout.needs(source.name):
            if need.lower() not in names and not layout.loads(need) and not before.loads(need):
                raise Refused(source.name, KEPT_OUT, f'It needs {need}, which the game does not load. Install that first.')
        row = owned.get(key)
        there = layout.root / row['path'] if row else target
        if row and there.is_file() and _sha(there) not in (row['sha256'], _sha(source)):
            raise Refused(
                source.name, KEPT_OUT, 'The installed file was changed after RUT installed it; restore that file first.'
            )
        held = next((n for n in names if key in [p['file'].lower() for p in layout.packs.get(n, [])]), None)
        if held := held or layout.carrier(source.name):
            raise Refused(
                source.name, KEPT_OUT, f'It is inside {held} already. Switch it off there first to use it on its own.'
            )
        leaving[key] = _Leaving(before, source, owned)
        data[key] = _data_files(layout, source.name)
        for path in (layout.rel(target), *(entry['to'] for entry in data[key])):
            if path.lower() in claimed:
                raise Refused(source.name, KEPT_OUT, f'{path} belongs to another plugin.')
            claimed.add(path.lower())
    going = {path for gone in leaving.values() for path in gone.paths.values()}
    direct = [name for name in direct if layout.direct / name not in going]
    moves = {path: new for path, new in moves.items() if path not in going}
    _game_closed(layout.root)
    notes = [note for source in sources for note in _make_data(source.name, data[source.name.lower()], work)]
    if problem := _network_problem(layout.root):
        notes.append(dict(plugin='', detail=problem))
    handed = _hand_over(layout, names, data, owned)
    for source in sources:
        key = source.name.lower()
        _check_data(layout, source.name, data[key], owned, leaving[key], handed[key][0])
        claimed |= {layout.rel(path).lower() for path in leaving[key].paths.values()}
    if not layout.listed and layout.loads_one:
        present = {n.lower() for n in layout.direct_plugins()} - {n for gone in leaving.values() for n in gone.rows}
        for source in sources:
            if layout.is_nested(source.name):
                continue
            present.add(source.name.lower())
            if len(present) > 1:
                raise Refused(
                    source.name,
                    KEPT_OUT,
                    f'The SDK loads only 1 DLL. Install the plugin loader that comes with RUT ({layout.loader.name}) '
                    'first; it loads any number.',
                )
    result, left = [], []
    with HISTORY.begin(layout.root, 'install', ', '.join(s.name for s in sources)) as txn:
        moved = _move(layout, txn, moves, owned, listed=True)
        active = {name.lower() for name in layout.active()}
        added = [name for name in direct if layout.lists(name) and name.lower() not in active]
        active |= {name.lower() for name in added}
        swap = {}
        for source in sources:
            key, target = source.name.lower(), layout.target(source.name)
            row, gone = owned.get(key), leaving[key]
            if row and row['path'].lower() != layout.rel(target).lower():
                row = None  # the record is about the other plugin folder
            states, earlier = gone.states(), [*handed[key][0], *gone.data()]
            replaced = [*(row.get('replaced', []) if row else []), *gone.take_out(layout, txn)]
            left.extend(layout.rel(path) for path in gone.paths.values())
            for name in gone.rows:
                owned.pop(name, None)
                swap[name] = [source.name]
            if states:
                _write_states(layout, txn, gone.parts, states)
            original = _put(layout, txn, target, source, row) or handed[key][1]
            lists = layout.lists(source.name) and key not in active
            if lists or (layout.lists(source.name) and layout.lists_first(source.name)):
                added.append(source.name)
                if gone.rows.keys() & active and not layout.lists_first(source.name):
                    added.remove(source.name)  # it takes the place of the first one that goes
            owned[key] = dict(
                name=source.name,
                path=layout.rel(target),
                sha256=_sha(target),
                listed=lists or bool(row and row['listed']),
                original=original,
                data=_put_data(layout, txn, data[key], [*earlier, *(row['data'] if row else [])]),
            )
            if replaced:
                owned[key]['replaced'] = replaced
            result.append(owned[key])
        if layout.listed and (added or swap):
            _write_listing(layout, txn, add=list(dict.fromkeys(added)), swap=swap)
        _update_installer(layout, txn, claimed, moved)
        _write_receipt(txn, owned)
    return dict(
        ok=True,
        voices=_sync_voices(layout.root, set(), set(names)),
        installed=result,
        replaced=left,
        moved=[dict(before=layout.rel(a), after=layout.rel(b)) for a, b in moves.items()],
        notes=notes,
        listing=str(layout.listing) if layout.listed else None,
        transaction=txn.id,
        restart_required=True,
    )


def _original(layout, row):
    """The file that an installed one replaced: compressed, or a plain copy of an older RUT."""
    path = layout.root / STATE / 'original' / row['original']['file']
    return Packed(path, row['original']['sha256']) if path.suffix else path


def _backup_problem(layout, row):
    if row['original']:
        backup = _original(layout, row)
        try:
            if isinstance(backup, Packed):
                backup.write()
            elif _sha(backup) != row['original']['sha256']:
                raise ValueError
        except (OSError, ValueError):
            return f'The file it replaced is missing from {STATE}/original, or damaged.'
    return None


def _left_without_loader(layout, leaving=()):
    """The plugins the loader loads that stay in the game."""
    return [n for n in layout.active() if n.lower() not in leaving and layout.target(n).is_file()]


def _removal_problem(layout, row, owned, leaving=()):
    """Why RUT cannot take this plugin out; None when it can. leaving: names that go out in the same change."""
    if row is None:
        return 'RUT did not install it.'
    target = layout.root / row['path']
    if target.is_file() and _sha(target) != row['sha256']:
        return 'It was changed after RUT installed it.'
    for data in row['data']:
        target = packs.real(layout.root, data['path'])
        if target.is_file() and _sha(target) != data['sha256']:
            return f"{data['path']} was changed after RUT installed it."
    for entry in row.get('replaced', []):
        if (layout.root / entry['path']).is_file():
            return f"{entry['path']} is what it replaced, and a file of that name is there again."
    for entry in (row, *row['data'], *row.get('replaced', [])):
        if problem := _backup_problem(layout, entry):
            return problem
    if layout.is_loader(row['name']):
        left = _left_without_loader(layout, leaving)
        if len(left) > 1:
            return 'It loads ' + ', '.join(left) + '; without it the game loads only 1. Remove those first.'
        return None
    if row['original']:
        return None  # the earlier file goes back in, so what needs this plugin still has it
    for key, other in owned.items():
        if key not in leaving and row['name'].lower() in map(str.lower, layout.needs(key)):
            return f"{other['name']} needs it. Remove that one first."
    return None


@packs.on_parts
def remove(game, names):
    layout = Layout(game)
    owned = _receipt(layout)
    rows, leaving = {}, {name.lower() for name in names}
    for name in names:
        row = owned.get(name.lower())
        if problem := _removal_problem(layout, row, owned, leaving):
            raise Refused(name, KEPT_IN, problem)
        rows[name.lower()] = row
    moves, back = {}, []
    if any(layout.is_loader(key) and not row['original'] for key, row in rows.items()):
        back = _left_without_loader(layout, leaving)
        moves = _moves(layout, back, layout.managed, layout.direct)
    _game_closed(layout.root)
    with HISTORY.begin(layout.root, 'remove', ', '.join(r['name'] for r in rows.values())) as txn:
        swap = {}
        for key, row in rows.items():
            for entry in (row, *row['data'], *row.get('replaced', [])):
                _take_out(layout, txn, entry)
            if names_back := [r['name'] for r in row.get('replaced', []) if r['listed']]:
                swap[key] = names_back
            if key in layout.packs and not row['original']:
                _write_states(layout, txn, [], dict.fromkeys(_part_name(p['file']) for p in layout.packs[key]))
            del owned[key]
        dropped = [row['name'] for key, row in rows.items() if row['listed'] and key not in swap]
        if layout.listed and (dropped or back or swap):
            _write_listing(layout, txn, drop=[*dropped, *back], swap=swap)
        _update_installer(layout, txn, (), _move(layout, txn, moves, owned, listed=False))
        _write_receipt(txn, owned)
    return dict(
        ok=True,
        voices=_sync_voices(layout.root, set(rows), set()),
        removed=[row['name'] for row in rows.values()],
        restored=[
            r['name'] for row in rows.values() for r in (row, *row.get('replaced', [])) if r['original']
        ],
        transaction=txn.id,
        restart_required=True,
    )


def _network_problem(root):
    """Why no plugin loads from this folder, or None. A game can forbid Windows to load a DLL from another computer."""
    from ctypes import windll

    drive = os.path.splitdrive(os.path.realpath(root))[0]
    if windll.kernel32.GetDriveTypeW(drive + '\\') != 4:  # DRIVE_REMOTE
        return None
    for folder in (root, root / 'bin/x64_retail'):
        for path in sorted(folder.glob('*.dll')):
            if b'SetProcessMitigationPolicy' in path.read_bytes():
                return (
                    f'{root} is on a network drive. This game forbids DLLs from there, so no plugin loads. '
                    'Move the game to a drive of this PC.'
                )
    return None


def listing(game):
    """What the game loads, in load order when a list gives one, with who installed it and what a removal does."""
    layout = Layout(game)
    owned, installer = _receipt(layout), _installer_files(layout)
    direct = layout.direct_plugins()

    def shown(path):
        return layout.rel(path) if path.is_relative_to(layout.root) else str(path)

    def describe(target, row):
        key = shown(target).lower()
        recorded = row['sha256'] if row else installer.get(key)
        state = 'missing' if not target.is_file() else 'installed'
        if recorded and state == 'installed' and _sha(target) != recorded.lower():
            state = 'changed'
        return dict(
            path=shown(target), state=state, owner='rut' if row else 'installer' if key in installer else 'other'
        )

    bundled, warnings = bundled_plugins()
    if problem := _network_problem(layout.root):
        warnings.insert(0, problem)
    described = {_dll_name(f): info for info in bundled for f in info['files']}
    plugins = []
    loaded = [(name, layout.folder / name) for name in (layout.active() if layout.listed else direct)]
    if layout.loader and layout.loader.name.lower() in owned and layout.listed:
        loaded.insert(0, (layout.loader.name, layout.loader))
    loaded += [(p.name, p) for p in layout.nested() if p.is_file() or p.name.lower() in owned]
    for name, target in loaded:
        row = owned.get(name.lower())
        if row and (layout.root / row['path']) != target:
            row = None  # RUT's record is about a file of this name in the other plugin folder
        about = describe(target, row)
        problem = _removal_problem(layout, row, owned)
        if about['owner'] == 'installer':
            problem = 'The ReSource plugin installer put it in; remove it there, or install it here first.'
        plugins.append(
            dict(
                name=name,
                label=described.get(_dll_name(name), {}).get('label', ''),
                about=described.get(_dll_name(name), {}).get('about', ''),
                **about,
                installed_by_rut=bool(row),
                replaced_file=bool(row and (row['original'] or row.get('replaced'))),
                parts=_parts_of(layout, name),
                leaves_list=bool(row and row['listed'] and layout.listed),
                removable=problem is None,
                remove_problem=problem,
            )
        )
    # Some plugins are loaded by another plugin from a subfolder, so the listing alone does not tell what is there.
    present = {p.name.lower() for folder in {layout.folder, layout.direct} for p in folder.rglob('*.dll')}
    for info in bundled:
        inside = {_dll_name(f): layout.carrier(_dll_name(f)) for f in info['files']}
        info['installed'] = bool(inside) and all(name in present or pack for name, pack in inside.items())
        info['inside'] = sorted({pack for pack in inside.values() if pack})  # the packs that run it
        rules = _voice_rules(info)
        info.pop('voices', None)
        if rules:
            try:
                info['voices'] = dict(
                    installed=all(_voices_present(layout.root, r) for r in rules), source=_voice_source() is not None
                )
            except Exception as error:  # the list must show without the voice tool
                warnings.append(f"The voices of {info['label']} could not be checked: {error}")
    _offer(layout, bundled)
    ours = {_dll_name(Path(s).name): Path(s) for info in bundled for s in info['sources']}
    for row in plugins:
        mine, there = ours.get(_dll_name(row['name'])), layout.root / row['path']
        row['other_than_built'] = bool(mine and there.is_file() and _sha(mine) != _sha(there))
        try:
            row['settings'] = _settings_of(layout, row['name'])
        except (ValueError, OSError) as error:  # the list must show without them
            row['settings'] = None
            warnings.append(f"The settings of {row['label'] or row['name']} could not be read: {error}")
    if layout.loads_one and len(direct) > 1:
        warnings.append(
            f'The SDK loads only 1 of the {len(direct)} DLLs in {shown(layout.direct)}: ' + ', '.join(direct)
        )
    loader = None
    if layout.loader:
        loader = dict(
            name=layout.loader.name,
            installed=layout.loader.is_file(),
            loads_one=layout.loads_one,
            folder=shown(layout.direct),
            **describe(layout.loader, owned.get(layout.loader.name.lower())),
        )
    running, running_error = None, None
    try:
        running = _running(layout.root)
    except (RuntimeError, OSError) as error:
        running_error = str(error)
    return dict(
        ok=True,
        game=layout.game['label'],
        root=str(layout.root),
        folder=str(layout.folder),
        listing=str(layout.listing) if layout.listed else None,
        loader=loader,
        plugins=plugins,
        bundled=bundled,
        programs=sorted(p.name for p in layout.root.glob('*.exe')),
        running=running,
        running_error=running_error,
        history_folder=STATE,
        warnings=warnings,
    )


def history(game):
    root = Layout(game).root
    return dict(ok=True, game=str(root), transactions=HISTORY.history(root))


@packs.on_parts
def rollback(game, transaction):
    layout = Layout(game)
    before = set(_receipt(layout))
    value = HISTORY.rollback(layout.root, transaction, _game_closed)
    voices = _sync_voices(layout.root, before, set(_receipt(layout)))
    return dict(ok=True, **value, voices=voices, restart_required=True)


@packs.on_parts
def restore(game, transaction):
    return dict(ok=True, **HISTORY.restore(Layout(game).root, transaction, _game_closed), restart_required=True)


def parser():
    result = argparse.ArgumentParser(prog='universal_worker.py plugins', description='RePlug: native plugins of a game')
    actions = result.add_subparsers(dest='action', required=True)
    for name, text, extra in (
        ('list', 'List the plugins the game loads', None),
        ('install', 'Install plugin DLLs', 'Plugin DLL file; prerequisites first'),
        ('remove', 'Remove plugins RUT installed and put back the files they replaced', 'Plugin DLL name'),
        ('history', 'Plugin changes that can be rolled back', None),
        ('rollback', 'Undo a plugin change', None),
        ('restore', 'Put back the files RUT did not write that a change without a backup replaced', None),
        ('delete-backup', 'Delete the backup of a plugin change', None),
        ('compress-backups', 'Compress the backups that are not yet, and delete those that nothing can use any more', None),
        ('voices', 'Add the voice lines of installed plugins from Titanfall 2', 'Plugin DLL name'),
        ('build', 'Compile plugins that come with RUT as source, without installing them', 'Plugin DLL name'),
        ('settings', 'Change the settings a plugin keeps in the game', 'Plugin DLL name, then key=number'),
        ('parts', 'Switch parts of an installed pack on or off', 'Plugin DLL name, then part=on or part=off'),
    ):
        action = actions.add_parser(name, help=text)
        action.add_argument('--game', help='Installed game folder, else the game chosen in RUT')
        action.add_argument('--backup', choices=('on', 'off'), help=BACKUP_HELP)
        if extra:
            action.add_argument('plugins', nargs='+', help=extra)
        if name in ('rollback', 'restore', 'delete-backup'):
            action.add_argument('--transaction', required=True)
        if name == 'voices':
            action.add_argument('--source', help='Titanfall 2 folder, when RUT does not find it')
        if name == 'build':
            action.add_argument('--sdk-source', help='Source folder of the SDK, when RUT does not find it')
            action.add_argument('--msvc-root', help='Folder of 1 version of the Microsoft C++ compiler')
            action.add_argument('--windows-sdk-root', help='Windows SDK folder, such as Windows Kits/10')
    return result


def main(args):
    opts = parser().parse_args(args)
    try:
        opts.game = str(target_games.required(opts.game))
        with asked(opts.backup):
            if opts.action == 'install':
                from universal_mod_archives import opened_plugins
                from universal_redeploy import SETTINGS_FILE

                with opened_plugins(opts.plugins, SETTINGS_FILE) as files:
                    value = install(opts.game, files)
            elif opts.action == 'remove':
                value = remove(opts.game, opts.plugins)
            elif opts.action == 'voices':
                value = voices(opts.game, opts.plugins, opts.source)
            elif opts.action == 'build':
                value = build(opts.game, opts.plugins, vars(opts))
            elif opts.action == 'settings':
                value = set_settings(opts.game, opts.plugins[0], opts.plugins[1:])
            elif opts.action == 'parts':
                value = set_parts(opts.game, opts.plugins[0], opts.plugins[1:])
            elif opts.action == 'rollback':
                value = rollback(opts.game, opts.transaction)
            elif opts.action == 'restore':
                value = restore(opts.game, opts.transaction)
            elif opts.action == 'delete-backup':
                value = dict(ok=True, **HISTORY.delete_backup(Layout(opts.game).root, opts.transaction))
            elif opts.action == 'compress-backups':
                value = dict(ok=True, **HISTORY.compress_backups(Layout(opts.game).root))
            else:
                value = (listing if opts.action == 'list' else history)(opts.game)
    except (ValueError, OSError, RuntimeError) as error:
        row = dict(message=str(error))
        if isinstance(error, Refused):
            row.update(title=error.title, reason=error.reason, plugin=error.plugin, needs=error.needs)
        value = dict(ok=False, errors=[row])
    print(json.dumps(value))
    return 0 if value['ok'] else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
