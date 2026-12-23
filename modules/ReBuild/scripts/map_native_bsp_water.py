"""Original bounded read-only BSP47 water inspection within Universal Tool.

No target code is loaded or executed. External lumps must be explicitly supplied
as decoded ReSearch exports in one folder; this never opens game VPKs itself.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


import rut_paths
from pathlib import Path
import argparse
import hashlib
import json
import math
import struct

# Header layout (lump table offset/entry size/lump count) from the rBSP47 profile.
FORMAT = json.loads(
    (Path(__file__).resolve().parents[3] / 'formats/profiles/formats/rbsp47.json').read_text(encoding='utf-8')
)
LUMP_COUNT = FORMAT['header']['lump_count']
HEADER = FORMAT['header']['lump_table_offset'] + LUMP_COUNT * FORMAT['header']['lump_entry_size']
# BSP lump offsets/lengths are signed 32-bit fields: the format's file extent.
MAX_FILE = 0x7FFFFFFF


def external_lump_path(folder, bsp_name, number):
    """Sibling lump file. The engine formats the id as %.4X, shipped files use lowercase hex."""
    names = [f'{bsp_name}.{number:04x}.bsp_lump', f'{bsp_name}.{number:04X}.bsp_lump']
    return next((Path(folder) / name for name in names if (Path(folder) / name).is_file()), Path(folder) / names[0])


def read_external_lump(path, length):
    """Return the lump bytes and the file size.

    The engine takes the lump size from the header filelen, also for external
    files. Bytes past it are not part of the lump; a shorter file is truncated.
    """
    if not path.is_file():
        raise ValueError(f'External lump file is missing: {path}')
    with path.open('rb') as source:
        return source.read(length), path.stat().st_size


def engine_header(header):
    """(version, map revision, last lump id) of an rBSP header the Season 3 loader accepts, else None.

    The loader takes the header versions of the profile's accepted_versions, never reads the map
    revision, and treats every lump above the stored last id as empty
   .
    """
    if len(header) < 16:
        return None
    magic, version, revision, last = struct.unpack_from('<4s3I', header)
    if magic != FORMAT['magic'].encode() or version not in FORMAT['header']['accepted_versions']:
        return None
    return version, revision, last


def engine_header_text():
    """The accepted headers in words, for error messages."""
    versions = FORMAT['header']['accepted_versions']
    return f"{FORMAT['magic']} version {min(versions)} to {max(versions)}"


def versioned(entry, version):
    """A profile lump entry as the given header version stores it.

    An entry with an older_layout uses it while the version is below that layout's below_version.
    """
    older = entry.get('older_layout')
    return {**entry, **older} if older and version < older['below_version'] else entry


def level_info(data, version):
    """Lump 0x7B as a dict of the profile's level_info fields.

    Header versions below 46 store no static_prop_base; the key is then None.
    """
    layout = versioned(FORMAT['lumps']['level_info'], version)
    if len(data) != layout['stride']:
        raise ValueError(f"LevelInfo of BSP version {version} has {layout['stride']} bytes, not {len(data)}")
    row = dict(zip(layout['fields'], struct.unpack(layout['format'], data)))
    row.setdefault('static_prop_base', None)
    return row


def vertex_lump_layout(version, mesh_flags):
    """(lump id, record size) of the vertex lump a mesh with these flags uses in that header version."""
    mask = FORMAT['mesh_flags']['shader_mask']
    kind = (mesh_flags & mask) // (mask & -mask)
    entry = next(
        value
        for name, value in FORMAT['lumps'].items()
        if name.startswith('vertices_') and value.get('type') == kind
    )
    return entry['id'], versioned(entry, version)['stride']


def inspect_water(
    path,
    lump_folder=None,
    max_rows=None,
    include_meshes=False,
    material_substring='water',
    vertex_samples=0,
    vertex_lump=None,
):
    path = Path(path).resolve()
    # max_rows is an optional caller sample size; None reports every row.
    if max_rows is not None and max_rows < 1:
        raise ValueError('Water inspection row count must be positive')
    max_rows = math.inf if max_rows is None else max_rows
    if vertex_samples < 0 or not material_substring:
        raise ValueError('Invalid material filter/vertex sample count')
    size = path.stat().st_size
    if not HEADER <= size <= MAX_FILE:
        raise ValueError('BSP header/file exceeds bounded profile')
    with path.open('rb') as source:
        header = source.read(HEADER)
    accepted = engine_header(header)
    if accepted is None:
        raise ValueError(f'Water inspector reads {engine_header_text()} only')
    version, revision, last = accepted
    # A lump above the header's last id is empty for the loader, whatever its row holds.
    descriptors = [
        struct.unpack_from(
            FORMAT['header']['lump_entry_format'],
            header,
            FORMAT['header']['lump_table_offset'] + i * FORMAT['header']['lump_entry_size'],
        )
        if i <= last
        else (0, 0, 0, 0)
        for i in range(LUMP_COUNT)
    ]
    for offset, length, lump_version, fourcc in descriptors:
        if offset > 0x7FFFFFFF or length > MAX_FILE or lump_version > 0x7FFFFFFF:
            raise ValueError('Negative/excessive BSP descriptor')
        if length and offset >= HEADER and offset <= size and length <= size - offset and offset % 4:
            raise ValueError('Unaligned internal BSP lump')
    folder = Path(lump_folder).resolve() if lump_folder else None
    selected_bytes = 0
    evidence = []
    truncated = {}
    payloads = {}

    def lump(number):
        nonlocal selected_bytes
        if number in payloads:
            return payloads[number]
        offset, length, lump_version, fourcc = descriptors[number]
        if not length:
            return b''
        if fourcc:
            raise ValueError(f'Compressed BSP lump{number:02x} needs a decoded profile')
        if offset >= HEADER and offset <= size and length <= size - offset:
            with path.open('rb') as source:
                source.seek(offset)
                data = source.read(length)
            file_bytes = len(data)
            origin = str(path)
        else:
            if folder is None:
                raise ValueError(f'Lump{number:02x} is external; supply --lump-folder with decoded ReSearch exports')
            external = external_lump_path(folder, path.name, number)
            if external.resolve().parent != folder or external.is_symlink():
                raise ValueError(f'External lump{number:02x} path mismatch')
            data, file_bytes = read_external_lump(external, length)
            origin = str(external)
        selected_bytes += len(data)
        if len(data) != length:
            truncated[f'{number:02x}'] = {'headerBytes': length, 'fileBytes': file_bytes}
        evidence.append(
            {
                'lump': number,
                'bytes': len(data),
                'headerBytes': length,
                'fileBytes': file_bytes,
                'version': lump_version,
                'sha256': hashlib.sha256(data).hexdigest(),
                'source': origin,
            }
        )
        payloads[number] = data
        return data

    water = lump(0x24)
    if len(water) % 12:
        raise ValueError('Leaf-water lump does not contain twelve-byte rows')
    report = {
        'schema': 'resource-native-bsp-water-v1',
        'input': str(path),
        'headerSha256': hashlib.sha256(header).hexdigest(),
        'version': version,
        'revision': revision,
        'waterRowCount': len(water) // 12,
        'rows': [],
        'evidence': evidence,
        'truncatedLumps': truncated,
        'passed': True,
        # Leaf water data is the only water lump the S3 engine loads; it never reads 0x2B-0x30.
        'waterLumpDescriptors': {
            '24': {
                'offset': descriptors[0x24][0],
                'bytes': descriptors[0x24][1],
                'version': descriptors[0x24][2],
                'fourCC': descriptors[0x24][3],
            }
        },
        'limits': [
            'Static records do not establish native semantics or engine acceptance.',
            'BSP47 alone does not identify an Apex season; later maps can share that version.',
            'Row+4 is retained as opaque bits/float observation; it is not assumed to be minimumZ.',
        ],
    }
    if water:
        textures, names, cells = lump(2), lump(15), lump(0x6B)
        if len(textures) % 16 or len(cells) % 8:
            raise ValueError('Texture-data/cell row width mismatch')
        counts = {}
        for at in range(0, len(cells), 8):
            index = struct.unpack_from('<h', cells, at + 6)[0]
            if index < -1 or index >= len(water) // 12:
                raise ValueError('Cell water index exceeds water table')
            counts[index] = counts.get(index, 0) + 1
        report['cellWaterIndexCounts'] = counts
        for at in range(0, min(len(water), max_rows * 12), 12):
            height, opaque, material = struct.unpack_from('<fII', water, at)
            if not math.isfinite(height) or material >= len(textures) // 16:
                raise ValueError('Water height/material identity invalid')
            name_at, width, tex_height, flags = struct.unpack_from('<4I', textures, material * 16)
            if name_at >= len(names):
                raise ValueError('Water material name offset exceeds name table')
            end = names.find(b'\0', name_at, min(len(names), name_at + 4097))
            if end < 0:
                raise ValueError('Water material name is unterminated or excessive')
            name = names[name_at:end].decode('utf-8', errors='strict')
            observed = struct.unpack('<f', struct.pack('<I', opaque))[0]
            report['rows'].append(
                {
                    'index': at // 12,
                    'surfaceHeight': height,
                    'opaque4Bits': f'{opaque:08x}',
                    'opaque4FloatObservation': observed if math.isfinite(observed) else None,
                    'opaque4FloatFinite': math.isfinite(observed),
                    'textureDataIndex': material,
                    'material': name,
                    'textureDataFlags': f'{flags:08x}',
                    'width': width,
                    'height': tex_height,
                }
            )
        report['rowsCapped'] = len(water) // 12 > max_rows
    if include_meshes:
        textures, names, sorts, meshes, level = (lump(i) for i in (2, 15, 0x52, 0x50, 0x7B))
        if len(textures) % 16 or len(sorts) % 12 or len(meshes) % 28:
            raise ValueError('Water mesh inspection requires texture16/sort12/mesh28')
        if len(textures) // 16 > 65536 or len(meshes) // 28 > 1000000:
            raise ValueError('Water mesh inspection exceeds bounded table counts')
        level = level_info(level, version)
        boundaries = (level['opaque_end'], level['decal_end'], level['vis_mesh_end'])
        if list(boundaries) != sorted(boundaries) or boundaries[-1] > len(meshes) // 28:
            raise ValueError('LevelInfo mesh boundaries are not ordered within the mesh table')
        material_rows = []
        water_materials = set()
        for material in range(len(textures) // 16):
            name_at, width, tex_height, flags = struct.unpack_from('<4I', textures, material * 16)
            if name_at >= len(names):
                raise ValueError('Texture name index exceeds names lump')
            end = names.find(b'\0', name_at, min(len(names), name_at + 4097))
            if end < 0:
                raise ValueError('Texture name is unterminated or excessive')
            name = names[name_at:end].decode('utf-8', errors='strict')
            if material_substring.lower() in name.lower():
                water_materials.add(material)
                material_rows.append(
                    {
                        'textureDataIndex': material,
                        'name': name,
                        'width': width,
                        'height': tex_height,
                        'textureDataFlags': f'{flags:08x}',
                    }
                )
        sort_materials = []
        for at in range(0, len(sorts), 12):
            material, lightmap, cubemap, unknown, vertex_offset = struct.unpack_from('<4HI', sorts, at)
            if material >= len(textures) // 16:
                raise ValueError('Material sort texture index outside table')
            sort_materials.append((material, vertex_offset, lightmap, cubemap, unknown))
        matches = []
        profile_counts = {}
        for index in range(len(meshes) // 28):
            at = index * 28
            material_sort = struct.unpack_from('<H', meshes, at + 22)[0]
            if material_sort >= len(sort_materials):
                raise ValueError('Mesh material-sort index outside table')
            material, vertex_offset, lightmap, cubemap, unknown = sort_materials[material_sort]
            if material not in water_materials:
                continue
            first_index = struct.unpack_from('<I', meshes, at)[0]
            triangles, first_vertex, vertex_count = struct.unpack_from('<3H', meshes, at + 4)
            flags = struct.unpack_from('<I', meshes, at + 24)[0]
            group = sum(index >= boundary for boundary in boundaries)
            key = f'flags={flags:08x};vertexBits={flags&0x600:03x};group={group}'
            profile_counts[key] = profile_counts.get(key, 0) + 1
            if len(matches) < max_rows:
                matches.append(
                    {
                        'meshIndex': index,
                        'textureDataIndex': material,
                        'materialSortIndex': material_sort,
                        'meshFlags': f'{flags:08x}',
                        'vertexBits': f'{flags&0x600:03x}',
                        'levelMeshRangeIndex': group,
                        'firstIndex': first_index,
                        'triangleCount': triangles,
                        'firstVertex': first_vertex,
                        'vertexCount': vertex_count,
                        'sortVertexOffset': vertex_offset,
                        'lightmapIndex': lightmap,
                        'cubemapIndex': cubemap,
                        'sortOpaqueShort': unknown,
                        'meshWordsHex': [f'{word:08x}' for word in struct.unpack_from('<7I', meshes, at)],
                        'meshOpaqueBytes10to21': list(meshes[at + 10 : at + 22]),
                        'meshOpaqueShort14': struct.unpack_from('<H', meshes, at + 14)[0],
                        'sortShorts': list(struct.unpack_from('<4H', sorts, material_sort * 12)),
                    }
                )
        report['waterMeshMetadata'] = {
            'materials': material_rows,
            'meshRows': matches,
            'matchingMeshCount': sum(profile_counts.values()),
            'profiles': profile_counts,
            'meshRowsCapped': sum(profile_counts.values()) > max_rows,
            'levelInfoFirstThreeMeshBoundaries': boundaries,
            'totalMeshes': len(meshes) // 28,
            'scope': 'Literal stock metadata, not a guessed semantic name for LevelInfo mesh ranges.',
        }
        if vertex_samples:
            if descriptors[3][1] % 12 or descriptors[0x1E][1] % 12:
                raise ValueError('Position/normal descriptor stride invalid')
            samples = []
            for mesh in matches:
                # Native 24cc80 derives selector from disk 400/200 bits, rather
                # than equating 200 with loop index 1. Record sizes by header version from the profile.
                number, stride = vertex_lump_layout(version, int(mesh['vertexBits'], 16))
                offset, length, lump_version, fourcc = descriptors[number]
                if fourcc or length % stride:
                    raise ValueError('Vertex lump does not match native format stride')
                expected = path.name + f'.{number:04x}.bsp_lump'
                if vertex_lump:
                    source_path = Path(vertex_lump).resolve()
                    if source_path.name.lower() != expected.lower() or not source_path.is_file():
                        raise ValueError('Explicit vertex lump basename mismatch')
                    base = 0
                elif offset >= HEADER and offset <= size and length <= size - offset:
                    source_path = path
                    base = offset
                else:
                    if folder is None:
                        raise ValueError('Vertex samples need decoded external vertex lump')
                    source_path = external_lump_path(folder, path.name, number).resolve()
                    base = 0
                    if source_path.parent != folder or not source_path.is_file():
                        raise ValueError('Vertex sidecar path mismatch or missing file')
                available = min(length, source_path.stat().st_size - base)
                if available < length:
                    truncated[f'{number:02x}'] = {'headerBytes': length, 'fileBytes': available}
                for local in range(min(mesh['vertexCount'], vertex_samples - len(samples))):
                    index = mesh['sortVertexOffset'] + mesh['firstVertex'] + local
                    at = index * stride
                    if at > length or stride > length - at:
                        raise ValueError('Vertex sample range/budget exceeded')
                    if stride > available - at:
                        break  # Past the end of a truncated file; reported in truncatedLumps.
                    with source_path.open('rb') as source:
                        source.seek(base + at)
                        data = source.read(stride)
                    if len(data) != stride:
                        raise ValueError('Truncated vertex sample')
                    selected_bytes += stride
                    words = struct.unpack('<' + 'I' * (stride // 4), data)
                    if words[0] >= descriptors[3][1] // 12 or words[1] >= descriptors[0x1E][1] // 12:
                        raise ValueError('Stock vertex position/normal index exceeds source table')
                    floats = struct.unpack('<' + 'f' * (stride // 4), data)
                    samples.append(
                        {
                            'meshIndex': mesh['meshIndex'],
                            'vertexIndex': index,
                            'vertexLump': f'{number:02x}',
                            'stride': stride,
                            'wordsHex': [f'{word:08x}' for word in words],
                            'floatObservations': [value if math.isfinite(value) else None for value in floats],
                            'bytes16to19': list(data[16:20]),
                            'positionIndex': words[0],
                            'normalIndex': words[1],
                            'sliceSha256': hashlib.sha256(data).hexdigest(),
                            'source': str(source_path),
                            'sourceOffset': base + at,
                        }
                    )
                if len(samples) == vertex_samples:
                    break
            report['waterMeshMetadata']['literalVertexSamples'] = samples
    report['selectedBytes'] = selected_bytes
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input', required=True, action='append')
    parser.add_argument('--lump-folder')
    parser.add_argument('--out', required=True)
    parser.add_argument('--max-rows', type=int, default=None)
    parser.add_argument(
        '--mesh-material-water',
        action='store_true',
        help='Inspect literal stock water-named texture/sort/mesh metadata and LevelInfo boundaries',
    )
    parser.add_argument('--material-substring', default='water')
    parser.add_argument('--vertex-samples', type=int, default=0)
    parser.add_argument(
        '--vertex-lump',
        help='Explicit decoded vertex sidecar for bounded literal samples; native flags choose format/stride',
    )
    args = parser.parse_args(argv)
    output = Path(args.out).resolve()
    if output.exists():
        raise ValueError('BSP water evidence output must be a new file')
    reports = []
    selected_total = row_total = 0
    for value in args.input:
        item = inspect_water(
            value,
            args.lump_folder,
            args.max_rows,
            args.mesh_material_water or bool(args.vertex_samples),
            args.material_substring,
            args.vertex_samples,
            args.vertex_lump,
        )
        selected_total += item['selectedBytes']
        row_total += len(item['rows'])
        reports.append(item)
    report = (
        reports[0]
        if len(reports) == 1
        else {
            'schema': 'resource-native-bsp-water-batch-v1',
            'passed': True,
            'inputs': reports,
            'waterRowCount': sum(value['waterRowCount'] for value in reports),
            'selectedBytes': sum(value['selectedBytes'] for value in reports),
        }
    )
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open('x', encoding='utf-8') as stream:
        json.dump(report, stream, indent=2, allow_nan=False)
    print(
        json.dumps(
            {
                'passed': True,
                'waterRowCount': report['waterRowCount'],
                'selectedBytes': report['selectedBytes'],
                'report': str(output),
            }
        )
    )
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
