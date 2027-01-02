"""Original source runtime cubemap dependency stage; fixed native map route, no fake cube."""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'foundation/scripts'))
import rut_paths  # noqa: E402  (finds every scripts folder and the workspace)


from map_naming import is_map_name
from pathlib import Path
import hashlib
import io
import zipfile
import re
import struct

from universal_map_environment_assets import _read, _sha, _write



def _samples(path):
    path = Path(path).resolve(strict=True)
    size = path.stat().st_size
    if size < 2064:  # BSP37 header: 16 bytes + 128 lump descriptors of 16 bytes
        raise ValueError('Source cubemap BSP is shorter than the BSP37 header')
    with path.open('rb') as stream:
        header = stream.read(2064)
        if struct.unpack_from('<4I', header)[:2] != (0x50534272, 37) or struct.unpack_from('<I', header, 12)[0] != 127:
            raise ValueError('Source cubemaps require decoded internal TF|2 BSP37')
        pak_descriptor = struct.unpack_from('<4I', header, 16 + 40 * 16)
        start, length, version, compressed = struct.unpack_from('<4I', header, 16 + 42 * 16)
        if (
            compressed
            or version != 0
            or start < 2064
            or start > size
            or length > size - start
            or length % 16
            or not length
        ):
            raise ValueError('Source cubemap samples require bounded nonempty native 16-byte rows')
        stream.seek(start)
        payload = stream.read(length)
    rows = []
    for ordinal, (x, y, z, tail) in enumerate(struct.iter_unpack('<3iI', payload)):
        rows.append(dict(ordinal=ordinal, origin=[x, y, z], source_tail_word=tail))
    return path, payload, rows, pak_descriptor


def prepare(request, host):
    if request.get('action') == 'inspect-runtime':
        return _runtime_names(request)
    if request.get('action') == 'vtf-contract':
        return _vtf_contract(request)
    source, samples, rows, pak_descriptor = _samples(request['source_bsp'])
    source_sha = _sha(source)
    if request.get('source_sha256', source_sha) != source_sha:
        raise ValueError('Source cubemap BSP hash differs from request')
    source_map = request.get('source_map', source.stem)
    target_map = request['map']
    if any(not is_map_name(n) for n in (source_map, target_map)):
        raise ValueError('Runtime cubemaps require bounded native source/target map names')
    output = Path(request['out']).resolve()
    if output.exists() or not output.parent.is_dir():
        raise ValueError('Runtime cubemaps need a fresh output directory')
    output.mkdir()
    with (output / 'cubemap-samples.bin').open('xb') as stream:
        stream.write(samples)
    report = dict(
        schema='resource-map-runtime-cubemaps-v1',
        source_sha256=source_sha,
        map=target_map,
        source_map=source_map,
        source_pakfile_descriptor=list(pak_descriptor),
        samples_file=str(output / 'cubemap-samples.bin'),
        samples_sha256=hashlib.sha256(samples).hexdigest(),
        sample_count=len(rows),
        samples=rows,
        engine_ready=False,
        native_route='materials/maps/<target_map>/cubemaps.hdr.vtf in the map VPK; 1 frame per sample',
        source_loader='TF2 source samples retain 16-byte rows; target1402526E0 reads int3 and ignores tail',
        pending=[],
    )
    # S3 reads the samples' texture only as materials/maps/<map>/cubemaps.hdr.vtf, so the samples are attached
    # only together with the source VTF embedded in the BSP.
    wanted = 'materials/maps/' + source_map + '/cubemaps.hdr.vtf'
    if pak_descriptor[1]:
        start, length, version, compressed = pak_descriptor
        if compressed or version != 0 or start < 2064 or start + length > source.stat().st_size:
            raise ValueError('Embedded source PAK descriptor is compressed or lies outside the BSP')
        with source.open('rb') as stream:
            stream.seek(start)
            pak = stream.read(length)
        with zipfile.ZipFile(io.BytesIO(pak)) as archive:
            infos = archive.infolist()
            candidates = [i for i in infos if i.filename.replace('\\', '/').lower() == wanted]
            report['embedded_cubemap_names'] = [i.filename for i in infos if 'cubemap' in i.filename.lower()][:64]
            if len(candidates) > 1:
                raise ValueError('Embedded source HDR cubemap VTF is ambiguous')
            if candidates:
                info = candidates[0]
                if info.file_size < 80 or info.flag_bits & 1:  # 80 = VTF 7.x minimum header
                    raise ValueError('Embedded source cube VTF is encrypted or truncated')
                with archive.open(info) as stream:
                    data = stream.read(info.file_size + 1)
                if len(data) != info.file_size or data[:4] != b'VTF\0':
                    raise ValueError('Embedded cube VTF payload differs from ZIP metadata')
                path = output / 'source-cubemaps.hdr.vtf'
                with path.open('xb') as stream:
                    stream.write(data)
                report['source_vtf'] = dict(
                    path=str(path),
                    sha256=hashlib.sha256(data).hexdigest(),
                    source_member=info.filename,
                    version=list(struct.unpack_from('<2I', data, 4)),
                    width=struct.unpack_from('<H', data, 16)[0],
                    height=struct.unpack_from('<H', data, 18)[0],
                    flags=struct.unpack_from('<I', data, 20)[0],
                    frames=struct.unpack_from('<H', data, 24)[0],
                    first_frame=struct.unpack_from('<H', data, 26)[0],
                    image_format=struct.unpack_from('<I', data, 52)[0],
                    mips=data[56],
                )
                if report['source_vtf']['frames'] != len(rows):
                    raise ValueError('Embedded cube VTF frame count differs from the BSP cubemap samples')
                report['runtime_vtf'] = 'materials/maps/' + target_map + '/cubemaps.hdr.vtf'
    if 'source_vtf' not in report:
        report['pending'].append(
            'Source BSP embeds no cubemaps.hdr.vtf; cubemap samples are not attached and the map uses the default reflection'
        )
    _write(output / 'cubemaps.json', report)
    return report


def _runtime_names(request):
    """Only a bounded read-only named-texture lookup; never calls target code."""
    import native_runtime

    # The link the addresses below belong to (link time, image size): every patched copy of the program keeps both.
    expected = (1572481583, 0x2A5A2000)
    pid = request['pid']
    base = int(request['module_base'], 0)
    name = request['map']
    if type(pid) is not int or pid <= 0 or not is_map_name(name):
        raise ValueError('Runtime cube diagnostic needs explicit PID/map')
    output = Path(request['out']).resolve()
    if output.exists() or not output.parent.is_dir():
        raise ValueError('Runtime cube diagnostic output must be fresh')
    api = native_runtime.API()
    handle = api.require(api.k.OpenProcess(0x1000 | 0x10 | 0x00100000, False, pid))
    observed = []
    read_bytes = 0
    try:
        api.amd64(handle)
        def read(address, size):
            nonlocal read_bytes
            if read_bytes + size > 65536:
                raise ValueError('Runtime cube named lookup exceeded 64 KiB')
            item = api.read(handle, address, size)
            read_bytes += size
            if not item['complete']:
                raise ValueError('Runtime cube memory read failed: ' + str(item['error']))
            return bytes.fromhex(item['bytes'])

        header = base + struct.unpack('<I', read(base + 0x3C, 4))[0]
        found_link = struct.unpack('<I', read(header + 8, 4)) + struct.unpack('<I', read(header + 0x50, 4))
        if read(header, 4) != b'PE\0\0' or found_link != expected:
            raise ValueError('The running game is another build than the one these addresses belong to')

        def string(address):
            data = read(address, 256)
            if b'\0' not in data:
                raise ValueError('Runtime texture name exceeds 256 bytes')
            return data.split(b'\0', 1)[0].decode('ascii')

        # node24 left/right u16; name ptr+8; value ptr+16.
        wanted_names = request.get(
            'texture_names', ('maps/' + name + '/cubemaps.hdr', 'maps/' + name + '/cubemaps', 'engine/defaultcubemap')
        )
        if (
            not isinstance(wanted_names, (tuple, list))
            or not 1 <= len(wanted_names) <= 4
            or any(
                not isinstance(n, str) or not re.fullmatch(r'[a-z0-9_./-]{1,200}', n) or '..' in n for n in wanted_names
            )
        ):
            raise ValueError('Native texture queries need 1..4 bounded names')
        for wanted in wanted_names:
            found = None
            for label, rva in (('textures', 0x1986B68), ('aliases', 0x1986B98)):
                header = read(base + rva, 26)
                table = struct.unpack_from('<Q', header)[0]
                node = struct.unpack_from('<H', header, 24)[0]
                seen = set()
                for depth in range(32):
                    if node == 0xFFFF:
                        break
                    if node in seen:
                        raise ValueError('Runtime texture cache cycle')
                    seen.add(node)
                    row = read(table + node * 24, 24)
                    left, right = struct.unpack_from('<2H', row)
                    key, value = struct.unpack_from('<2Q', row, 8)
                    key = string(key)
                    if wanted.lower() == key.lower():
                        found = dict(query=wanted, cache=label, index=node, name=key, value=hex(value), depth=depth)
                        if label == 'textures' and value:
                            vt = struct.unpack('<Q', read(value, 8))[0]
                            found.update(
                                vtable=hex(vt),
                                name_getter=hex(struct.unpack('<Q', read(vt, 8))[0]),
                                error_getter=hex(struct.unpack('<Q', read(vt + 0x98, 8))[0]),
                            )
                            error_method = int(found['error_getter'], 16)
                            if error_method == base + 0x3D7940:
                                state = read(value + 0x14, 0x30)
                                found.update(
                                    is_error=bool(struct.unpack_from('<I', state, 4)[0] & 1),
                                    texture_flags=hex(struct.unpack_from('<I', state, 0)[0]),
                                    frames=struct.unpack_from('<H', state, 0x24)[0],
                                    mips=struct.unpack_from('<H', state, 0x22)[0],
                                    dimension_words_raw=list(struct.unpack_from('<6H', state, 0x14)),
                                )
                        elif label == 'aliases' and value:
                            found['alias'] = string(value)
                        break
                    node = left if wanted.lower() < key.lower() else right
                if found:
                    break
            observed.append(found or dict(query=wanted, found=False))
        world_address = struct.unpack('<Q', read(base + 0x1740D58, 8))[0]
        world_observation = dict(pointer=hex(world_address))
        if world_address:
            h = read(world_address + 0xF8, 0x88)
            world_observation.update(
                prop_mapping_count=struct.unpack_from('<I', h, 4)[0],
                prop_mapping=hex(struct.unpack_from('<Q', h, 8)[0]),
                probe_count=struct.unpack_from('<I', h, 0x10)[0],
                probes=hex(struct.unpack_from('<Q', h, 0x18)[0]),
                cube_sample_count=struct.unpack_from('<I', h, 0x74)[0],
                selected_cube=hex(struct.unpack_from('<Q', h, 0x80)[0]),
            )
        probe_comparison = []
        if request.get('source_probe_bsp'):
            source = Path(request['source_probe_bsp']).resolve(strict=True)
            if _sha(source) != request['source_sha256']:
                raise ValueError('Probe diagnostic source SHA mismatch')
            indices = request['probe_indices']
            if not isinstance(indices, list) or not 1 <= len(indices) <= 8:
                raise ValueError('Probe diagnostic needs 1..8 explicit rows')
            with source.open('rb') as source_stream:
                head = source_stream.read(2064)
                start, length, version, compressed = struct.unpack_from('<4I', head, 16 + 0x65 * 16)
                if version or compressed or length // 48 != world_observation['probe_count'] or length % 48:
                    raise ValueError('Native/source probe storage profile differs')
                pointer = int(world_observation['probes'], 16)
                for index in indices:
                    if type(index) is not int or not 0 <= index < length // 48:
                        raise ValueError('Probe row exceeds actual table')
                    source_stream.seek(start + index * 48)
                    desired = source_stream.read(48)
                    actual = read(pointer + index * 48, 48)
                    wanted = struct.unpack_from('<12h', desired)
                    loaded = struct.unpack_from('<12h', actual)
                    directions = {}
                    for axis, normal in {
                        'up': (0, 0, 1),
                        'down': (0, 0, -1),
                        'east': (1, 0, 0),
                        'west': (-1, 0, 0),
                        'north': (0, 1, 0),
                        'south': (0, -1, 0),
                    }.items():

                        def response(values):
                            return [
                                max(sum(values[c * 4 + k] * normal[k] for k in range(3)) + values[c * 4 + 3], 0) / 8192
                                for c in range(3)
                            ]

                        directions[axis] = dict(source_rgb=response(wanted), loaded_rgb=response(loaded))
                    probe_comparison.append(
                        dict(
                            index=index,
                            source_rgb_lobes=list(wanted),
                            loaded_rgb_lobes=list(loaded),
                            maximum_coefficient_delta=max(abs(x - y) for x, y in zip(wanted, loaded)),
                            responses=directions,
                        )
                    )
        prop_comparison = []
        if request.get('prop_ordinals'):
            serial = _read(request['serialization'])
            if serial['source_sha256'] != request['source_sha256']:
                raise ValueError('Prop diagnostic source differs')
            selected = request['prop_ordinals']
            if not isinstance(selected, list) or not 1 <= len(selected) <= 8:
                raise ValueError('Prop diagnostic row budget exceeded')
            e80 = struct.unpack('<Q', read(base + 0x1744E80, 8))[0]
            eb0 = struct.unpack('<Q', read(base + 0x1744EB0, 8))[0]
            source = Path(request['source_probe_bsp']).resolve(strict=True)
            with source.open('rb') as stream:
                head = stream.read(2064)
                map_start, map_len, _, _ = struct.unpack_from('<4I', head, 16 + 0x66 * 16)
                probe_start, _, _, _ = struct.unpack_from('<4I', head, 16 + 0x65 * 16)
                for target in selected:
                    rows = [x for x in serial['instances'] if x['target_ordinal'] == target]
                    if len(rows) != 1:
                        raise ValueError('Prop diagnostic target ordinal ambiguous')
                    row = rows[0]
                    source_ordinal = row['source_ordinal']
                    stream.seek(map_start + source_ordinal * 4)
                    source_probe = struct.unpack('<I', stream.read(4))[0]
                    actual_probe = struct.unpack(
                        '<I', read(int(world_observation['prop_mapping'], 16) + target * 4, 4)
                    )[0]
                    instance = read(e80 + target * 32, 32)
                    slot = struct.unpack_from('<I', instance, 8)[0] >> 1
                    lighting = list(struct.unpack('<20f', read(eb0 + slot * 80, 80)))
                    desired = None
                    if source_probe != 0xFFFFFFFF:
                        stream.seek(probe_start + source_probe * 48)
                        desired = [x / 8192 for x in struct.unpack_from('<12h', stream.read(48))]
                    prop_comparison.append(
                        dict(
                            source_ordinal=source_ordinal,
                            target_ordinal=target,
                            source_model=row['source_model'],
                            origin=row['origin'],
                            source_probe=source_probe,
                            loaded_probe=actual_probe,
                            native_lighting_slot=slot,
                            source_rgb_lobes=desired,
                            native_rgb_lobes=lighting[:12],
                            maximum_delta=max(abs(x - y) for x, y in zip(desired, lighting)) if desired else None,
                        )
                    )
        spatial_interface = struct.unpack('<Q', read(base + 0xB37C3C0, 8))[0]
        if spatial_interface:
            spatial_vtable = struct.unpack('<Q', read(spatial_interface, 8))[0]
            world_observation.update(
                spatial_interface=hex(spatial_interface),
                spatial_pretransform=hex(struct.unpack('<Q', read(spatial_vtable + 0x130, 8))[0]),
            )
        spatial_comparison = []
        if request.get('spatial_points'):
            points = request['spatial_points']
            if not isinstance(points, list) or not 1 <= len(points) <= 2:
                raise ValueError('Spatial query needs 1..2 points')
            source = Path(request['source_probe_bsp']).resolve(strict=True)
            with source.open('rb') as stream:
                head = stream.read(2064)
                ns, nl, _, _ = struct.unpack_from('<4I', head, 16 + 0x67 * 16)
                ls, ll, _, _ = struct.unpack_from('<4I', head, 16 + 0x68 * 16)
                ps, pl, _, _ = struct.unpack_from('<4I', head, 16 + 0x65 * 16)
                nodes = struct.unpack('<Q', read(world_address + 0x120, 8))[0]
                leaves = struct.unpack('<Q', read(world_address + 0x118, 8))[0]
                for point in points:
                    if len(point) != 3 or any(not isinstance(x, (float, int)) or abs(x) > 1e7 for x in point):
                        raise ValueError('Invalid spatial point')
                    pending = [(0, 0.0, (0.0, 0.0, 0.0))]
                    best = float('inf')
                    chosen = None
                    tested = 0
                    visited = 0
                    mismatch = 0
                    while pending:
                        index, bound, axis_bounds = pending.pop()
                        if bound >= best:
                            continue
                        while True:
                            if not 0 <= index < nl // 8 or visited >= 1024:
                                raise ValueError('Spatial node budget exceeded')
                            raw = read(nodes + index * 8, 8)
                            stream.seek(ns + index * 8)
                            mismatch += raw != stream.read(8)
                            visited += 1
                            word, count = struct.unpack('<2I', raw)
                            axis = word & 3
                            base_index = word >> 2
                            if axis == 3:
                                break
                            split = struct.unpack_from('<f', raw, 4)[0]
                            delta = point[axis] - split
                            sibling_bound = bound - axis_bounds[axis] + delta * delta
                            if sibling_bound < best:
                                b = list(axis_bounds)
                                b[axis] = delta * delta
                                pending.append((base_index + (1 if delta < 0 else 0), sibling_bound, tuple(b)))
                            index = base_index + (0 if delta < 0 else 1)
                        if base_index + count > ll // 20 or count > 4096:
                            raise ValueError('Spatial leaf range exceeds source')
                        for leaf in range(base_index, base_index + count):
                            raw = read(leaves + leaf * 20, 20)
                            stream.seek(ls + leaf * 20)
                            mismatch += raw != stream.read(20)
                            xyz = struct.unpack_from('<3f', raw)
                            probe, env = struct.unpack_from('<IH', raw, 12)
                            distance = sum((point[k] - xyz[k]) ** 2 for k in range(3))
                            tested += 1
                            if distance < best:
                                best = distance
                                chosen = dict(leaf=leaf, position=list(xyz), probe=probe, environment=env)
                        if tested >= 100:
                            break
                    if chosen is None or chosen['probe'] >= pl // 48:
                        raise ValueError('Spatial query did not select a valid probe')
                    stream.seek(ps + chosen['probe'] * 48)
                    wanted = struct.unpack_from('<12h', stream.read(48))
                    actual = struct.unpack_from(
                        '<12h', read(int(world_observation['probes'], 16) + chosen['probe'] * 48, 48)
                    )
                    spatial_comparison.append(
                        dict(
                            point=point,
                            selected=chosen,
                            distance_squared=best,
                            visited_nodes=visited,
                            tested_leaves=tested,
                            source_runtime_table_mismatches=mismatch,
                            source_rgb_lobes=list(wanted),
                            loaded_rgb_lobes=list(actual),
                            maximum_coefficient_delta=max(abs(x - y) for x, y in zip(wanted, actual)),
                            limitation='Measured native KD traversal on explicit input point; native virtual '
                                       'pre-transform and live object cache not invoked.',
                        )
                    )
        world_atlas = {}
        if request.get('world_atlas_bsp'):
            path = Path(request['world_atlas_bsp']).resolve(strict=True)
            with path.open('rb') as stream:
                h = stream.read(2064)
                vs, vl, _, _ = struct.unpack_from('<4I', h, 16 + 0x49 * 16)
                hs, hl, _, _ = struct.unpack_from('<4I', h, 16 + 0x53 * 16)
                stream.seek(hs)
                light_headers = stream.read(min(hl, 2048))
                root = struct.unpack('<Q', read(world_address + 0x90, 8))[0]
                cache = read(root, 0x48)
                count = struct.unpack_from('<I', cache, 8)[0]
                uv_pointer = struct.unpack_from('<Q', cache, 0x40)[0]
                if count < 12 or vl < 12 * 32:
                    raise ValueError('World native32 cache has fewer than 12 vertices')
                stream.seek(vs)
                disk = stream.read(12 * 32)
                actual = read(uv_pointer, 12 * 4)
                world_atlas = dict(
                    mesh_vertex_root=hex(root),
                    native32_count=count,
                    fixed_uv_pointer=hex(uv_pointer),
                    pages=[dict(type=t, width=w, height=h) for t, w, h in struct.iter_unpack('<IHH', light_headers)],
                    vertices=[
                        dict(
                            index=i,
                            disk_uv=list(struct.unpack_from('<2f', disk, i * 32 + 20)),
                            native_fixed_uv=list(struct.unpack_from('<2H', actual, i * 4)),
                        )
                        for i in range(12)
                    ],
                )
        if request.get('atlas_objects'):
            views = struct.unpack('<8Q', read(base + 0xD3FBF80, 64))
            chunks = struct.unpack('<Q', read(base + 0x27200588, 8))[0]
            identifiers = struct.unpack('<2H', read(base + 0x1322F68, 2) + read(base + 0x1322DF8, 2))
            count = (identifiers[1] - identifiers[0]) & 65535
            if count > 512:
                raise ValueError('Native texture metadata lookup exceeds 512 record budget')
            matches = []
            for block in range((count + 127) // 128):
                chunk = struct.unpack('<Q', read(chunks + block * 8, 8))[0]
                records = read(chunk, min(128, count - block * 128) * 88)
                for slot in range(len(records) // 88):
                    row = records[slot * 88 : (slot + 1) * 88]
                    view = struct.unpack_from('<Q', row, 24)[0]
                    if view and view in views:
                        matches.append(
                            dict(
                                table_index=block * 128 + slot,
                                view=hex(view),
                                atlas_slots=[i for i, x in enumerate(views) if x == view],
                                resource=hex(struct.unpack_from('<Q', row, 16)[0]),
                                dxgi_format=row[0x4B],
                                width=struct.unpack_from('<H', row, 0x56)[0],
                                height=struct.unpack_from('<H', row, 0x58)[0] if len(row) >= 0x5A else None,
                                metadata_hex=row[0x48:].hex(),
                            )
                        )
            world_atlas.update(texture_record_count=count, atlas_views=[hex(x) for x in views], texture_records=matches)
        report = dict(
            schema='resource-map-runtime-cubemap-name-observation-v1',
            pid=pid,
            module_base=hex(base),
            world=world_observation,
            probe_comparison=probe_comparison,
            prop_comparison=prop_comparison,
            spatial_comparison=spatial_comparison,
            world_atlas=world_atlas,
            binary_sha256=expected,
            read_bytes=read_bytes,
            textures=observed,
            limitations=[
                'ReadProcessMemory only, no target calls/debug attach/writes. Live cache changes are not atomic.'
            ],
        )
        output.mkdir()
        _write(output / 'runtime-textures.json', report)
        return report
    finally:
        api.k.CloseHandle(handle)


def _vtf_contract(request):
    assets_path = Path(request['cubemap_assets']).resolve(strict=True)
    assets = _read(assets_path)
    if assets.get('schema') != 'resource-map-runtime-cubemaps-v1' or not isinstance(assets.get('source_vtf'), dict):
        raise ValueError('Native VTF closure needs a genuine source-VTF cubemap receipt')
    name = assets['map']
    if not is_map_name(name):
        raise ValueError('Invalid native cubemap map scope')
    source = Path(assets['source_vtf']['path']).resolve(strict=True)
    if not source.is_file() or _sha(source) != assets['source_vtf']['sha256']:
        raise ValueError('Original source cubemap VTF changed')
    output = Path(request['out']).resolve()
    if output.exists() or not output.parent.is_dir():
        raise ValueError('VTF closure output must be fresh')
    report = dict(
        schema='resource-map-runtime-cubemap-vtf-v1',
        map=name,
        source_sha256=assets['source_sha256'],
        cubemap_assets=dict(path=str(assets_path), sha256=_sha(assets_path)),
        vtf=dict(
            path=str(source),
            sha256=_sha(source),
            bytes=source.stat().st_size,
            runtime_path='materials/maps/' + name + '/cubemaps.hdr.vtf',
        ),
        native_consumer='S31403D9FD0 uses materials/<normalized texture name>.vtf on named texture cache miss',
        engine_ready=False,
    )
    output.mkdir()
    _write(output / 'cubemap-vtf.json', report)
    return report


def ensure_vtf_contract(cubemap_assets_path, output_parent):
    """Delivery profiles derive this native dependency from the actual cube producer."""
    assets_path = Path(cubemap_assets_path).resolve(strict=True)
    assets = _read(assets_path)
    if not isinstance(assets.get('source_vtf'), dict):
        return None
    identity = _sha(assets_path)
    parent = Path(output_parent).resolve()
    parent.mkdir(parents=True, exist_ok=True)
    output = parent / ('cubemap-vtf-' + identity[:20])
    contract = output / 'cubemap-vtf.json'
    if contract.is_file():
        saved = _read(contract)
        row = saved.get('vtf', {})
        if (
            saved.get('schema') != 'resource-map-runtime-cubemap-vtf-v1'
            or saved.get('cubemap_assets', {}).get('sha256') != identity
            or row.get('sha256') != assets['source_vtf']['sha256']
            or row.get('runtime_path') != 'materials/maps/' + assets['map'] + '/cubemaps.hdr.vtf'
            or _sha(Path(row['path'])) != row['sha256']
        ):
            raise ValueError('Cached native VTF closure differs from actual cube producer')
    else:
        # A previous interrupted attempt may have reserved only the directory.
        # Reuse that owned, empty reservation rather than inventing a new key.
        if output.is_dir() and not any(output.iterdir()):
            output.rmdir()
        _vtf_contract(dict(cubemap_assets=str(assets_path), out=str(output)))
    return str(contract)
