"""Read-only structural identification, separate from RePackage's final asset parser.

Derived from r-ex/RePak/RSX layouts; preserves the distinction between source
header versions and RPAK asset versions. Never infers an RSEQ source version
from the filename alone.
"""

from pathlib import Path
from functools import lru_cache
import csv, json, struct, math

# First 4 bytes of the files that hold many assets.
PACKAGES = {b'RPak': 'RPAK', bytes.fromhex('3412aa55'): 'VPK'}


# The key that names the asset type in the files ReSearch writes, and the fields a file of a type is read from.
CLAIMS = {'resource-companion-v1': 'type', 'resource-structured-asset-v1': 'asset_type'}
NUMBER = (int, float)
FORMS = {
    'txls': (('data', dict), ('data/columns', list), ('data/rows', list)),
    'rlcd': (('data', dict), ('data/pixelScaleX1', NUMBER), ('data/waveOffset', NUMBER)),
    'mt4a': (('materials', list),),
    'hsys': (('slots', list),),
    'Ptch': (('entries', list),),
}


def _at(value, path):
    for key in path.split('/'):
        value = value.get(key) if isinstance(value, dict) else None
    return value


def _is_guid(value):
    if isinstance(value, str):
        digits = value.lower().removeprefix('0x')
        return 0 < len(digits) <= 16 and all(c in '0123456789abcdef' for c in digits)
    return isinstance(value, int) and not isinstance(value, bool) and 0 <= value < 1 << 64


@lru_cache(maxsize=None)
def _dds_reader():
    """RUT's shared DDS header reader, loaded by path because this module also runs on its own."""
    from importlib.util import module_from_spec, spec_from_file_location

    path = (Path(__file__).resolve().parents[3] / 'modules/RePort/porting/shader_tool/converter-prototype/dds_header.py')
    spec = spec_from_file_location('dds_header', path)
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


@lru_cache(maxsize=None)
def _asset_version_profile():
    path = (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/rpak-container.json')
    return json.loads(path.read_text(encoding='utf-8'))['asset_versions']


def target_pak_version():
    """RPak version written by default, from formats/profiles/formats/rpak-container.json."""
    return int(_asset_version_profile()['_target'])


def asset_versions(pak_version=None):
    """Asset header version per asset type for an RPak version (empty when the version is not profiled)."""
    key = str(target_pak_version() if pak_version is None else pak_version)
    return dict(_asset_version_profile().get(key, {}))


class DamagedJson(ValueError):
    """A JSON file that cannot be read as JSON."""


def read_json(path):
    try:
        return json.loads(path.read_text(encoding='utf-8-sig'))
    except json.JSONDecodeError as error:
        raise DamagedJson(
            f'{path.name} is not readable JSON: {error.msg}, line {error.lineno}, column {error.colno}'
        ) from error
    except UnicodeDecodeError as error:
        raise DamagedJson(f'{path.name} is not readable JSON: it is not UTF-8 text') from error


def inspect(path, pak_version=None, *, read=None):
    """read(path) returns the parsed content of a JSON file, for a caller that has it already."""
    p = Path(path)
    # Reading the header costs less than proving that an earlier answer is still true.
    data = _inspect(p, None, read) if read and p.suffix.lower() == '.json' else _inspect(p, p.stat().st_size, None)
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
        'Output asset version for the selected package profile. Source header versions can differ. '
        + data.get('source_note', '')
    )
    return data


def _inspect(p, size, read):
    ext = p.suffix.lower()
    out = {'type': '', 'verified': False, 'source_note': '', 'error': ''}
    try:
        h = b''
        if not read:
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
            label = 'RRIG' if t == 'arig' else 'MDL' if ext == '.mdl' else 'RMDL'
            out.update(
                type=t,
                file_version=version,
                source_note=f'{label} file header: {version}. Original RPAK asset version is not stored here.',
            )
            need(
                version == 54,
                'MDL/RMDL header '
                + str(version)
                + ' requires conversion or an unsupported-layout decoder before packing',
            )
            # Bone-table validation belongs to the selected model layout decoder.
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
                source_note=(
                    'Classic RSEQ descriptor structure checked. Source RPAK version is not embedded; '
                    'output v7 is the target, not a proven source-version stamp.'
                ),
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
                j = read_json(neighbor)
                if isinstance(j, dict) and 'extraDataSizeIndex' in j:
                    out.update(type='stlt', source_note='Settings-layout CSV with matching JSON metadata.')
                    return out | {'verified': True}
            with p.open(encoding='utf-8-sig', newline='') as f:
                rows = list(csv.reader(f))
            if rows and rows[0] in (['hash', 'subtitle'], ['token', 'subtitle']):
                for number, row in enumerate(rows[1:], 1):
                    need(
                        not row
                        or len(row) == 2
                        and (
                            rows[0][0] == 'token' or len(row[0]) == 8 and all(c in '0123456789abcdefABCDEF' for c in row[0])
                        ),
                        f'Subtitle {number} needs a {rows[0][0]} and a text: ' + ','.join(row)[:60],
                    )
                out.update(type='subt', source_note='Native subtitle hash and text entries.')
                return out | {'verified': True}
            allowed = {'bool', 'int', 'float', 'vector', 'string', 'asset', 'asset_noprecache'}
            need(
                len(rows) >= 3 and len(rows[0]) > 0 and all(len(r) == len(rows[0]) for r in rows),
                'Datatable CSV needs column names, data rows and a final types row',
            )
            need(
                all(t.strip().lower() in allowed for t in rows[-1]),
                'CSV does not contain a recognized datatable types row',
            )
            out.update(
                type='dtbl',
                source_note='CSV datatable schema checked; asset version is selected by target RPAK version.',
            )
        elif ext == '.json':
            j = read(p) if read else read_json(p)
            need(isinstance(j, dict), 'Asset JSON must be an object')
            candidates = []
            exported_atlas = j.get('type') == 'uimg' and 'schema' not in j
            # The type the file itself names. Such a file is an asset, also when the rest of it is damaged.
            said = 'uimg' if exported_atlas else j.get(CLAIMS.get(str(j.get('schema')), '_type'))
            if said:
                out['said'] = str(said)
                need(j.get('guid', 0) == 0 or _is_guid(j['guid']), f"'guid' is no GUID: {str(j.get('guid'))[:40]}")
                need(j.get('version', 0) is not None, "'version' is empty")
                out['source_version'] = j.get('version')
            if exported_atlas:
                columns, rows = j.get('columns'), j.get('rows')
                need(
                    isinstance(columns, list)
                    and all(isinstance(c, str) for c in columns)
                    and len(columns) == len(set(columns))
                    and {'hash', 'name', 'width', 'height', 'u', 'v', 'size_u', 'size_v'} <= set(columns),
                    'Invalid UIMG table columns',
                )
                need(isinstance(j.get('name', ''), str), "'name' of the atlas is no text")
                links = j.get('dependencies', [])
                need(isinstance(links, list) and len(links) == 1 and isinstance(links[0], str) and _is_guid(links[0]),
                     "'dependencies' has to be a list with the GUID of the 1 atlas picture")
                need(isinstance(j.get('slice_descriptors', []), list), "'slice_descriptors' has to be a list")
                need(isinstance(rows, list), 'Expected exported UIMG image rows')
                for row in rows:
                    need(isinstance(row, list) and len(row) == len(columns), 'Invalid UIMG row width')
                    fields = dict(zip(columns, row))
                    need(isinstance(fields['name'], str) and isinstance(fields['hash'], str) and _is_guid(fields['hash']),
                         f"Picture {rows.index(row)} has a wrong 'name' or 'hash'")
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
                    and all(isinstance(c, str) for c in columns)
                    and {'Name', 'GUID'} <= set(columns)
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
            if j.get('schema') == 'resource-structured-asset-v1' and j.get('asset_type') == 'rson':
                need(isinstance(j.get('data'), (dict, list)), 'An RSON export needs an object or array')
                candidates.append('rson')
            if j.get('schema') == 'resource-font-native-v1':
                need(
                    j.get('version') == 7 and isinstance(j.get('blocks'), list) and isinstance(j.get('relocations'), list),
                    'Native font data needs version 7, blocks and relocations',
                )
                candidates.append('font')
            if j.get('_type') == 'hsys' and isinstance(j.get('slots'), list):
                candidates.append('hsys')
            if j.get('_type') == 'Ptch' and isinstance(j.get('entries'), list):
                candidates.append('Ptch')
            if not candidates and str(said) in FORMS:
                field = next((path for path, kinds in FORMS[said] if not isinstance(_at(j, path), kinds)), 'data/columns')
                need(False, f"The file says it is {said}, but '{field}' is missing or wrong")
            need('_type' not in j or not candidates or j['_type'] in candidates,
                 f"'_type' says {str(j.get('_type'))[:40]}, but the file is {', '.join(candidates)}")
            need(len(candidates) == 1, 'JSON schema is ambiguous or not recognized; asset type cannot be verified')
            out.update(
                type=candidates[0],
                source_note=(
                    'ReSearch UIMG table identified. Convert the atlas dependency and image rows before packing.'
                    if exported_atlas
                    else 'Build-time JSON schema identified; original RPAK asset version is not encoded in this JSON.'
                ),
            )
        elif ext == '.rson':
            text = p.read_text(encoding='utf-8-sig')
            need(text.strip() and '\0' not in text, 'RSON text is empty or contains NUL')
            out.update(type='rson', source_note='RSON text; RePackage checks its syntax during the build.')
        else:
            with p.open('rb') as file:
                head = file.read(4)
            kind = PACKAGES.get(head)
            need(
                kind is None,
                f'This {kind} is a package of assets, not 1 asset. Open it in ReSearch and send the assets you want from '
                'there, or add it to Source packages to find missing files in it',
            )
            raise ValueError(f'{ext or "A file without an extension"} files have no conversion here')
        out['verified'] = True
    except DamagedJson as ex:
        out.update(error=str(ex), damaged=True)
    except (ValueError, OSError, struct.error, UnicodeError, csv.Error) as ex:
        out['error'] = str(ex)
    return out
