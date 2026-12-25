"""RePackage build-map authoring, companion discovery and RSX relationship sidecars.

Schemas derived from r-ex/RePak and r-ex/RSX; authors retain their notices.
This module writes build maps, never rewrites imported assets.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)
import rut_job_log  # noqa: E402
import rut_streams  # noqa: E402


from pathlib import Path
import copy, json, re, sys, subprocess, datetime, os
from collections import deque
import asset_inspection
import model_break_pieces

# Asset types, extensions and version rules: shared RPAK format profile.
PROFILE_PATH = (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/rpak-repackage.json')
PROFILE = json.loads(PROFILE_PATH.read_text(encoding='utf-8'))
SIDECAR_OF = {
    ext.lower(): [x.lower() for x in owners] for ext, owners in PROFILE.get('scan', {}).get('sidecar_of', {}).items()
}
RPAK = PROFILE['rpak']
TYPE_RULES = {row['type']: row for row in PROFILE['types']}
TYPES = list(TYPE_RULES)
ORDER = {t: i for i, t in enumerate(TYPES)}
EXT = {t: row['ext'] for t, row in TYPE_RULES.items()}
ROOT_DIRS = {row['root_dir'].lower() for row in PROFILE['types'] if row.get('root_dir')}

COMPANION_OWNERS = {}
for _row in PROFILE['types']:
    for _ext in _row.get('companions', []):
        COMPANION_OWNERS.setdefault(_ext, []).append(_row['ext'])


def rule(t, key, default=None):
    return TYPE_RULES.get(t, {}).get(key, default)


def read_json(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def resolve_repackage(state):
    """Use a project override, the shared RePackage setting, or the bundled packer."""
    root = Path(__file__).resolve().parents[3]
    override = state.get('repackageExe')
    legacy = state.get('repakExe')
    if not override and legacy and Path(legacy).name.casefold().startswith('repackage'):
        override = legacy
    if not override:
        config = (rut_paths.WORKSPACE / 'universal-settings.json')
        dependencies = read_json(config).get('dependencies', {}) if config.is_file() else {}
        override = dependencies.get('repackage')
        legacy = dependencies.get('repak')
        if not override and legacy and Path(legacy).name.casefold().startswith('repackage'):
            override = legacy
    exe = (rut_paths.ROOT / 'modules/RePackage/repackage/bin/RePackage.exe')
    if not exe.is_file():
        raise ValueError(f'Locate RePackage.exe before building. Executable not found: {exe}')
    return exe.resolve()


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


def infer_root(path):
    for d in path.parents:
        if d.name.lower() in ROOT_DIRS:
            return d.parent
    return path.parent


def logical(path, root, t):
    rel = path.resolve().relative_to(Path(root).resolve())
    if not rule(t, 'logical_keeps_extension'):
        rel = rel.with_suffix(RPAK['logical_extension'])
    return rel.as_posix()


def _source_key(path):
    return os.path.normcase(str(Path(path).resolve()))


def _exported_guid(f, t):
    """Asset GUID kept by a ReSearch export: in the document, in the JSON next to a CSV, or as the file name."""
    source = f.with_suffix('.json') if f.suffix.lower() == '.csv' else f
    if source.suffix.lower() == '.json' and source.is_file():
        metadata = read_json(source)
        guid = metadata.get('guid') if isinstance(metadata, dict) else None
        if guid and _guid_value(guid) and t in (metadata.get('asset_type'), metadata.get('type'), metadata.get('_type')):
            return f'0x{_guid_value(guid):016x}'
    return f.stem.lower() if re.fullmatch(r'0x[0-9a-fA-F]{16}', f.stem) else None


def _font_fields(state, f):
    """Entry fields of a native font export: its glyph data and the atlas texture exported next to it."""
    metadata = read_json(f)
    atlas = f.parent / str(metadata.get('atlasFile') or '')
    if not metadata.get('atlasFile') or not atlas.is_file():
        raise ValueError('Missing font atlas DDS for ' + str(f))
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
                state['messages'].append(
                    ext[1:].upper()
                    + ' needs one matching '
                    + ' or '.join(x[1:].upper() for x in owners)
                    + ': '
                    + str(f)
                )
                continue
            f = mains[0]
        elif owners:
            f = f.with_suffix(owners[0])
        elif ext in SIDECAR_OF and not declared:
            # Profiled sidecar: it belongs to the first listed sibling when it is no asset of its own
            # or inspects as that sibling's own asset type (formats/profiles/formats/rpak-repackage.json scan.sidecar_of).
            kind = detect(f)
            f = next(
                (
                    s
                    for s in (f.with_suffix(x) for x in SIDECAR_OF[ext])
                    if s.is_file() and (not kind or kind == detect(s))
                ),
                f,
            )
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
        if not declared and ext in ('.mdl', '.vvd', '.vtx', '.png', '.tga', '.vtf', '.vmt'):
            state['messages'].append('Convert before packing: ' + str(f))
            continue
        try:
            t = declared or detect(f)
        except Exception as ex:
            state['messages'].append(str(ex))
            t = ''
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
        if t in ('rson', 'hsys', 'subt', 'font'):
            guid = _exported_guid(f, t)
            if guid:
                fields['$guid'] = guid
        if t == 'font':
            fields.update(_font_fields(state, f))
        if t in ['uimg', 'Ptch']:
            fields = {k: v for k, v in read_json(f).items() if k not in ['_type', '_path']}
            if t == 'uimg' and fields.get('type') == 'uimg' and 'columns' in fields:
                # The ReSearch emits logical dimensions, normalized UVs and a
                # sibling atlas DDS. Preserve its texture identity when packing.
                table = fields
                deps = table.get('dependencies', [])
                if len(deps) != 1:
                    raise ValueError('Expected one UIMG atlas dependency')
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
                        image[destination] = float(row[original])
                    image['imageHash'] = int(row['hash'], 16)
                    if not image['path']:
                        del image['path']
                    fields['images'].append(image)
        state['entries'].append(
            {'source': str(f), '_type': t, '_path': lp, 'fields': fields, 'companions': [], 'warnings': []}
        )
        known[key] = state['entries'][-1]


def source_for(state, lp, t):
    path = Path(state['assetsDir']) / lp.replace('\\', '/')
    if rule(t, 'raw_file'):
        return path
    main = path.with_suffix(EXT.get(t, Path(lp).suffix))
    if main.is_file():
        return main
    return next((p for p in map(path.with_suffix, rule(t, 'alternate_ext', [])) if p.is_file()), main)


def discover(state):
    # Only explicit references and nearby names; no unbounded directory crawl.
    pending = deque(state['entries'])
    seen = set()
    known = {_source_key(e['source']): e for e in state['entries']}
    discovery_dirs = {str(Path(e['source']).parent) for e in state['entries']}
    while pending:
        e = pending.popleft()
        key = _source_key(e['source'])
        if key in seen:
            continue
        seen.add(key)
        f = Path(e['source'])
        e['companions'] = []
        e['warnings'] = []
        refs = []
        for ext in rule(e['_type'], 'companions', []):
            p = f.with_suffix(ext)
            if p.is_file():
                e['companions'].append(str(p))
        side = rule(e['_type'], 'relationship_sidecar')
        rson = f.with_suffix(side) if side else None
        if rson and rson.is_file():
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
            for x in e['fields'].get(k, []):
                refs.append((x, t))
        if e['_type'] == 'matl':
            try:
                j = read_json(f)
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
                uber = Path(state['assetsDir']) / (j['$uber'] + '.uber') if '$uber' in j else f.with_suffix('.uber')
                if uber.is_file() and str(uber) not in e['companions']:
                    e['companions'].append(str(uber))
            except Exception as ex:
                e['warnings'].append('Material metadata: ' + str(ex))
        if e['_type'] == 'stgs':
            try:
                settings = read_json(f)
                if 'layoutAsset' in settings:
                    refs.append((settings['layoutAsset'], 'stlt'))
            except Exception as ex:
                e['warnings'].append('Settings metadata: ' + str(ex))
        if e['_type'] == 'mdl_' and f.with_suffix('.phy').is_file():
            try:
                models, notes = model_break_pieces.package_references(
                    f.with_suffix('.phy'), lambda model: source_for(state, model, 'mdl_')
                )
                refs.extend((model, 'mdl_') for model in models)
                e['warnings'].extend(notes)
            except (OSError, ValueError) as ex:
                e['warnings'].append('Physics text: ' + str(ex))
        if e['_type'] == 'uimg' and isinstance(e['fields'].get('atlas'), str):
            refs.append((e['fields']['atlas'], 'txtr'))
        for lp, t in refs:
            if not isinstance(lp, str):
                e['warnings'].append('Non-string reference')
                continue
            if lp.lower().startswith('0x'):
                e['warnings'].append('External GUID reference: ' + lp)
                continue
            p = source_for(state, lp, t)
            discovery_dirs.add(str(p.parent))
            if p.is_file():
                old = len(state['entries'])
                add(state, [str(p)], _known_sources=known)
                if len(state['entries']) > old:
                    child = state['entries'][-1]
                    child['_type'] = t
                    child['_path'] = lp.replace('\\', '/')
                    pending.append(child)
                if e['_type'] == 'uimg':
                    child = known.get(_source_key(p))
                    if child is not None:
                        child['fields']['$disableStreaming'] = True
            else:
                e['warnings'].append('Unresolved ' + t + ': ' + lp)
    state['_discovery_dirs'] = sorted(discovery_dirs)


def problems(state):
    errors = []
    dev_types = set(RPAK['dev_only_required'].get(str(state.get('version')), []))
    if (
        dev_types
        and any(e.get("_type") in dev_types for e in state.get("entries", []))
        and state.get("keepDevOnly") is not True
    ):
        errors.append(
            ', '.join(sorted(dev_types)) + " require development mode (keepDevOnly=true): " + RPAK['dev_only_meaning']
        )
    name = state.get('name', '')
    if (
        not isinstance(name, str)
        or not name
        or name in ('.', '..')
        or any(ord(c) < 32 or c in '<>:"/\\|?*' for c in name)
        or name.endswith((' ', '.'))
    ):
        errors.append('Package name must be a valid filename without directories')
    if state.get('version') not in RPAK['versions']:
        errors.append('Choose RPAK version ' + ' or '.join(map(str, RPAK['versions'])))
    if not Path(state.get('assetsDir', '')).is_dir() or not state.get('assetsDir'):
        errors.append('Choose an existing asset root')
    if not state.get('outputDir'):
        errors.append('Choose an output folder')
    if not state['entries']:
        errors.append('Add at least one asset')
    if not state.get('streamFileMandatory'):
        errors.append('Set a mandatory STARPAK path')
    if not state.get('streamFileOptional') and state.get('version') in RPAK['optional_stream_required_versions']:
        errors.append('Set an optional STARPAK path for texture mips')
    seen = set()
    for i, e in enumerate(state['entries']):
        tag = f'Row {i+1}: '
        try:
            e['inspection'] = asset_inspection.inspect(e['source'], state.get('version', RPAK['default_version']))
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
            if not source.is_file() or not source.stat().st_size:
                errors.append(tag + 'file is missing or empty')
                continue
            version = asset_inspection.asset_versions(state.get('version')).get(e['_type'])
            info.update(
                verified=True,
                type=e['_type'],
                error='',
                output_version=version,
                version_label=f'v{version}' if version is not None else 'Unsupported',
            )
        if not info['verified']:
            errors.append(tag + 'Asset type could not be verified: ' + info.get('error', 'unknown format'))
            continue
        if e['_type'] != info['type']:
            errors.append(
                tag + 'Declared asset type does not match detected ' + info['type'] + '; remove and re-add this file'
            )
            continue
        if e['_type'] not in TYPES:
            errors.append(tag + 'Unsupported asset type')
            continue
        lp = e['_path']
        norm = lp.replace('\\', '/')
        if not lp or ':' in norm or norm.startswith('/') or '..' in Path(norm).parts:
            errors.append(tag + 'asset path must be relative to the root')
            continue
        if norm.lower() in seen:
            errors.append(tag + 'duplicate asset path')
        seen.add(norm.lower())
        if not isinstance(e.get('fields', {}), dict):
            errors.append(tag + 'extra fields must be a JSON object')
        if e['_type'] == 'uimg' and not ('atlas' in e['fields'] and isinstance(e['fields'].get('images'), list)):
            errors.append(tag + 'uimg requires atlas and images entry fields')
        if e['_type'] == 'Ptch' and not isinstance(e['fields'].get('entries'), list):
            errors.append(tag + 'Ptch requires entries array')
        missing = [k for k in rule(e['_type'], 'requires_extra', []) if not state.get('extra', {}).get(k)]
        if missing:
            errors.append(
                tag
                + e['_type']
                + ' packaging requires '
                + ', '.join(missing)
                + ' in the imported build manifest; game-specific DLL integration is separate'
            )
        expected = source_for(state, lp, e['_type'])
        if not expected.is_file():
            errors.append(tag + 'source not found at logical path: ' + str(expected))
            continue
        if expected.resolve() != Path(e['source']).resolve():
            errors.append(tag + 'asset path must resolve to the selected source file')
            continue
        if state.get('version') not in rule(e['_type'], 'versions', RPAK['versions']):
            errors.append(
                tag
                + 'type requires version '
                + ' or '.join(map(str, rule(e['_type'], 'versions')))
                + ' in this RePackage schema'
            )
        for ext, req in rule(e['_type'], 'required_siblings', {}).items():
            sibling = expected.with_suffix(ext)
            magic = bytes.fromhex(req['header_hex'])
            if not sibling.is_file():
                errors.append(tag + 'missing sibling ' + ext[1:].upper())
            else:
                with sibling.open('rb') as f:
                    header = f.read(len(magic))
                if header != magic:
                    errors.append(
                        tag + 'unsupported or invalid ' + ext[1:].upper() + ' header; conversion may be required'
                    )
        if (
            e['_type'] == 'stlt'
            and not expected.with_suffix('.csv').is_file()
            and not (expected.is_file() and read_json(expected).get('schema') == 'resource-structured-asset-v1')
        ):
            errors.append(tag + 'settings layout needs sibling CSV')
        if e['_type'] == 'matl':
            try:
                j = read_json(expected)
                uber = (
                    Path(state['assetsDir']) / (j['$uber'] + '.uber') if '$uber' in j else expected.with_suffix('.uber')
                )
                if not uber.is_file():
                    errors.append(tag + 'missing material .uber')
            except Exception as ex:
                errors.append(tag + str(ex))
        for k in ['$animrigs', '$sequences']:
            if not isinstance(e.get('fields', {}).get(k, []), list):
                errors.append(tag + k + ' must be an array')
    return errors


def manifest(state):
    errors = problems(state)
    if errors:
        raise ValueError('\n'.join(errors))
    return _manifest_data(state)


def _manifest_data(state):
    """Serialize internally after the caller has completed problems(state)."""
    result = copy.deepcopy(state.get('extra', {}))
    for k in ['name', 'version', 'assetsDir', 'outputDir', 'keepDevOnly', 'streamFileMandatory', 'streamFileOptional']:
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


def _guid_value(value):
    """Numeric asset GUID from an int or a hex string of any padding/case, else None."""
    if isinstance(value, int):
        return value
    try:
        return int(value, 16)
    except (TypeError, ValueError):
        return None


def open_manifest(state, path):
    j = read_json(path)
    base = Path(path).resolve().parent
    if not isinstance(j, dict) or not isinstance(j.get('files'), list):
        raise ValueError('Not a RePackage build manifest')
    fresh = initial(j['name']) if isinstance(j.get('name'), str) and j['name'] else initial()
    for k in list(fresh):
        if k in j and k not in ['entries', 'messages', 'status', 'extra']:
            fresh[k] = j[k]
    for k in ['assetsDir', 'outputDir']:
        if not Path(fresh[k]).is_absolute():
            fresh[k] = str((base / fresh[k]).resolve())
    known = {
        'files',
        'name',
        'version',
        'assetsDir',
        'outputDir',
        'keepDevOnly',
        'streamFileMandatory',
        'streamFileOptional',
    }
    fresh['extra'] = {k: v for k, v in j.items() if k not in known}
    for e in j['files']:
        if not isinstance(e, dict) or not isinstance(e.get('_type'), str) or not isinstance(e.get('_path'), str):
            raise ValueError('Manifest file entries need string _type and _path')
        t = e['_type']
        lp = e['_path']
        f = source_for(fresh, lp, t)
        fresh['entries'].append(
            {
                'source': str(f),
                '_type': t,
                '_path': lp,
                'fields': {k: v for k, v in e.items() if k not in ['_type', '_path']},
                'companions': [],
                'warnings': [],
            }
        )
    fresh['status'] = 'Opened ' + str(path)
    return fresh


def run(state, request):
    action = request.get('action', 'validate')
    state['messages'] = []
    # save/build validate through manifest(); entries are unchanged afterwards.
    validated = action in ('save', 'build')
    if action == 'new':
        state = initial()
    elif action == 'add':
        add(state, request['paths'], declared=request.get('type', ''))
        discover(state)
    elif action == 'discover':
        discover(state)
    elif action == 'open':
        state = open_manifest(state, request['path'])
        discover(state)
    elif action == 'save':
        output = Path(request['path'])
        data = manifest(state)
        # Atomic replacement, with overwrite confirmation handled by native Save dialog.
        temp = output.with_suffix(output.suffix + '.tmp')
        temp.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
        temp.replace(output)
        state['status'] = 'Saved ' + str(output)
    elif action == 'build':
        data = manifest(state)
        exe = resolve_repackage(state)
        run_dir = Path(__file__).resolve().parent / 'runs' / datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f')
        run_dir.mkdir(parents=True)
        buildfile = run_dir / 'build.json'
        buildfile.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8')
        out = Path(data['outputDir'])
        out.mkdir(parents=True, exist_ok=True)
        # Preserve prior outputs before letting RePackage replace them.
        previous = [out / (data['name'] + ext) for ext in RPAK['build_outputs']]
        previous += [
            out / Path(data[k].replace('\\', '/')).name
            for k in ['streamFileMandatory', 'streamFileOptional']
            if data.get(k)
        ]
        if data.get('streamFileMandatory'):
            previous.append((out / Path(data['streamFileMandatory'].replace('\\', '/')).name).with_suffix('.starmap'))
        import shutil

        for old in previous:
            if old.is_file():
                history = run_dir / 'previous_outputs'
                history.mkdir(exist_ok=True)
                shutil.copy2(old, history / old.name)
        with (run_dir / 'build.log').open('wb') as log:
            result = subprocess.run(
                [str(exe.resolve()), str(buildfile)],
                cwd=run_dir,
                stdout=log,
                stderr=subprocess.STDOUT,
                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0),
            )
        state['buildPacker'] = str(exe)
        log = (run_dir / 'build.log').read_text(errors='replace')
        state['buildLog'] = log
        state['buildLogPath'] = str(run_dir / 'build.log')
        state['buildExitCode'] = result.returncode
        package = out / (data['name'] + RPAK['package_extension'])
        state['builtRpak'] = str(package)
        if result.returncode or not package.is_file():
            raise ValueError('RePackage build failed. Read the Build log below.')
        starmaps = [p for p in previous if p.suffix == '.starmap']
        notes = rut_streams.deduplicate([package], starmaps)
        with (run_dir / 'build.log').open('a', encoding='utf-8') as extra:
            extra.writelines(note + '\n' for note in notes)
        state['buildLog'] = '\n'.join([log.rstrip(), *notes]) + '\n'
        # The replaced outputs were only kept for a failed build.
        shutil.rmtree(run_dir / 'previous_outputs', ignore_errors=True)
        state['status'] = 'Built ' + str(package)
    state['errors'] = [] if validated else problems(state)
    state['preview'] = (
        'Resolve validation errors before saving a RePackage manifest.'
        if state['errors']
        else json.dumps(_manifest_data(state), indent=2)
    )
    return state


if __name__ == '__main__':
    statepath = Path(sys.argv[1])
    requestpath = Path(sys.argv[2])
    state = read_json(statepath) if statepath.exists() else initial()
    try:
        request = read_json(requestpath)
        with rut_job_log.build_job(state, request):
            state = run(state, request)
    except Exception as ex:
        state['status'] = 'Error: ' + str(ex)
        state['errors'] = [str(ex)]
    statepath.write_text(json.dumps(state, indent=2) + '\n', encoding='utf-8')
