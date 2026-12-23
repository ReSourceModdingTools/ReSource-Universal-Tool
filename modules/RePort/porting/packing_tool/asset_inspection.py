"""Read-only structural identification, separate from RePak's final asset parser.

Derived from r-ex/RePak/RSX layouts; preserves the distinction between source
header versions and RPAK asset versions. Never infers an RSEQ source version
from the filename alone.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[4] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from pathlib import Path
from functools import lru_cache
import csv, json, struct, math, hashlib, os, uuid
import threading

_PARSER_ID = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
_CACHE_COUNTS = {}
_CACHE_LOCK = threading.Lock()
_PENDING = set()


@lru_cache(maxsize=None)
def _dds_reader():
    """RUT's shared DDS header reader, loaded by path because this module also runs on its own."""
    from importlib.util import module_from_spec, spec_from_file_location

    path = Path(__file__).resolve().parents[1] / 'shader_tool/converter-prototype/dds_header.py'
    spec = spec_from_file_location('dds_header', path)
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _content_key(path):
    with path.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    neighbor = path.with_suffix('.json') if path.suffix.lower() == '.csv' else None
    companion = None
    if neighbor is not None and neighbor.is_file():
        with neighbor.open('rb') as stream:
            companion = hashlib.file_digest(stream, 'sha256').hexdigest()
    return hashlib.sha256(json.dumps([_PARSER_ID, path.suffix.lower(), digest, companion]).encode()).hexdigest()


def _metadata(path):
    """Reuse standalone inspection across CLI, packing and GUI jobs by content.

    This caches structural metadata only, never dependency resolution or runtime
    compatibility. CSV's optional JSON companion participates in invalidation.
    A missing/unwritable cache simply leaves ordinary inspection available.
    """
    stat = path.stat()
    key = _content_key(path)
    configured = os.environ.get('RESOURCE_PORT_INSPECTION_CACHE')
    cache = (
        (rut_paths.WORKSPACE / '.cache/porting-inspection')
    )
    if configured is None:
        try:
            from universal_project import cache_path

            cache = cache_path('asset-inspection', fallback=cache)
        except ImportError:
            pass
    entry = cache / (key + '.json') if cache is not None else None
    if entry is not None:
        try:
            if entry.stat().st_size <= 65536:
                saved = json.loads(entry.read_text(encoding='utf-8'))
                if saved.get('key') == key and isinstance(saved.get('metadata'), dict):
                    return saved['metadata']
        except (OSError, ValueError, TypeError):
            pass
    # Include the digest in the memory-cache key too: same-size files with
    # restored timestamps must not reuse metadata from different contents.
    result = dict(_inspect(str(path), stat.st_size, stat.st_mtime_ns, key))
    current = path.stat()
    if (
        entry is not None
        and result.get('verified')
        and (current.st_size, current.st_mtime_ns, current.st_ctime_ns)
        == (stat.st_size, stat.st_mtime_ns, stat.st_ctime_ns)
    ):
        # Reserve one slot per content key. Keep slow writes outside the lock.
        with _CACHE_LOCK:
            if cache not in _CACHE_COUNTS:
                try:
                    cache.mkdir(parents=True, exist_ok=True)
                    _CACHE_COUNTS[cache] = sum(1 for _ in cache.glob('*.json'))
                except OSError:
                    return result
            if _CACHE_COUNTS[cache] >= 4096 or entry in _PENDING:
                return result
            _PENDING.add(entry)
            _CACHE_COUNTS[cache] += 1
        temporary = entry.with_name(entry.name + '.' + uuid.uuid4().hex + '.tmp')
        published = False
        try:
            # A matching concurrent inspection may already have published
            # after this reader missed. Replacing it consumes no new slot.
            replacing = entry.is_file()
            temporary.write_text(json.dumps({'key': key, 'metadata': result}), encoding='utf-8')
            os.replace(temporary, entry)
            published = True
        except OSError:
            pass
        finally:
            with _CACHE_LOCK:
                _PENDING.remove(entry)
                if not published or replacing:
                    _CACHE_COUNTS[cache] -= 1
            if not published:
                try:
                    temporary.unlink(missing_ok=True)
                except OSError:
                    pass
    return result


# Asset header versions written per RPak version: <RUT>/profiles/formats/rpak-container.json.
_ASSET_VERSIONS = json.loads(
    (rut_paths.ROOT / 'formats/profiles/formats/rpak-container.json').read_text(encoding='utf-8')
)['asset_versions']


def asset_versions(pak_version=None):
    """Asset header version per asset type for an RPak version (default: the profiled target)."""
    key = str(_ASSET_VERSIONS['_target'] if pak_version is None else pak_version)
    return dict(_ASSET_VERSIONS.get(key, {}))


def inspect(path, pak_version=8):
    p = Path(path).resolve()
    data = _metadata(p)
    version = asset_versions(pak_version).get(data.get('type'))
    data['file_format'] = data.get('file_format', p.suffix.lstrip('.').upper() if data['verified'] else 'Unverified')
    data['file_version_label'] = (
        str(data['file_version'])
        if data.get('file_version') is not None
        else ('Not stored' if data['verified'] else 'Unverified')
    )
    data['file_version_note'] = (
        'Version explicitly stored in the standalone file header/wrapper, not the RPAK asset version. '
        + data.get('source_note', '')
    )
    data['output_version'] = version
    data['version_label'] = f'v{version}' if version is not None else 'Unsupported'
    data['version_note'] = (
        'Output asset version from the inspected RePak 1.4 schema; not the source file header version. Other RePak '
        'builds may differ. '
        + data.get('source_note', '')
    )
    return data


@lru_cache(maxsize=1024)
def _inspect(filename, size, mtime, content_key=None):
    p = Path(filename)
    ext = p.suffix.lower()
    out = {'type': '', 'verified': False, 'source_note': '', 'error': ''}
    try:
        with p.open('rb') as f:
            h = f.read(256)

        def need(ok, message):
            if not ok:
                raise ValueError(message)

        def u32(offset):
            return struct.unpack_from('<I', h, offset)[0]

        if ext in ['.rmdl', '.rrig', '.mdl']:
            need(size >= 256 and h[:4] == b'IDST', 'Invalid/truncated MDL or RMDL signature')
            version = u32(4)
            length = u32(80)
            need(length >= 256 and length <= size, 'Model header length exceeds available file data')
            t = 'arig' if ext == '.rrig' else 'mdl_'
            out.update(
                type=t,
                file_version=version,
                source_note=(
                    f'{"RRIG" if t == "arig" else "MDL" if ext == ".mdl" else "RMDL"} file header: {version}. '
                    'Original RPAK asset version is not stored here.'
                ),
            )
            need(
                version == 54,
                'MDL/RMDL header '
                + str(version)
                + ' requires conversion or an unsupported-layout decoder before this RePak build',
            )
            # This is a signature/header check, not universal v54 layout decoding.
            if t == 'arig':
                need(u32(236) == 0, 'RRIG unexpectedly contains model bodyparts')
        elif ext == '.dds':
            info = _dds_reader().read(p)
            out.update(
                type='txtr',
                source_note='DDS header:124 bytes. DDS does not record its originating RPAK texture asset version.',
            )
            out['texture'] = {
                'width': info.width,
                'height': info.height,
                'depth': info.depth,
                'mips': info.mips,
                'fourcc': info.marker.decode('ascii', errors='replace'),
                'dxgi_format': info.format,
            }
        elif ext == '.rseq':
            need(size >= 208, 'RSEQ descriptor is truncated')
            b = p.read_bytes()
            i32 = lambda offset: struct.unpack_from('<i', b, offset)[0]
            for offset in [i32(4), i32(8)]:
                need(0 <= offset < size and b.find(b'\0', offset) != -1, 'RSEQ name string lies outside the file')
            x, y = i32(68), i32(72)
            table = i32(60)
            need(x >= 0 and y >= 0, 'Invalid negative RSEQ blend grid dimension')
            need(0 <= table <= size and table + x * y * 4 <= size, 'RSEQ animation-offset table is truncated')
            for j in range(x * y):
                a = i32(table + j * 4)
                need(0 <= a <= size - 52, 'RSEQ animation descriptor lies outside the file')
                fps = struct.unpack_from('<f', b, a + 8)[0]
                frames = i32(a + 16)
                need(math.isfinite(fps) and fps > 0 and frames >= 1, 'Invalid RSEQ animation timing')
            out.update(
                type='aseq',
                source_note='Classic RSEQ descriptor structure checked. Source RPAK version is not embedded; output '
                    'v7 is the target, not a proven source-version stamp.',
            )
        elif ext == '.msw':
            need(size >= 5 and h[:3] == b'MSW', 'Invalid/truncated MSW signature')
            need(h[3] == 3 and h[4] in [0, 1], 'Unsupported MSW wrapper version or subtype')
            out.update(
                type='shdr' if h[4] == 0 else 'shds',
                file_version=h[3],
                source_note=f'MSW wrapper version:{h[3]}; wrapper version differs from the shader asset version.',
            )
        elif ext in ['.txan', '.anir', '.ruip']:
            magic, t = {'.txan': (b'TXAN', 'txan'), '.anir': (b'ANIR', 'anir'), '.ruip': (b'RUIP', 'ui')}[ext]
            need(size >= 16 and h[:4] == magic, 'Invalid/truncated ' + ext[1:] + ' header')
            filever, assetver = struct.unpack_from('<HH', h, 4)
            need(filever == 1, 'Unsupported wrapper file version')
            out.update(
                type=t, file_version=filever, source_note=f'Wrapper version:{filever}; stored asset version:{assetver}.'
            )
        elif ext == '.csv':
            neighbor = p.with_suffix('.json')
            if neighbor.is_file():
                j = json.loads(neighbor.read_text(encoding='utf-8-sig'))
                if isinstance(j, dict) and 'extraDataSizeIndex' in j:
                    out.update(type='stlt', source_note='Settings-layout CSV with matching JSON metadata.')
                    return out | {'verified': True}
            with p.open(encoding='utf-8-sig', newline='') as f:
                rows = list(csv.reader(f))
            if (
                rows
                and rows[0] == ['hash', 'subtitle']
                and all(
                    len(row) == 2 and len(row[0]) == 8 and all(c in '0123456789abcdefABCDEF' for c in row[0])
                    for row in rows[1:]
                )
            ):
                out.update(type='subt', source_note='Native subtitle hash and text entries.')
                return out | {'verified': True}
            allowed = {'bool', 'int', 'float', 'vector', 'string', 'asset', 'asset_noprecache'}
            need(
                len(rows) >= 3 and len(rows[0]) > 0 and all(len(r) == len(rows[0]) for r in rows),
                'Datatable CSV needs column names, data rows and a final types row',
            )
            need(
                all(t.strip().lower() in allowed for t in rows[-1]),
                'CSV does not contain a recognized RePak datatable types row',
            )
            out.update(
                type='dtbl',
                source_note='CSV datatable schema checked; asset version is selected by target RPAK version.',
            )
        elif ext == '.json':
            j = json.loads(p.read_text(encoding='utf-8-sig'))
            need(isinstance(j, dict), 'Asset JSON must be an object')
            candidates = []
            exported_atlas = j.get('type') == 'uimg'
            if exported_atlas:
                columns, rows = j.get('columns'), j.get('rows')
                need(
                    isinstance(columns, list)
                    and all(isinstance(c, str) for c in columns)
                    and len(columns) == len(set(columns))
                    and {'hash', 'name', 'width', 'height', 'u', 'v', 'size_u', 'size_v'} <= set(columns),
                    'Invalid UIMG table columns',
                )
                need(isinstance(rows, list), 'Expected exported UIMG image rows')
                for row in rows:
                    need(isinstance(row, list) and len(row) == len(columns), 'Invalid UIMG row width')
                    fields = dict(zip(columns, row))
                    need(
                        all(
                            isinstance(fields[k], (int, float, str))
                            for k in ('width', 'height', 'u', 'v', 'size_u', 'size_v')
                        )
                        and all(str(fields[k]).isdecimal() and int(fields[k]) > 0 for k in ('width', 'height'))
                        and all(math.isfinite(float(fields[k])) for k in ('u', 'v', 'size_u', 'size_v')),
                        'Invalid UIMG image extents',
                    )
                candidates.append('uimg')
            if isinstance(j.get('shaderType'), str) and isinstance(j.get('shaderSet'), str):
                candidates.append('matl')
            if j.get('schema') == 'resource-structured-asset-v1' and j.get('asset_type') in ('stgs', 'stlt'):
                d = j.get('data')
                d = d if isinstance(d, dict) else {}
                layout = d.get('layout') if j['asset_type'] == 'stgs' else d
                need(
                    isinstance(layout, dict) and {'fields', 'stride', 'array_count', 'extra_index'} <= layout.keys(),
                    'Missing native settings layout metadata. Re-export the source with current RUT.',
                )
                candidates.append(j['asset_type'])
            if isinstance(j.get('layoutAsset'), str):
                candidates.append('stgs')
            if isinstance(j.get('extraDataSizeIndex'), int):
                candidates.append('stlt')
            if isinstance(j.get('materials'), list):
                candidates.append('mt4a')
            if j.get('schema') == 'resource-companion-v1' and isinstance(j.get('data'), dict):
                table = j['data']
                columns = table.get('columns')
                if (
                    j.get('type') == 'txls'
                    and isinstance(columns, list)
                    and {'Name', 'GUID'} <= {c for c in columns if isinstance(c, str)}
                    and isinstance(table.get('rows'), list)
                ):
                    candidates.append('txls')
                if j.get('type') == 'rlcd' and all(
                    isinstance(table.get(k), (int, float)) for k in ('pixelScaleX1', 'waveOffset')
                ):
                    candidates.append('rlcd')
            if isinstance(j.get('textures'), list):
                candidates.append('txls')
            if isinstance(j.get('atlas'), str) and isinstance(j.get('images'), list):
                candidates.append('uimg')
            if all(isinstance(j.get(k), (int, float)) for k in ['pixelScaleX1', 'waveOffset']):
                candidates.append('rlcd')
            if j.get('_type') == 'Ptch' and isinstance(j.get('entries'), list):
                candidates.append('Ptch')
            need(len(candidates) == 1, 'JSON schema is ambiguous or not recognized; asset type cannot be verified')
            out.update(
                type=candidates[0],
                source_note=(
                    'ReSearch UIMG table identified. Convert the atlas dependency and image rows before packing.'
                    if exported_atlas
                    else 'Build-time JSON schema identified; original RPAK asset version is not encoded in this JSON.'
                ),
            )
        else:
            raise ValueError('Unsupported source format; conversion may be required')
        out['verified'] = True
    except (ValueError, OSError, struct.error, UnicodeError) as ex:
        out['error'] = str(ex)
    return out
