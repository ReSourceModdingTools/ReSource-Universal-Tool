"""RePackage build-map authoring, companion discovery and RSX relationship sidecars.

Schemas derived from r-ex/RePak and r-ex/RSX; authors retain their notices.
This module writes build maps, never rewrites imported assets.
"""

from pathlib import Path
import copy, hashlib, json, re, shutil, stat, struct, sys, subprocess, datetime, os, threading, time

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402,F401  (finds every scripts folder)
import rut_job_log  # noqa: E402
import rut_scratch  # noqa: E402
import rut_streams  # noqa: E402
from rut_numbers import native_float  # noqa: E402
import model_break_pieces  # noqa: E402
from formats.localization.language_text import string_to_guid  # noqa: E402

import asset_inspection

# Asset types, build order, extensions and companions come from the shared RePackage format profile.
PROFILE = json.loads(
    (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/rpak-repackage.json').read_text(encoding='utf-8')
)
RPAK = PROFILE['rpak']
TYPE_RULES = {row['type']: row for row in PROFILE['types']}
TYPES = list(TYPE_RULES)
ORDER = {t: i for i, t in enumerate(TYPES)}
EXT = {t: row['ext'] for t, row in TYPE_RULES.items()}
JSON_TYPES = {t for t, row in TYPE_RULES.items() if '.json' in (row['ext'], *row.get('alternate_ext', []))}
ROOT_DIRS = {row['root_dir'].lower() for row in PROFILE['types'] if row.get('root_dir')}
TYPE_DIRS = ROOT_DIRS | {row['type'].lower() for row in PROFILE['types'] if not row.get('root_dir')}
SIDECAR_OF = {
    ext.lower(): [x.lower() for x in owners] for ext, owners in PROFILE.get('scan', {}).get('sidecar_of', {}).items()
}
COMPANION_OWNERS = {}
for _row in PROFILE['types']:
    for _ext in _row.get('companions', []):
        COMPANION_OWNERS.setdefault(_ext, []).append(_row['ext'])
PACKABLE_EXTS = {row['ext'].lower() for row in PROFILE['types'] if row['ext']}
CANCELLED = 130  # The exit code of a worker the user stopped, kCancelled in engine/ui_job_log.hpp.
NOTE = 'note: '  # RePackage begins a line for the user with it.
# Build-map keys owned by the editor; everything else in an opened manifest is preserved as 'extra'.
MANIFEST_KEYS = ('name', 'version', 'assetsDir', 'outputDir', 'keepDevOnly', *RPAK['stream_files'])


# What a build writes: packages and the files that belong to them.
FINISHED_EXTS = {
    x.lower()
    for x in (RPAK['package_extension'], *RPAK['build_outputs'], *(Path(v).suffix for v in RPAK['stream_files'].values()))
}


def rule(t, key, default=None):
    return TYPE_RULES.get(t, {}).get(key, default)


def _guid_value(value):
    """Numeric asset GUID from an int or a hex string of any padding/case, else None."""
    if isinstance(value, int):
        return value
    try:
        return int(value, 16)
    except (TypeError, ValueError):
        return None


def companions(t):
    """Companion file extensions the profile declares for asset type t."""
    return list(TYPE_RULES.get(t, {}).get('companions', []))


def _replace_json(path, value):
    """Readers see the old file or the complete new one, also when the write fails halfway."""
    path = Path(path)
    temp = path.with_name(path.name + '.tmp')
    try:
        temp.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')
        rut_scratch.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)


def read_json(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def stream_files(name):
    """Default STARPAK paths follow the package name (profile rpak.stream_files)."""
    return {k: v.format(name=name) for k, v in RPAK['stream_files'].items()}


def initial(name=None):
    name = name or RPAK['default_package_name']
    return {
        'name': name,
        'version': RPAK['default_version'],
        'assetsDir': '',
        'outputDir': '',
        'keepDevOnly': True,
        **stream_files(name),
        'entries': [],
        'status': 'Choose an asset root, then add assets.',
        'messages': [],
        'extra': {},
        'repackageExe': '',
    }


def resolve_repackage(state, shared=''):
    """The project's own packer, the one the caller names, the shared RePackage setting, or the bundled packer."""
    override = state.get('repackageExe')
    legacy = state.get('repakExe')
    if not override and legacy and Path(legacy).name.casefold().startswith('repackage'):
        override = legacy
    override = override or shared
    if not override:
        config = (rut_paths.WORKSPACE / 'universal-settings.json')
        dependencies = read_json(config).get('dependencies', {}) if config.is_file() else {}
        override = dependencies.get('repackage')
        legacy = dependencies.get('repak')
        if not override and legacy and Path(legacy).name.casefold().startswith('repackage'):
            override = legacy
    exe = Path(override) if override else rut_paths.ROOT / 'modules/RePackage/repackage/bin/RePackage.exe'
    if not exe.is_file():
        raise ValueError(f'RePackage.exe was not found: {exe}')
    return exe.resolve()


class RsonParser:
    """Relationship-RSON subset: objects/arrays/scalars, comments, optional commas.

    RSX emits unquoted paths and hexadecimal GUIDs. Strings retain their spelling;
    unsupported structures are rejected rather than silently discarding references.
    """

    def __init__(self, text):
        self.text = text
        self.i = 0

    def skip(self):
        while self.i < len(self.text):
            if self.text[self.i].isspace() or self.text[self.i] == ',':
                self.i += 1
            elif self.text.startswith('//', self.i) or self.text[self.i] == '#':
                self.i = self.text.find('\n', self.i)
                if self.i < 0:
                    self.i = len(self.text)
            elif self.text.startswith('/*', self.i):
                end = self.text.find('*/', self.i + 2)
                if end < 0:
                    self.error('Unterminated comment')
                self.i = end + 2
            else:
                break

    def error(self, msg):
        raise ValueError(f'RSON line {self.text.count(chr(10),0,self.i)+1}: {msg}')

    def token(self):
        self.skip()
        if self.i >= len(self.text):
            self.error('Unexpected end')
        c = self.text[self.i]
        if c == '"':
            # Quoted paths may contain Windows separators; JSON escaping is supported.
            try:
                v, n = json.JSONDecoder().raw_decode(self.text[self.i :])
            except json.JSONDecodeError:
                self.error('Invalid quoted string; escape backslashes or use forward slashes')
            self.i += n
            return v
        start = self.i
        while self.i < len(self.text) and not self.text[self.i].isspace() and self.text[self.i] not in ':,{}[]':
            self.i += 1
        if self.i == start:
            self.error('Expected name or path')
        return self.text[start : self.i]

    def value(self):
        self.skip()
        if self.i >= len(self.text):
            self.error('Missing value')
        if self.text[self.i] == '[':
            self.i += 1
            out = []
            while True:
                self.skip()
                if self.i >= len(self.text):
                    self.error('Unterminated array')
                if self.text[self.i] == ']':
                    self.i += 1
                    return out
                out.append(self.value())
        if self.text[self.i] == '{':
            return self.object(True)
        return self.token()

    def object(self, braced=False):
        if braced:
            self.i += 1
        out = {}
        while True:
            self.skip()
            if self.i >= len(self.text):
                if braced:
                    self.error('Unterminated object')
                return out
            if braced and self.text[self.i] == '}':
                self.i += 1
                return out
            key = self.token()
            self.skip()
            if self.i >= len(self.text) or self.text[self.i] != ':':
                self.error('Expected colon after ' + str(key))
            self.i += 1
            if key in out:
                self.error('Duplicate field ' + key)
            out[key] = self.value()

    def parse(self):
        self.skip()
        out = self.object(self.text[self.i : self.i + 1] == '{')
        self.skip()
        if self.i != len(self.text):
            self.error('Trailing content')
        return out


def sidecar(path):
    result = RsonParser(Path(path).read_text(encoding='utf-8-sig')).parse()
    aliases = {
        'rigs': '$animrigs',
        'animrigs': '$animrigs',
        '$animrigs': '$animrigs',
        'seqs': '$sequences',
        'sequences': '$sequences',
        '$sequences': '$sequences',
    }
    links = {}
    unknown = []
    for k, v in result.items():
        if k not in aliases:
            unknown.append(k)
            continue
        if not isinstance(v, list) or any(not isinstance(x, str) for x in v):
            raise ValueError(k + ' must be an array of paths or GUIDs')
        dest = links.setdefault(aliases[k], [])
        for x in v:
            x = x.replace('\\', '/')
            if re.fullmatch(r'(?:0x)?[0-9a-fA-F]{1,16}', x):
                x = '0x' + x.removeprefix('0x').zfill(16)
            if x not in dest:
                dest.append(x)
    return links, unknown


def detect(path):
    info = asset_inspection.inspect(path)
    return info['type'] if info['verified'] else ''


def _is_json(path):
    try:
        read_json(path)
    except ValueError:
        return False
    return True


def infer_root(*paths):
    """The asset folder of files that are added together. A type has a folder of its own in the game; ReSearch writes the
    types without one into a folder named like the type."""
    for path in map(Path, paths):
        folders = [d for d in path.parents if d.name.lower() in TYPE_DIRS]
        if len(folders) > 1 or folders and folders[0].name.lower() not in ROOT_DIRS:
            # texture/settings/a.dds: only the type of the file tells which one it is.
            t = detect(path) if path.is_file() else ''
            own = str(rule(t, 'root_dir') or t).lower() if t else ''
            folders = [d for d in folders if d.name.lower() == own] or [d for d in folders if d.name.lower() in ROOT_DIRS]
        if folders:
            return folders[0].parent
    try:
        return Path(os.path.commonpath([Path(path).parent for path in paths]))
    except ValueError:  # more than 1 drive
        return Path(paths[0]).parent


def logical(path, root, t):
    rel = path.resolve().relative_to(Path(root).resolve())
    if not rule(t, 'logical_keeps_extension'):
        rel = rel.with_suffix(RPAK['logical_extension'])
    return rel.as_posix()


class Paths:
    """Real paths of the files of one pass over a project. A folder is resolved once, a file only when it is a link."""

    def __init__(self):
        self.folders, self.sources = {}, {}

    def resolve(self, path):
        path = os.path.abspath(path)
        folder, name = os.path.split(path)
        try:
            # A short name (PROGRA~1) is another name of the same file.
            if not name or '~' in name or (info := os.lstat(path)) and (stat.S_ISLNK(info.st_mode) or getattr(info, 'st_reparse_tag', 0)):
                return Path(path).resolve()
        except OSError:
            pass  # a missing file keeps the name it was asked for by
        real = self.folders.get(folder)
        if real is None:
            real = self.folders[folder] = str(Path(folder).resolve())
        return Path(os.path.join(real, name))

    def inside(self, path, root):
        """The real path of a file in root, a real folder. A link, a folder or a file elsewhere is refused."""
        info = os.lstat(path)
        real = self.resolve(path)
        if not stat.S_ISREG(info.st_mode) or not real.is_relative_to(root):
            raise ValueError(f'{path} is not a file of {root}')
        return real


class View(Paths):
    """The files of one pass over a project that nothing changes meanwhile. A folder is listed once, however many of its
    files are asked for, and a JSON document is read once. The documents are shared: read them, never change them."""

    def __init__(self):
        super().__init__()
        self.listings, self.documents = {}, {}
        self.listing = threading.Lock()

    def _entry(self, path):
        """(True, the directory entry or None) or (False, None) when a listing cannot answer for this name."""
        folder, name = os.path.split(os.path.abspath(path))
        # A listing holds neither short names (PROGRA~1) nor the names Windows shortens itself.
        if not name or '~' in name or name[-1] in '. ':
            return False, None
        rows = self.listings.get(folder)
        if rows is None:
            with self.listing:
                rows = self.listings.get(folder)
                if rows is None:
                    try:
                        with os.scandir(folder) as found:
                            rows = {os.path.normcase(row.name): row for row in found}
                    except (FileNotFoundError, NotADirectoryError):
                        rows = {}
                    except OSError:
                        rows = False
                    self.listings[folder] = rows
        return (False, None) if rows is False else (True, rows.get(os.path.normcase(name)))

    @staticmethod
    def _link(row):
        return row.is_symlink() or bool(getattr(row.stat(follow_symlinks=False), 'st_reparse_tag', 0))

    def is_file(self, path):
        known, row = self._entry(path)
        if not known or row is not None and self._link(row):
            return os.path.isfile(path)
        return row is not None and row.is_file()

    def is_link(self, path):
        known, row = self._entry(path)
        return os.path.islink(path) if not known else row is not None and row.is_symlink()

    def resolve(self, path):
        known, row = self._entry(path)
        if not known or row is not None and self._link(row):
            return super().resolve(path)
        folder, name = os.path.split(os.path.abspath(path))
        real = self.folders.get(folder)
        if real is None:
            real = self.folders[folder] = str(Path(folder).resolve())
        return Path(os.path.join(real, name))

    def inside(self, path, root):
        known, row = self._entry(path)
        if not known or row is None or self._link(row) or not row.is_file():
            return super().inside(path, root)
        real = self.resolve(path)
        if not real.is_relative_to(root):
            raise ValueError(f'{path} is not a file of {root}')
        return real

    def read_json(self, path):
        key = os.path.normcase(path)
        if key not in self.documents:
            self.documents[key] = read_json(path)
        return self.documents[key]


def _source_key(path, paths=None):
    return os.path.normcase(str((paths or Paths()).resolve(path)))


def _exported_guid(f, t):
    """Asset GUID kept by a ReSearch export: in the document, in the JSON next to a CSV, or as the file name."""
    source = f.with_suffix('.json') if f.suffix.lower() == '.csv' else f
    if source.suffix.lower() == '.json' and source.is_file():
        metadata = read_json(source)
        guid = metadata.get('guid') if isinstance(metadata, dict) else None
        if guid and _guid_value(guid) and t in (metadata.get('asset_type'), metadata.get('type'), metadata.get('_type')):
            return f'0x{_guid_value(guid):016x}'
    return _named_guid(f)


def _named_guid(f):
    """ReSearch names an asset whose name is unknown by its GUID; such a name is the identity, never a path to hash."""
    return f'0x{int(f.stem, 16):016x}' if re.fullmatch(r'0x[0-9a-fA-F]{1,16}', f.stem) else None


def _model_materials(f, chosen):
    """The materials a model is drawn with, 1 for each slot of its studio file: the path when the slot's name is the
    material's own (its hash is the GUID), else the GUID. `chosen` ($materials) replaces slots from the first on."""
    data = f.read_bytes()
    count, table = struct.unpack_from('<2i', data, 208)
    if count < 0 or table < 0 or table + count * 12 > len(data):
        raise ValueError('The material table is outside the file')
    chosen = chosen if isinstance(chosen, list) else []
    found = []
    for i in range(count):
        if i < len(chosen) and chosen[i] is not None:
            found.append(chosen[i])
            continue
        slot = table + i * 12
        name, guid = struct.unpack_from('<iQ', data, slot)
        start = slot + name
        end = data.find(b'\0', start) if 0 <= start < len(data) else -1
        text = data[start:end].decode('utf-8', 'replace').replace('\\', '/') if end > start else ''
        path = f'{rule("matl", "root_dir")}/{text}{RPAK["package_extension"]}'
        found.append(path if text and string_to_guid(path) == guid else f'0x{guid:016x}')
    return list(dict.fromkeys(found)) if all(isinstance(x, str) for x in found) else found


def _files_by_guid(root, t):
    """The files of a type in its folder, by the GUID their name gives them in the game."""
    found, ends = {}, tuple([rule(t, 'ext'), *rule(t, 'alternate_ext', [])])
    for folder, _, names in os.walk(os.path.join(root, rule(t, 'root_dir'))):
        place = os.path.relpath(folder, root).replace('\\', '/')
        for name in names:
            stem, ext = os.path.splitext(name)
            if ext.lower() in ends:
                path = f'{place}/{name if rule(t, "logical_keeps_extension") else stem + RPAK["logical_extension"]}'
                found.setdefault(string_to_guid(path), path)
    return found


def _font_fields(state, f):
    """Entry fields of a native font export: its glyph data and the atlas texture exported next to it."""
    metadata = read_json(f)
    atlas = f.parent / str(metadata.get('atlasFile') or '')
    if not metadata.get('atlasFile') or not atlas.is_file():
        raise ValueError('Missing font atlas DDS for ' + str(f))
    if not asset_inspection._is_guid(metadata.get('atlas')):
        raise ValueError(f"'atlas' is no GUID: {metadata.get('atlas')}" if 'atlas' in metadata else "'atlas' is missing")
    return {'atlas': {'_path': logical(atlas, state['assetsDir'], 'txtr'), '$guid': metadata['atlas']}}


def add(state, paths, *, declared='', _known_sources=None):
    if declared and not rule(declared, 'raw_file'):
        raise ValueError('Only a type that packs any file can be chosen when adding: ' + declared)
    known = _known_sources if _known_sources is not None else {_source_key(e['source']): e for e in state['entries']}
    for raw in paths:
        f = Path(raw).resolve()
        if not f.is_file():
            state['messages'].append('Missing input: ' + str(f))
            continue
        ext = f.suffix.lower()
        owners = [] if declared else COMPANION_OWNERS.get(ext, [])
        if len(owners) > 1:
            mains = [f.with_suffix(x) for x in owners if f.with_suffix(x).is_file()]
            if not mains and detect(f):
                mains = [f]  # No owner next to it: the file is an asset of its own.
            if len(mains) != 1:
                names = ' or '.join(x[1:].upper() for x in owners)
                state['messages'].append(ext[1:].upper() + ' needs one matching ' + names + ': ' + str(f))
                continue
            f = mains[0]
        elif owners:
            f = f.with_suffix(owners[0])
        elif ext in SIDECAR_OF and not declared:
            # Profiled sidecar (scan.sidecar_of): it belongs to the first listed sibling when it is
            # no asset of its own or inspects as that sibling's own asset type.
            kind = detect(f)
            # A sidecar may carry its own inner suffix (name.references.json describes name.rmdl).
            stems = [f.with_suffix('')] + ([f.with_suffix('').with_suffix('')] if f.with_suffix('').suffix else [])
            siblings = (stem.with_name(stem.name + x) for stem in stems for x in SIDECAR_OF[ext])
            # A damaged asset has no kind either: a file that is no asset cannot be its owner.
            own = {kind} if kind else set(TYPES) if ext in PACKABLE_EXTS else set(TYPES) | {''}
            f = next((s for s in siblings if s.is_file() and detect(s) in own), f)
        if not f.is_file():
            state['messages'].append('Companion has no matching main file: ' + str(f))
            continue
        if not state['assetsDir']:
            state['assetsDir'] = str(infer_root(f))
        if not state['outputDir']:
            state['outputDir'] = str(Path(state['assetsDir']).parent / 'repak_output')
        key = _source_key(f)
        if key in known:
            continue
        said = ''
        try:
            t = declared
            if not t:
                info = asset_inspection.inspect(f)
                t, said = info['type'] if info['verified'] else '', info.get('said', '')
        except Exception as ex:
            state['messages'].append(str(ex))
        if not t and ext in FINISHED_EXTS:
            state['messages'].append('This is a finished package. Export its assets in ReSearch first: ' + str(f))
            continue
        if not t and ext not in PACKABLE_EXTS:
            # No profiled RPAK type reads this format (Source models, images, VTF/VMT, ...).
            state['messages'].append('Convert before packing: ' + str(f))
            continue
        if not t and ext == '.json' and said not in JSON_TYPES and _is_json(f):
            # Exports also hold JSON that only describes an asset or the export itself. A damaged file may have been an
            # asset, so it stays in the list with its error.
            state['messages'].append('Not added, this file only holds information: ' + str(f))
            continue
        try:
            lp = logical(f, state['assetsDir'], t)
        except ValueError:
            lp = ''
            state['messages'].append('Outside asset root: ' + str(f))
        fields = {}
        if t in ('stgs', 'stlt') and f.suffix.lower() == '.json':
            metadata = read_json(f)
            if metadata.get('schema') == 'resource-structured-asset-v1':
                fields['$guid'] = '0x' + metadata['guid'].removeprefix('0x')
        if t in ('txls', 'rlcd'):
            metadata = read_json(f)
            if metadata.get('schema') == 'resource-companion-v1' and metadata.get('guid'):
                fields['$guid'] = metadata['guid']
        if '$guid' not in fields:
            guid = _exported_guid(f, t) if t in ('rson', 'hsys', 'subt', 'font') else _named_guid(f)
            if guid:
                fields['$guid'] = guid
        if t == 'font':
            fields.update(_font_fields(state, f))
        if t in ['uimg', 'Ptch']:
            fields.update((k, v) for k, v in read_json(f).items() if k not in ['_type', '_path'])
            if t == 'uimg' and fields.get('type') == 'uimg' and 'columns' in fields:
                # The ReSearch emits logical dimensions, normalized UVs and a
                # sibling atlas DDS. Preserve its texture identity when packing.
                table = fields
                deps = table.get('dependencies', [])
                if len(deps) != 1:
                    raise ValueError("'dependencies' has to name 1 atlas picture")
                guid = int(deps[0], 16)
                atlas = f.with_suffix('.atlas.dds')
                if not atlas.is_file():
                    candidates = [
                        entry
                        for entry in state['entries']
                        if entry['_type'] == 'txtr' and _guid_value(entry['fields'].get('$guid')) == guid
                    ]
                    if len(candidates) != 1:
                        raise ValueError('Missing UIMG atlas DDS for ' + str(f))
                    atlas = Path(candidates[0]['source'])
                atlas_path = logical(atlas, state['assetsDir'], 'txtr')
                columns = table['columns']
                fields = {
                    **{k: v for k, v in fields.items() if k == '$guid'},
                    'atlas': {'_path': atlas_path, '$guid': hex(guid)},
                    'images': [],
                    'sliceDescriptors': table.get('slice_descriptors', []),
                }
                identity = table.get('name', '')
                if identity.startswith('0x') and int(identity, 16):
                    fields['$guid'] = identity
                for values in table['rows']:
                    row = dict(zip(columns, values, strict=True))
                    image = dict(
                        path=row['name'],
                        width=int(row['width']),
                        height=int(row['height']),
                        posX=0,
                        posY=0,
                        flags=int(row['flags']),
                        uvRect=[float(row[k]) for k in ('u', 'v', 'size_u', 'size_v')],
                    )
                    for original, destination in [
                        ('crop_left', 'cropInsetLeft'),
                        ('crop_top', 'cropInsetTop'),
                        ('anchor_end_x', 'endAnchorX'),
                        ('anchor_end_y', 'endAnchorY'),
                        ('anchor_start_x', 'startAnchorX'),
                        ('anchor_start_y', 'startAnchorY'),
                        ('ratio_x', 'scaleRatioX'),
                        ('ratio_y', 'scaleRatioY'),
                    ]:
                        image[destination] = native_float(row[original])
                    image['imageHash'] = int(row['hash'], 16)
                    if not image['path']:
                        del image['path']
                    fields['images'].append(image)
        state['entries'].append(
            {'source': str(f), '_type': t, '_path': lp, 'fields': fields, 'companions': [], 'warnings': []}
        )
        known[key] = state['entries'][-1]


def bounded_source(state, lp, suffix, paths=None):
    paths = paths or Paths()
    key = state['assetsDir'], lp, suffix
    if key not in paths.sources:
        paths.sources[key] = _bounded_source(state, lp, suffix, paths)
    return paths.sources[key]


def _bounded_source(state, lp, suffix, paths):
    root = paths.resolve(state['assetsDir'])
    normalized = lp.replace('\\', '/')
    if not normalized or ':' in normalized or normalized.startswith('/') or '..' in Path(normalized).parts:
        raise ValueError('Asset reference escapes the selected root: ' + lp)
    source = paths.resolve((root / normalized).with_suffix(suffix))
    if not source.is_relative_to(root):
        raise ValueError('Asset reference escapes the selected root: ' + lp)
    return source


def source_for(state, lp, t, paths=None):
    paths = paths or Paths()
    if rule(t, 'raw_file'):
        return bounded_source(state, lp, Path(lp).suffix, paths)
    main = bounded_source(state, lp, EXT.get(t, Path(lp).suffix), paths)
    others = rule(t, 'alternate_ext', [])
    if not others or paths.is_file(main):
        return main
    found = (bounded_source(state, lp, ext, paths) for ext in others)
    return next((path for path in found if paths.is_file(path)), main)


def entry_source(state, e, paths=None):
    """The file of an asset in the list. It has the name of the asset, or $source says which one it is."""
    own = e['fields'].get('$source') if isinstance(e.get('fields'), dict) else None
    if own is not None and not isinstance(own, str):
        raise ValueError('$source must be a path inside the asset folder')
    return source_for(state, own or e['_path'], e['_type'], paths)


def _name_sources(state):
    """The path of an asset is its name in the game and can be edited. $source then keeps the file it is made from."""
    if not state.get('assetsDir'):
        return
    root = os.path.join(os.path.abspath(state['assetsDir']), '')
    for e in state['entries']:
        source, fields = os.path.abspath(e['source']), e.get('fields')
        if not e['_path'] or not isinstance(fields, dict) or not os.path.normcase(source).startswith(os.path.normcase(root)):
            continue
        same = (lambda p: p) if rule(e['_type'], 'raw_file') else (lambda p: os.path.splitext(p)[0])
        if os.path.normcase(same(source)) == os.path.normcase(same(os.path.normpath(root + e['_path']))):
            fields.pop('$source', None)
        elif os.path.isfile(source):
            fields['$source'] = source[len(root) :].replace('\\', '/')


def _join_atlases(state):
    """ReSearch writes an atlas next to its image list or font and, as a dependency, under its own name. Keep 1 of them."""
    textures = [e for e in state['entries'] if e['_type'] == 'txtr']
    by_path = {e['_path'].lower(): e for e in textures}
    by_guid = {_guid_value(e['fields']['$guid']): e for e in textures if e['fields'].get('$guid')}
    dropped = set()
    for e in state['entries']:
        atlas = e['fields'].get('atlas')
        if not isinstance(atlas, dict) or not atlas.get('_path') or not _guid_value(atlas.get('$guid')):
            continue
        beside, named = by_path.get(atlas['_path'].lower()), by_guid.get(_guid_value(atlas['$guid']))
        if named and named is not beside:
            atlas['_path'] = named['_path']
            if beside:
                dropped.add(id(beside))
        elif beside:
            beside['fields']['$guid'] = atlas['$guid']
    state['entries'] = [e for e in state['entries'] if id(e) not in dropped]


def discover(state, *, map_io=map, view=None):
    # Read each level in parallel. Only the coordinator admits new assets,
    # in the same breadth-first order as the standalone editor.
    pending = state['entries'][:]
    seen = set()
    paths, present, named = view or View(), {}, {}
    sources = [e['source'] for e in pending]
    source_keys = {source: _source_key(source, paths) for source in sources}
    known = {source_keys[e['source']]: e for e in pending}
    discovery_dirs = {str(Path(e['source']).parent) for e in pending}
    identities = {
        (e['_type'], _guid_value(e['fields']['$guid'])): e['_path'] for e in pending if e['fields'].get('$guid')
    }

    def local_path(guid, t):
        """The path of the asset a GUID names: an entry, or the file ReSearch exported under that GUID."""
        root = rule(t, 'root_dir')
        if (t, guid) in identities or not root:
            return identities.get((t, guid))
        path = f'{root}/0x{guid:016x}{RPAK["package_extension"]}'
        if paths.is_file(source_for(state, path, t, paths)):
            return path
        if t not in named:
            named[t] = _files_by_guid(state['assetsDir'], t)
        return named[t].get(guid)

    renamed = {(e['_type'], e['_path'].replace('\\', '/').lower()): e for e in pending if e['fields'].get('$source')}

    def local_source(lp, t):
        """The file of the asset with this name. For a name that is not in the list, the packer takes the file that has it."""
        e = renamed.get((t, lp.replace('\\', '/').lower()))
        path = Path(e['source']) if e else source_for(state, lp, t, paths)
        return path, paths.is_file(path)

    def located(e, lp, t, find):
        """What find says about a reference. A reference that names no file of the asset folder is the asset's own fault."""
        try:
            return find()
        except ValueError as ex:
            e['warnings'].append(str(ex))
            e['links'].append({'type': t, 'path': str(lp), 'state': 'missing', 'source': ''})
            return None

    def inspect_entry(e):
        discovery_dirs = set()
        f = Path(e['source'])
        e['companions'] = []
        e['warnings'] = []
        e['links'] = []
        refs = []
        for ext in companions(e['_type']):
            p = f.with_suffix(ext)
            if paths.is_file(p):
                e['companions'].append(str(p))
        side = rule(e['_type'], 'relationship_sidecar')
        rson = f.with_suffix(side) if side else None
        if rson and paths.is_file(rson):
            try:
                links, unknown = sidecar(rson)
                for k, v in links.items():
                    if k == '$animrigs' and e['_type'] != 'mdl_':
                        e['warnings'].append('Rig sidecar has model-only rigs field')
                        continue
                    target = e['fields'].setdefault(k, [])
                    if not isinstance(target, list):
                        raise ValueError(k + ' is not an array')
                    for x in v:
                        if x not in target:
                            target.append(x)
                if unknown:
                    e['warnings'].append('Unmapped RSON fields: ' + ', '.join(unknown))
            except Exception as ex:
                e['warnings'].append(str(ex))
        # Only unique, conventional animation subfolder when sidecar absent.
        if e['_type'] == 'arig' and '$sequences' not in e['fields']:
            candidates = [f.parent / ('anims_' + f.stem), f.parent / f.stem]
            discovery_dirs.update(str(d) for d in candidates)
            folder = next((d for d in candidates if d.is_dir()), None)
            if folder:
                seqs = sorted(folder.glob('*.rseq'))
                if seqs:
                    e['fields']['$sequences'] = [logical(x, state['assetsDir'], 'aseq') for x in seqs]
        for k, t in [('$animrigs', 'arig'), ('$sequences', 'aseq')]:
            listed = e['fields'].get(k, [])
            refs.extend((x, t) for x in (listed if isinstance(listed, list) else []))  # problems() refuses another kind.
        if e['_type'] == 'matl':
            try:
                j = paths.read_json(f)
                for x in j.get('$textures', {}).values():
                    refs.append((x, 'txtr'))
                for k in [
                    '$colpassMaterial',
                    '$depthShadowMaterial',
                    '$depthPrepassMaterial',
                    '$depthVSMMaterial',
                    '$depthShadowTightMaterial',
                ]:
                    if j.get(k):
                        refs.append((j[k], 'matl'))
                if isinstance(j.get('shaderSet'), str):
                    refs.append((j['shaderSet'], 'shds'))
                uber = bounded_source(state, j['$uber'] + '.uber', '.uber', paths) if '$uber' in j else f.with_suffix('.uber')
                if paths.is_file(uber) and str(uber) not in e['companions']:
                    e['companions'].append(str(uber))
            except Exception as ex:
                e['warnings'].append('Material metadata: ' + str(ex))
        if e['_type'] == 'stgs':
            try:
                settings = paths.read_json(f)
                if 'layoutAsset' in settings:
                    refs.append((settings['layoutAsset'], 'stlt'))
            except Exception as ex:
                e['warnings'].append('Settings metadata: ' + str(ex))
        if e['_type'] == 'mdl_':
            try:
                refs.extend((x, 'matl') for x in _model_materials(f, e['fields'].get('$materials')))
            except (OSError, ValueError, struct.error) as ex:
                e['warnings'].append('Model materials: ' + str(ex))
        if e['_type'] == 'mdl_' and paths.is_file(f.with_suffix('.phy')):
            try:
                models, notes = model_break_pieces.package_references(
                    f.with_suffix('.phy'), lambda model: source_for(state, model, 'mdl_', paths)
                )
                refs.extend((model, 'mdl_') for model in models)
                e['warnings'].extend(notes)
            except (OSError, ValueError) as ex:
                e['warnings'].append('Physics text: ' + str(ex))
        atlas = e['fields'].get('atlas')
        atlas = atlas.get('_path') if isinstance(atlas, dict) else atlas
        if isinstance(atlas, str):
            refs.append((atlas, 'txtr'))
        checked = []
        for lp, t in refs:
            if isinstance(lp, str) and re.fullmatch(r'0x[0-9a-fA-F]+', lp):
                guid = int(lp, 16)
                if not guid:
                    continue  # An empty slot.
                lp = located(e, lp, t, lambda: local_path(guid, t)) or lp
            if not isinstance(lp, str) or lp.lower().startswith('0x'):
                checked.append((lp, t, None, False))
            else:
                key = lp, t
                if key not in present:
                    present[key] = located(e, lp, t, lambda: local_source(lp, t))
                    if present[key] is None:
                        del present[key]
                        continue
                p, exists = present[key]
                discovery_dirs.add(str(p.parent))
                checked.append((lp, t, p, exists))
        return e, discovery_dirs, checked

    _join_atlases(state)
    pending = state['entries'][:]
    # Every current source has a resolved key in known. Keep the first
    # occurrence for discovery even when the manifest contains duplicates.
    while pending:
        unique = []
        for e in pending:
            key = source_keys[e['source']]
            if key not in seen:
                seen.add(key)
                unique.append(e)
        pending = []
        for e, directories, refs in map_io(inspect_entry, unique):
            discovery_dirs.update(directories)
            for lp, t, path, exists in refs:
                if isinstance(lp, str):
                    link_state = 'external' if path is None else 'present' if exists else 'missing'
                    e['links'].append(
                        {'type': t, 'path': lp, 'state': link_state, 'source': str(path) if path else ''}
                    )
                if path is None:
                    e['warnings'].append(
                        'External GUID reference: ' + lp if isinstance(lp, str) else 'Non-string reference'
                    )
                    continue
                if not exists:
                    e['warnings'].append('Unresolved ' + t + ': ' + lp)
                    continue
                # source_for already resolved this path and checked containment.
                key = os.path.normcase(str(path))
                if key not in known:
                    old = len(state['entries'])
                    try:
                        add(state, [str(path)], _known_sources=known)
                    except (KeyError, OSError, ValueError) as ex:
                        e['warnings'].append(f'{path.name} was not added: {ex}')
                        continue
                    if len(state['entries']) > old:
                        child = state['entries'][-1]
                        child['_type'] = t
                        child['_path'] = lp.replace('\\', '/')
                        source_keys[child['source']] = _source_key(child['source'], paths)
                        pending.append(child)
                if e['_type'] == 'uimg' and key in known:
                    known[key]['fields']['$disableStreaming'] = True
    _join_atlases(state)
    state['_discovery_dirs'] = sorted(discovery_dirs)


def _packed_links(e):
    """(path, type) of the files the packer puts into the package with this asset and refuses to go without. A GUID alone
    may be in another package."""
    fields = e['fields'] if isinstance(e.get('fields'), dict) else {}
    sequences = fields.get('$sequences') if e['_type'] in ('mdl_', 'arig') else None
    links = [(link, 'aseq') for link in (sequences if isinstance(sequences, list) else [])]
    if e['_type'] in ('uimg', 'font'):
        links.append((fields.get('atlas'), 'txtr'))
    for link, t in links:
        if isinstance(link, dict):
            link = link.get('_path') or link.get('path') or link.get('$path')
        if isinstance(link, str) and link and not re.fullmatch(r'0[xX].*|[0-9]+', link):
            yield link, t


def _identity_faults(state):
    """(row, message) of the entries the packer refuses for their type, path or GUID. The packer alone knows how a path and a
    $guid become an identity, so it is asked."""
    if not state['entries'] or state.get('version') not in RPAK['versions'] or not os.path.isdir(state.get('assetsDir') or ''):
        return []
    try:
        exe = resolve_repackage(state)
    except ValueError:
        return []  # A build says that the packer is missing.
    data = {**state.get('extra', {}), 'name': RPAK['default_package_name']}
    data.update((k, state[k]) for k in ('version', 'assetsDir'))
    data['files'] = [
        {'_type': e['_type'], '_path': e['_path'], **({'$guid': e['fields']['$guid']} if '$guid' in e['fields'] else {})}
        for e in state['entries']
    ]
    with rut_scratch.TemporaryDirectory(prefix='rut-packing-') as folder:
        listed = Path(folder) / 'build.json'
        listed.write_text(json.dumps(data), encoding='utf-8')
        said = subprocess.run(
            [str(exe), '-identities', str(listed)],
            capture_output=True,
            encoding='utf-8',
            errors='replace',
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
        )
    if said.returncode:
        state['messages'] = [*state.get('messages', []), 'The names were not checked. ' + said.stderr.strip()]
        return []
    return [(fault['row'], fault['message']) for fault in json.loads(said.stdout)]


def problems(state, *, map_io=map, view=None):
    """Messages that block a build. state['issues'] gets the same messages with the entry each one belongs to."""
    errors = []
    dev_types = set(RPAK['dev_only_required'].get(str(state.get('version')), []))
    if (
        dev_types
        and any(e.get('_type') in dev_types for e in state.get('entries', []))
        and state.get('keepDevOnly') is not True
    ):
        errors.append(
            ', '.join(sorted(dev_types)) + ' require development mode (keepDevOnly=true): ' + RPAK['dev_only_meaning']
        )
    name = state.get('name', '')
    if not isinstance(name, str) or not re.fullmatch(RPAK['package_name']['pattern'], name):
        errors.append(RPAK['package_name']['meaning'])
    if state.get('version') not in RPAK['versions']:
        errors.append('Choose the game this package is for')
    if not Path(state.get('assetsDir', '')).is_dir() or not state.get('assetsDir'):
        errors.append('Choose the asset folder')
    if not state.get('outputDir'):
        errors.append('Choose an output folder')
    if not state['entries']:
        errors.append('Add at least one asset')
    if not state.get('streamFileMandatory'):
        errors.append('Enter the main STARPAK name under Streams')
    if not state.get('streamFileOptional') and state.get('version') in RPAK['optional_stream_required_versions']:
        errors.append('Enter the high resolution STARPAK name under Streams')

    paths = view or View()
    listed = {e['_path'].replace('\\', '/').lower() for e in state['entries']}

    def check_row(item):
        i, e = item
        errors = []
        key = None
        tag = Path(e['source']).name + ': '
        lp = e['_path']
        norm = lp.replace('\\', '/')
        if not lp or ':' in norm or norm.startswith('/') or '..' in Path(norm).parts:
            errors.append(tag + 'The asset path must be a path inside the asset folder')
            return key, errors
        in_list = bool(rule(e['_type'], 'fields_are_data')) and not paths.is_file(Path(e['source']))
        read = (lambda _: {'_type': e['_type'], **e['fields']}) if in_list else paths.read_json
        try:
            e['inspection'] = asset_inspection.inspect(
                e['source'], state.get('version', RPAK['default_version']), read=read
            )
        except (OSError, ValueError) as ex:
            e['inspection'] = {
                'verified': False,
                'type': '',
                'error': str(ex),
                'version_label': 'Unknown',
                'version_note': '',
            }
        info = e['inspection']
        if rule(e['_type'], 'raw_file'):
            # Any nonempty file is valid source, so its content does not decide the type.
            source = Path(e['source'])
            if not paths.is_file(source) or not source.stat().st_size:
                errors.append(tag + 'The file is missing or empty')
                return key, errors
            version = asset_inspection.asset_versions(state.get('version')).get(e['_type'])
            info.update(
                verified=True,
                type=e['_type'],
                error='',
                output_version=version,
                version_label=f'v{version}' if version is not None else 'Unsupported',
            )
        if not info['verified']:
            errors.append(
                tag + 'This file was not recognised: ' + info.get('error', 'unknown format')
                if in_list or paths.is_file(Path(e['source']))
                else tag + 'The file is not there'
            )
            return key, errors
        if e['_type'] != info['type']:
            errors.append(
                tag + 'The list says ' + e['_type'] + ' but the file is ' + info['type'] + '. Remove it and add it again'
            )
            return key, errors
        if e['_type'] not in TYPES:
            errors.append(tag + 'RePackage cannot pack this type')
            return key, errors
        # These files hold the fields of 1 version of the type as they are.
        made, needed = info.get('source_version'), info['output_version']
        if rule(e['_type'], 'fields_of_version') and made is not None and needed is not None and made != needed:
            errors.append(tag + f'This {e["_type"]} is version {str(made)[:40]}. The chosen game reads version {needed}')
        key = norm.lower()
        if not isinstance(e.get('fields', {}), dict):
            errors.append(tag + 'The extra settings are not valid')
        if e['_type'] == 'uimg' and not ('atlas' in e['fields'] and isinstance(e['fields'].get('images'), list)):
            errors.append(tag + 'The atlas has no picture or no list of images. Export it again in ReSearch')
        if e['_type'] == 'Ptch' and not isinstance(e['fields'].get('entries'), list):
            errors.append(tag + 'The patch list has no entries')
        try:
            expected = entry_source(state, e, paths)
        except ValueError as ex:
            errors.append(tag + str(ex))
            return key, errors
        if not in_list and not paths.is_file(expected):
            errors.append(tag + 'The file was not found: ' + str(expected))
            return key, errors
        if expected != paths.resolve(e['source']):
            errors.append(tag + 'The asset path leads to another file: ' + str(expected))
            return key, errors
        versions = rule(e['_type'], 'versions', RPAK['versions'])
        if state.get('version') not in versions:
            errors.append(tag + 'This type cannot be packed for the chosen game')
        for ext, req in rule(e['_type'], 'required_siblings', {}).items():
            sibling = expected.with_suffix(ext)
            magic = bytes.fromhex(req['header_hex'])
            if not paths.is_file(sibling):
                errors.append(tag + 'The file next to it is missing: ' + sibling.name)
            else:
                with sibling.open('rb') as f:
                    header = f.read(len(magic))
                if header != magic:
                    errors.append(
                        tag + sibling.name + ' is damaged or made for another game. RePort converts it'
                    )
        if (
            e['_type'] == 'stlt'
            and not paths.is_file(expected.with_suffix('.csv'))
            and not (paths.is_file(expected) and paths.read_json(expected).get('schema') == 'resource-structured-asset-v1')
        ):
            errors.append(tag + 'The table next to it is missing: ' + expected.with_suffix('.csv').name)
        if e['_type'] == 'matl':
            try:
                j = paths.read_json(expected)
                uber = (
                    bounded_source(state, j['$uber'] + '.uber', '.uber', paths)
                    if '$uber' in j
                    else expected.with_suffix('.uber')
                )
                if not paths.is_file(uber):
                    errors.append(tag + 'The material file is missing: ' + uber.name)
            except Exception as ex:
                errors.append(tag + str(ex))
        for k in ['$animrigs', '$sequences']:
            if not isinstance(e.get('fields', {}).get(k, []), list):
                errors.append(tag + k + ' must be a list')
        absent = [lp for lp, t in _packed_links(e) if lp.replace('\\', '/').lower() not in listed
                  and not paths.is_file(source_for(state, lp, t, paths))]
        if absent:
            more = f' and {len(absent) - 1} more' if len(absent) > 1 else ''
            errors.append(tag + 'It cannot be packed without ' + absent[0] + more + '. Export it with its dependencies')
        return key, errors

    issues = [{'row': None, 'message': message} for message in errors]
    seen = set()
    rows = list(map_io(check_row, enumerate(state['entries'])))
    keys = [key for key, _ in rows]
    for i, message in _identity_faults(state):
        if not rows[i][1] and keys.index(keys[i]) == i:  # A row with a problem of its own, or an equal path, is named already.
            rows[i][1].append(Path(state['entries'][i]['source']).name + ': ' + message)
    for i, (key, row_errors) in enumerate(rows):
        tag = Path(state['entries'][i]['source']).name + ': '
        if key is not None:
            if key in seen:
                row_errors = [tag + 'Another asset has the same path', *row_errors]
            seen.add(key)
        errors.extend(row_errors)
        issues.extend({'row': i, 'message': message.removeprefix(tag)} for message in row_errors)
    state['issues'] = issues
    return errors


def manifest(state, *, map_io=map):
    errors = problems(state, map_io=map_io)
    if errors:
        raise ValueError('\n'.join(errors))
    return _manifest_data(state)


def _manifest_data(state):
    """Serialize internally after the caller has completed problems(state)."""
    result = copy.deepcopy(state.get('extra', {}))
    for k in MANIFEST_KEYS:
        if state.get(k) != '':
            result[k] = state[k]
    entries = sorted(state['entries'], key=lambda e: ORDER.get(e['_type'], 999))
    result['files'] = [
        {
            '_type': e['_type'],
            '_path': e['_path'],
            **{k: v for k, v in e['fields'].items() if k not in ['_type', '_path']},
        }
        for e in entries
    ]
    return result


def _beside(data, output):
    """Folders that hold the list, or lie next to it, are written from where the list is. So the whole can be moved."""
    base = output.resolve().parent
    for k in ('assetsDir', 'outputDir'):
        if not data.get(k):
            continue
        folder = Path(data[k]).resolve()
        if folder.is_relative_to(base) or base.is_relative_to(folder):
            data[k] = Path(os.path.relpath(folder, base)).as_posix()
    return data


def contents(state):
    """What a saved list would hold, as a short text to compare. It works for a list with problems too."""
    data = _manifest_data(state)
    for k in ('assetsDir', 'outputDir'):
        if data.get(k):  # A saved list finds its folders again as the disk spells them: the same folder is no change.
            data[k] = os.path.normcase(Path(data[k]).resolve())
    return hashlib.sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()


def open_manifest(state, path, *, map_io=map, view=None):
    j = read_json(path)
    base = Path(path).resolve().parent
    if not isinstance(j, dict) or not isinstance(j.get('files'), list):
        raise ValueError('This is not a package list')
    fresh = initial(j['name']) if isinstance(j.get('name'), str) and j['name'] else initial()
    for k in list(fresh):
        if k in j and k not in ['entries', 'messages', 'status', 'extra']:
            fresh[k] = j[k]
    for k in ['assetsDir', 'outputDir']:
        if not Path(fresh[k]).is_absolute():
            fresh[k] = str((base / fresh[k]).resolve())
    known = {'files', *MANIFEST_KEYS}
    fresh['extra'] = {k: v for k, v in j.items() if k not in known}

    paths = view or View()

    def open_entry(e):
        if not isinstance(e, dict) or not isinstance(e.get('_type'), str) or not isinstance(e.get('_path'), str):
            raise ValueError('An asset in this list has no type or path')
        t = e['_type']
        lp = e['_path']
        fields = {k: v for k, v in e.items() if k not in ['_type', '_path']}
        try:
            f = entry_source(fresh, {'_type': t, '_path': lp, 'fields': fields}, paths)
        except ValueError:
            f = Path(fresh['assetsDir']) / lp  # problems() says what is wrong with the path; the other assets open.
        return {
            'source': str(f),
            '_type': t,
            '_path': lp,
            'fields': fields,
            'companions': [],
            'warnings': [],
        }

    fresh['entries'] = list(map(open_entry, j['files']))  # The view lists each folder once; threads only slow that down.
    fresh['status'] = 'Opened ' + str(path)
    return fresh


def _pack(exe, buildfile, out, log, cancel=None, timeout=None, scratch=None):
    """Run the packer and return its exit code. cancel: the file whose appearance stops the build.

    A stopped build leaves the output folder as it was and ends this process with the exit code of a cancelled job.
    """
    hidden = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    began = time.monotonic()
    packer = subprocess.Popen(
        [str(exe), str(buildfile)], cwd=buildfile.parent, stdout=log, stderr=subprocess.STDOUT, creationflags=hidden
    )

    def recover():
        return subprocess.run([str(exe), '-recover', str(out)], stdout=log, stderr=subprocess.STDOUT, creationflags=hidden).returncode

    while True:
        try:
            code = packer.wait(0.1)
            if code:
                recover()  # A packer that was ended from outside could not clean up. Its own code is what counts.
            return code
        except subprocess.TimeoutExpired:
            cancelled = cancel and Path(cancel).exists()
            late = timeout and time.monotonic() - began > timeout
            if not cancelled and not late:
                continue
        packer.kill()
        packer.wait()
        if recover():
            raise ValueError(f'The build was stopped, but the files before it could not be put back in {out}')
        if late:
            raise ValueError(f'The package was not ready after {timeout} seconds')
        if scratch:
            shutil.rmtree(scratch, ignore_errors=True)  # Nothing after the exit would do it.
        log.flush()
        os._exit(CANCELLED)  # Without an end in the job log, as for every job the window stops.


def _build(state, request, data, scratch=None):
    """Run the packer on a manifest. Returns the package. scratch: a folder that a stopped build takes with it."""
    exe = resolve_repackage(state, request.get('packer', ''))
    run = rut_job_log.folder() / 'packing' / datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f')
    run.mkdir(parents=True)
    buildfile = run / 'build.json'
    buildfile.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
    out = Path(data['outputDir'])
    out.mkdir(parents=True, exist_ok=True)
    # RePackage puts all outputs in place at the end, in 1 step. Until then, and when it fails, the old ones stay.
    with (run / 'build.log').open('wb') as log:
        exitcode = _pack(exe, buildfile, out, log, request.get('cancel'), state.get('buildTimeoutSeconds'), scratch)
    log = (run / 'build.log').read_text(errors='replace')
    state['buildPacker'] = str(exe)
    state['buildLog'] = log
    state['buildLogPath'] = str(run / 'build.log')
    state['buildExitCode'] = exitcode
    package = out / (data['name'] + RPAK['package_extension'])
    state['builtRpak'] = str(package)
    if exitcode or not package.is_file():
        said = [line.strip() for line in log.splitlines() if line.strip()]
        raise ValueError('The package could not be built. ' + (said[-1] if said else 'RePackage ended by itself.'))
    state['messages'] += [line[len(NOTE) :] for line in log.splitlines() if line.startswith(NOTE)]
    starmaps = [
        out / Path(data[k].replace('\\', '/')).with_suffix('.starmap').name for k in RPAK['stream_files'] if data.get(k)
    ][:1]  # RePackage names it after the first STARPAK.
    notes = rut_streams.deduplicate([package], starmaps)
    with (run / 'build.log').open('a', encoding='utf-8') as extra:
        extra.writelines(note + '\n' for note in notes)
    state['buildLog'] = '\n'.join([log.rstrip(), *notes]) + '\n'
    state['status'] = 'Built ' + str(package)
    return package


def _entry_guid(entry):
    return _guid_value(entry['fields'].get('$guid')) or string_to_guid(entry['_path'])


def _change_package(state, request, *, map_io=map):
    """The assets of the list go into a finished package, or the assets of some rows are taken out of it. RUT's patch
    command does it; the list is packed for that into a folder that is gone afterwards."""
    target = Path(request['path'])
    with target.open('rb') as f:
        head = f.read(6)
    if len(head) < 6 or head[:4] != b'RPak':
        raise ValueError(f'{target.name} is not an RPAK')
    version = struct.unpack_from('<H', head, 4)[0]
    command = [request['program'], 'patch', str(target)]
    with rut_scratch.TemporaryDirectory(prefix='rut-change-') as scratch:
        if 'take' in request:
            for row in request['take']:
                command += ['--take', f'0x{_entry_guid(state["entries"][row]):016x}']
        else:
            if version != int(state['version']):
                raise ValueError(f'{target.name} is an RPAK of version {version} and this list is for version {state["version"]}')
            data = {**manifest(state, map_io=map_io), 'outputDir': scratch}
            built = copy.deepcopy(state)
            command += ['--put', str(_build(built, request, data, scratch))]
            state.update({k: built[k] for k in ('messages', 'buildLog', 'buildLogPath', 'buildPacker', 'buildExitCode')})
        how = request['how']
        command += ['--overwrite'] if how == 'overwrite' else ['--out', request['folder']]
        command += ['--next-patch'] if how == 'next_patch' else []
        done = subprocess.run(command, capture_output=True, text=True, encoding='utf-8', errors='replace',
                              creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    said = [line for line in (done.stdout + done.stderr).splitlines() if line.strip()]
    if done.returncode:
        reason = said[-1] if said else 'RUT ended by itself.'
        try:
            reason = json.loads(reason)['error']
        except (KeyError, TypeError, ValueError):
            pass  # not RUT's own answer, shown as it is
        paths = {_entry_guid(e): e['_path'] for e in state['entries']}
        named = re.sub('0x[0-9A-Fa-f]{16}', lambda found: paths.get(int(found[0], 16), found[0]), reason)
        raise ValueError(f'{target.name} was not changed. {named}')
    result = json.loads(done.stdout.splitlines()[-1])
    state['changedRpak'] = result.get('output') or str(target)
    state['messages'] += [text for text in [result.get('note'), result.get('backup') and 'Backup: ' + result['backup']] if text]
    state['status'] = 'Saved ' + state['changedRpak']


def run(state, request, *, map_io=map):
    action = request.get('action', 'validate')
    errors = None
    state['messages'] = []
    state['issues'] = []
    # Status reports this run only; a failure from an earlier run must not outlive a successful one.
    state['status'] = ''
    _name_sources(state)
    if action == 'new':
        state = initial()
    elif action == 'add':
        known = {_source_key(e['source']): e for e in state['entries']}
        if not state['assetsDir'] and (files := [f for f in (Path(p).resolve() for p in request['paths']) if f.is_file()]):
            state['assetsDir'] = str(infer_root(*files))
        for path in request['paths']:
            try:
                add(state, [path], declared=request.get('type', ''), _known_sources=known)
            except (KeyError, OSError, ValueError) as ex:
                state['messages'].append(f'{Path(path).name} was not added: {ex}')  # The other files still count.
        discover(state, map_io=map_io)
    elif action == 'retype':  # A type packs its file in its own way, so the file is read again.
        row, before = request['row'], state['entries']
        rest = before[:row] + before[row + 1 :]
        state['entries'] = list(rest)
        try:
            add(state, [before[row]['source']], declared=request.get('type', ''))
        except (KeyError, OSError, ValueError):
            state['entries'] = before
            raise
        state['entries'] = rest[:row] + state['entries'][len(rest) :] + rest[row:]
        discover(state, map_io=map_io)
    elif action == 'discover':
        discover(state, map_io=map_io)
    elif action == 'open':
        listed = state.get('manifestPath', '') if request.get('edit') else str(request['path'])
        state = open_manifest(state, request['path'], map_io=map_io)
        state['manifestPath'] = listed  # The file the user saves to; an edit of the text comes from a file of the window.
        discover(state, map_io=map_io)
    elif action == 'save':
        output = Path(request['path'])
        _replace_json(output, _beside(_manifest_data(state), output))  # Problems only stop a build; unfinished work is saved too.
        state['manifestPath'] = str(output)
        state['status'] = 'Saved ' + str(output)
        # A list names its files by their path in the asset folder, so these would be gone when it is opened again.
        state['messages'] += [
            f'{e["source"]} is outside the asset folder. The saved list cannot find it again'
            for e in state['entries']
            if not e['_path']
        ]
    elif action == 'build':
        _build(state, request, manifest(state, map_io=map_io))
        errors = []
    elif action == 'change':
        _change_package(state, request, map_io=map_io)
    # Validate once; the preview reuses that result instead of re-inspecting every asset.
    state['errors'] = errors if errors is not None else problems(state, map_io=map_io)
    if state['errors']:
        state['preview'] = 'Fix the problems in Properties first.'
    else:
        state['preview'] = json.dumps(_manifest_data(state), indent=2)
    return state


if __name__ == '__main__':
    statepath = Path(sys.argv[1])
    requestpath = Path(sys.argv[2])
    # The native host seeds a fresh session with entries only; every key it leaves out takes the engine default.
    state = {**initial(), **(read_json(statepath) if statepath.exists() else {})}
    from universal_resources import file_threads

    try:
        request = read_json(requestpath)
        # Asset inspection and discovery are file-bound; map keeps row order deterministic.
        with file_threads() as pool, rut_job_log.build_job(state, request):
            state = run(state, request, map_io=pool.map)
    except Exception as ex:
        state['status'] = 'Error: ' + str(ex)
        state['errors'] = [str(ex)]
        # Validation has already listed its own issues; otherwise the action itself failed and may be tried again.
        state['issues'] = state.get('issues') or [{'row': None, 'message': str(ex), 'failed': True}]
    state['contents'] = contents(state)  # Also after a failure: the list may have changed since the last run.
    _replace_json(statepath, state)
